#include "NOWAPrecompiled.h"
#include "PhysicsActiveComponent.h"
#include "JointComponents.h"
#include "LuaScriptComponent.h"
#include "Math/Simple/OgreAabb.h"
#include "PhysicsCompoundConnectionComponent.h"
#include "editor/Picker.h"
#include "main/AppStateManager.h"
#include "main/Events.h"
#include "utilities/MathHelper.h"

#include "utilities/XMLConverter.h"
#include <chrono>
#include <unordered_map>

namespace
{
    // The drop through state (see PhysicsActiveComponent::setDropThrough) lives here and NOT as members of the class: added as members they changed
    // the size of PhysicsActiveComponent, and the constructor wrote them behind the end of a block allocated with the former size - a heap corruption
    // that crashed somewhere else later (page heap: access violation in the constructor). Kept out of the class, its layout stays as it was.
    //
    // Only ONE body drops through at a time (the player, ducked + jump), so a single slot is enough. No mutex: written on the logic thread, read in the
    // one way contact callbacks on the physics threads. The hot path (every contact of every other body) is one relaxed pointer compare, the clock is
    // only read for the dropping body itself. A torn read between the three values can only make one step use the old platform or time, harmless.
    std::atomic<const NOWA::PhysicsActiveComponent*> droppingComponent{nullptr};
    std::atomic<long long> dropThroughUntilNs{0};
    std::atomic<unsigned long> dropThroughPlatformId{0};

    long long steadyNowNs(void)
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
}

#include "OgreNewt_BodyNotify.h"
#include "RenderQueueEnums.h"

#include <mutex>

namespace
{
    std::mutex mutex;

    NOWA::PhysicsActiveComponent* getPhysicsActiveComponentOfBody(ndBodyKinematic* newtonBody)
    {
        ndSharedPtr<ndBodyNotify>& notifyPtr = newtonBody->GetNotifyCallback();
        if (!notifyPtr)
        {
            return nullptr;
        }
        // Attention: dynamic_cast, not every newton body has an OgreNewt notify (e.g. joint anchor bodies).
        OgreNewt::BodyNotify* const notify = dynamic_cast<OgreNewt::BodyNotify*>(*notifyPtr);
        if (nullptr == notify || nullptr == notify->GetOgreNewtBody())
        {
            return nullptr;
        }
        // Pointer any_cast: returns null for an empty user data or another type (a destroyed body gets Any(nullptr)).
        NOWA::PhysicsComponent* const* physicsComponent = OgreNewt::any_cast<NOWA::PhysicsComponent*>(&notify->GetOgreNewtBody()->getUserData());
        if (nullptr == physicsComponent || nullptr == *physicsComponent)
        {
            return nullptr;
        }
        return dynamic_cast<NOWA::PhysicsActiveComponent*>(*physicsComponent);
    }

    // PhysicsGuard diagnostic: lists every body the given body touches right now (name, category, velocity), to find what makes a body explode.
    // Only called when the guard fires, from the logic thread. Sync() first, so the physics thread does not change the contact map while it is read.
    Ogre::String describeBodyContacts(OgreNewt::Body* body, OgreNewt::World* world)
    {
        if (nullptr == body || nullptr == body->getNewtonBody() || nullptr == world || true == world->isShuttingDown())
        {
            return " contacts: ?";
        }

        world->Sync();

        Ogre::String text = " contacts:";
        size_t count = 0;
        ndBodyKinematic* const me = body->getNewtonBody();
        ndBodyKinematic::ndContactMap& contactMap = me->GetContactMap();
        ndBodyKinematic::ndContactMap::Iterator it(contactMap);
        for (it.Begin(); it && count < 8; it++)
        {
            ndContact* const contact = it.GetNode()->GetInfo();
            if (nullptr == contact)
            {
                continue;
            }
            ndBodyKinematic* const otherNd = (contact->GetBody0() == me) ? contact->GetBody1() : contact->GetBody0();
            if (nullptr == otherNd)
            {
                continue;
            }
            count++;

            Ogre::String otherName = "<no game object>";
            Ogre::String otherCategory;
            ndSharedPtr<ndBodyNotify>& notifyPtr = otherNd->GetNotifyCallback();
            OgreNewt::BodyNotify* const notify = notifyPtr ? dynamic_cast<OgreNewt::BodyNotify*>(*notifyPtr) : nullptr;
            if (nullptr != notify && nullptr != notify->GetOgreNewtBody())
            {
                NOWA::PhysicsComponent* const* physicsComponent = OgreNewt::any_cast<NOWA::PhysicsComponent*>(&notify->GetOgreNewtBody()->getUserData());
                if (nullptr != physicsComponent && nullptr != *physicsComponent && nullptr != (*physicsComponent)->getOwner())
                {
                    otherName = (*physicsComponent)->getOwner()->getName();
                    otherCategory = (*physicsComponent)->getOwner()->getCategory();
                }
            }

            const ndVector otherVelocity = otherNd->GetVelocity();
            text += " ['" + otherName + "' " + otherCategory + (true == contact->IsActive() ? " active" : " inactive") + " v=" + Ogre::StringConverter::toString(Ogre::Vector3(otherVelocity.m_x, otherVelocity.m_y, otherVelocity.m_z)) + "]";
        }
        if (0 == count)
        {
            text += " none";
        }
        return text;
    }

    // Game object of a body that was hit by a ray, for bodies WITHOUT a scene node. The PlanetTerraComponent LOD collision tiles are such
    // bodies: they only carry the PhysicsArtifactComponent of the planet in their user data. The ray functions below returned no game object
    // for them, so the player controller took the planet surface for "nothing below": he kept the old height, counted as standing all the
    // time, could jump again in the air, hung in the air and played the step sound up there.
    NOWA::GameObject* getGameObjectFromBodyUserData(OgreNewt::Body* body)
    {
        if (nullptr == body)
        {
            return nullptr;
        }
        NOWA::PhysicsComponent* const* physicsComponent = OgreNewt::any_cast<NOWA::PhysicsComponent*>(&body->getUserData());
        if (nullptr == physicsComponent || nullptr == *physicsComponent || nullptr == (*physicsComponent)->getOwner())
        {
            return nullptr;
        }
        return (*physicsComponent)->getOwner().get();
    }

    // Logic thread only (PhysicsActiveComponent::update). Limits the early warning to one line per body and second.
    std::unordered_map<const NOWA::PhysicsActiveComponent*, std::chrono::steady_clock::time_point> guardWarningTimes;

    // A ray that only sees the given categories. Bodies of other categories are skipped in the broad phase, so the ray goes on to what lies
    // behind them. Before, the closest hit was taken whatever it was and only then compared with the categories: a body of another category
    // in front of the ground swallowed the ray and the ground was not found.
    class CategoryRaycast : public OgreNewt::BasicRaycast
    {
    public:
        explicit CategoryRaycast(unsigned int categoryIds) : OgreNewt::BasicRaycast(), categoryIds(categoryIds)
        {
        }

        virtual bool userPreFilterCallback(OgreNewt::Body* body) override
        {
            // The own body (setIgnoreBody)
            if (false == OgreNewt::BasicRaycast::userPreFilterCallback(body))
            {
                return false;
            }
            const unsigned int type = body->getType();
            return type == (type & this->categoryIds);
        }

    private:
        unsigned int categoryIds;
    };

    // Whether the velocity latch must not shove into this body with its full force: level geometry (static artifacts, they carry no
    // physics active component) or another self steering body (player, enemies). Crates, stones etc. (no latch) and kinematic bodies
    // (spring lid, see SpringPlatformComponent::forwardSidePushes) are still pushed with the full force.
    bool isLatchBlocker(ndBodyKinematic* other)
    {
        if (nullptr == other)
        {
            return false;
        }
        NOWA::PhysicsActiveComponent* const otherPhysicsActiveComponent = getPhysicsActiveComponentOfBody(other);
        if (nullptr == otherPhysicsActiveComponent)
        {
            return other->GetInvMass() <= 0.0f;
        }
        return other->GetInvMass() > 0.0f && true == otherPhysicsActiveComponent->hasActiveVelocityLatch();
    }

    // The velocity latch computes the force for the target velocity whatever is in the way, up to 300 m/s^2 * mass. Against a block
    // that is 3000 N for a 10 kg toucan in every substep: the contacts of ND4 are soft (skin regularizer, penetration recovery), so the
    // body was pressed INTO the block, and a toucan diving onto the player pressed the player into the block below him.
    // Here the part of the latch acceleration that points into a blocking contact is limited to maximumIntoContact. The body still
    // touches and slides along the surface, it just can not bulldoze. Standing contacts of a body with gravity are left alone, the
    // ground is handled by gravity, jumps and the carrier logic.
    void limitLatchIntoContacts(OgreNewt::Body* body, Ogre::Vector3& latchAcceleration)
    {
        const Ogre::Real maximumIntoContact = 10.0f;

        ndBodyKinematic* const newtonBody = body->getNewtonBody();
        if (nullptr == newtonBody)
        {
            return;
        }

        Ogre::Vector3 up = -body->getGravity();
        const bool hasGravity = up.squaredLength() > 0.0001f;
        if (true == hasGravity)
        {
            up.normalise();
        }

        const Ogre::Vector3 bodyPosition = body->getPosition();

        ndBodyKinematic::ndContactMap& contacts = newtonBody->GetContactMap();
        ndBodyKinematic::ndContactMap::Iterator it(contacts);
        for (it.Begin(); it; it++)
        {
            ndContact* const contact = *it;
            if (nullptr == contact || false == contact->IsActive())
            {
                continue;
            }
            ndBodyKinematic* const other = (contact->GetBody0() == newtonBody) ? contact->GetBody1() : contact->GetBody0();
            if (false == isLatchBlocker(other))
            {
                continue;
            }

            // One normal per contact, pointing from the obstacle into this body. The sign of a newton normal depends on the body order,
            // so the geometry decides: from the contact point towards the body centre.
            Ogre::Vector3 normal = Ogre::Vector3::ZERO;
            ndContactPointList& points = contact->GetContactPoints();
            for (ndContactPointList::ndNode* node = points.GetFirst(); nullptr != node; node = node->GetNext())
            {
                const ndContactMaterial& point = node->GetInfo();
                Ogre::Vector3 pointNormal(point.m_normal.m_x, point.m_normal.m_y, point.m_normal.m_z);
                const Ogre::Vector3 towardsBody(bodyPosition.x - point.m_point.m_x, bodyPosition.y - point.m_point.m_y, bodyPosition.z - point.m_point.m_z);
                if (pointNormal.dotProduct(towardsBody) < 0.0f)
                {
                    pointNormal = -pointNormal;
                }
                normal += pointNormal;
            }
            if (normal.squaredLength() < 0.0001f)
            {
                continue;
            }
            normal.normalise();

            if (true == hasGravity && normal.dotProduct(up) > 0.7f)
            {
                continue;
            }

            const Ogre::Real intoContact = -latchAcceleration.dotProduct(normal);
            if (intoContact > maximumIntoContact)
            {
                latchAcceleration += normal * (intoContact - maximumIntoContact);
            }
        }
    }
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    PhysicsActiveComponent::PhysicsActiveComponent() :
        PhysicsComponent(),
        activated(new Variant(PhysicsActiveComponent::AttrActivated(), true, this->attributes)),
        collisionSize(new Variant(PhysicsActiveComponent::AttrCollisionSize(), Ogre::Vector3::ZERO, this->attributes)),
        collisionPosition(new Variant(PhysicsActiveComponent::AttrCollisionPosition(), Ogre::Vector3::ZERO, this->attributes)),
        collisionDirection(new Variant(PhysicsActiveComponent::AttrCollisionDirection(), Ogre::Vector3::ZERO, this->attributes)),
        massOrigin(new Variant(PhysicsActiveComponent::AttrMassOrigin(), Ogre::Vector3::ZERO, this->attributes)),
        gravity(new Variant(PhysicsActiveComponent::AttrGravity(), Ogre::Vector3(0.0f, -16.9f, 0.0f), this->attributes)),
        gravitySourceCategory(new Variant(PhysicsActiveComponent::AttrGravitySourceCategory(), Ogre::String(), this->attributes)),
        linearDamping(new Variant(PhysicsActiveComponent::AttrLinearDamping(), Ogre::Real(1.0f), this->attributes)),
        angularDamping(new Variant(PhysicsActiveComponent::AttrAngularDamping(), Ogre::Vector3(1.0f, 1.0f, 1.0f), this->attributes)),
        density(new Variant(PhysicsActiveComponent::AttrDensity(), Ogre::Real(1.0f), this->attributes)),
        maxSpeed(new Variant(PhysicsActiveComponent::AttrMaxSpeed(), Ogre::Real(5.0f), this->attributes)),
        speed(new Variant(PhysicsActiveComponent::AttrSpeed(), Ogre::Real(1.0f), this->attributes)),
        minSpeed(new Variant(PhysicsActiveComponent::AttrMinSpeed(), Ogre::Real(1.0f), this->attributes)),
        constraintDirection(new Variant(PhysicsActiveComponent::AttrConstraintDirection(), Ogre::Vector3::ZERO, this->attributes)),
        constraintAxis(new Variant(PhysicsActiveComponent::AttrConstraintAxis(), Ogre::Vector3::ZERO, this->attributes)),
        asSoftBody(new Variant(PhysicsActiveComponent::AttrAsSoftBody(), false, this->attributes)),
        gyroscopicTorque(new Variant(PhysicsActiveComponent::AttrEnableGyroscopicTorque(), false, this->attributes)),
        height(0.0f),
        rise(0.0f),
        upVector(nullptr),
        planeConstraint(nullptr),
        hasAttraction(false),
        hasSpring(false),
        lastTime(0.0),
        dt(0.0f),
        usesBounds(false),
        minBounds(Ogre::Vector3::ZERO),
        maxBounds(Ogre::Vector3::ZERO),
        lastSanePosition(Ogre::Vector3::ZERO),
        hasSanePosition(false),
        gravityDirection(Ogre::Vector3::ZERO),
        currentGravityStrength(0.0f),
        up(Ogre::Vector3::ZERO),
        forward(Ogre::Vector3::ZERO),
        right(Ogre::Vector3::ZERO),
        savedMass(0.0f),
        savedInertia(Ogre::Vector3::ZERO),
        ghostActive(false),
        latchedVelocity(Ogre::Vector3::ZERO),
        hasLatchedVelocity(false),
        latchedOmega(Ogre::Vector3::ZERO),
        hasLatchedOmega(false),
        carrierVelocity(Ogre::Vector3::ZERO),
        carrierSubsteps(0),
        airCarrierVelocity(Ogre::Vector3::ZERO),
        freeVerticalSubsteps(0)
    {
        this->forceCommand.vectorValue = Ogre::Vector3::ZERO;
        this->forceCommand.pending.store(false);
        this->forceCommand.inProgress.store(false);

        this->requiredVelocityForForceCommand.vectorValue = Ogre::Vector3::ZERO;
        this->requiredVelocityForForceCommand.pending.store(false);
        this->requiredVelocityForForceCommand.inProgress.store(false);

        this->jumpForceCommand.vectorValue = Ogre::Vector3::ZERO;
        this->jumpForceCommand.pending.store(false);
        this->jumpForceCommand.inProgress.store(false);

        this->omegaForceCommand.vectorValue = Ogre::Vector3::ZERO;
        this->omegaForceCommand.pending.store(false);
        this->omegaForceCommand.inProgress.store(false);

        this->collisionType->setValue({"ConvexHull", "ConcaveHull", "Box", "Capsule", "ChamferCylinder", "Cone", "Cylinder", "Ellipsoid", "Pyramid", "Sled"});

        /*
            Apply the linear viscous damping coefficient to the body. the default value of linearDamp is clamped to a value
            between 0.0 and 1.0; the default value is 0.1, There is a non zero implicit attenuation value of 0.0001 assume by
            the integrator.
            The dampening viscous friction force is added to the external force applied to the body every frame before
            going to the solver-integrator. This force is proportional to the square of the magnitude of the velocity to
            the body in the opposite direction of the velocity of the body. An application can set linearDamp to zero
            when the application takes control of the external forces and torque applied to the body, should the application
            desire to have absolute control of the forces over that body. However, it is recommended that the linearDamp
            coefficient is set to a non-zero value for the majority of background bodies. This saves the application from
            having to control these forces and also prevents the integrator from adding very large velocities to a body
        */
        this->linearDamping->setDescription("Range [0, 1]");
        this->linearDamping->setConstraints(0.0f, 1.0f);

        /*
        Apply the angular viscous damping coefficient to the body. the default value of angularDamp is clamped to
        a value between 0.0 and 1.0; the default value is 0.1, There is a non zero implicit attenuation value of 0.0001
        assumed by the integrator.
        */
        this->angularDamping->setDescription("Range [0, 1]");
        // Constraints, 3 sliders?? How to do that?

        /*
            Density is relative to water (water = 1.0) and is only evaluated while this
            game object is inside a PhysicsBuoyancyComponent's water volume - it has no
            effect on normal gravity/falling outside of one. It controls how the object
            floats or sinks there:
              density < 1.0  -> floats, sitting higher in the water the smaller the value
              density == 1.0 -> floats fully submerged, neither rising nor sinking
              density > 1.0  -> sinks, faster the larger the value

            Typical real-world reference values (specific gravity, i.e. relative to water):
              - Wooden crate (pine/oak):         ~0.5 - 0.7   (floats well)
              - Cork / styrofoam packaging:       ~0.1 - 0.3   (floats a lot, bobs high)
              - Ice:                              ~0.9         (floats, mostly submerged)
              - Human / player character:         ~0.9 - 1.0   (floats with a bit of body above water)
              - Rubber:                           ~1.1 - 1.5   (sinks slowly)
              - Plastic crate (sealed):            ~0.9 - 1.2   (floats or barely sinks)
              - Stone / rock:                     ~2.5 - 3.0   (sinks quickly)
              - Car (solid convex-hull approximation): ~1.2 - 1.5 (sinks - a real car can
                briefly float due to a sealed, air-filled cabin, which this simplified
                per-object density does not model; use a lower value like 0.3 - 0.5 here if
                you specifically want a car to float for gameplay reasons)
              - Aluminium crate/part:             ~2.7
              - Steel / metal crate:              ~7.8 - 7.9   (sinks fast)
        */
        this->density->setDescription("Relative density (specific gravity, water = 1.0). Only evaluated while this object is inside a PhysicsBuoyancyComponent's water volume - determines whether/how it floats or sinks there. < 1.0 floats, == 1.0 "
                                      "floats fully submerged, > 1.0 sinks. Typical values: cork/styrofoam ~0.1-0.3, wooden crate ~0.5-0.7, ice ~0.9, player/human ~0.9-1.0, plastic crate ~0.9-1.2, rubber ~1.1-1.5, car (solid approximation) "
                                      "~1.2-1.5, stone ~2.5-3.0, aluminium ~2.7, steel/metal crate ~7.8-7.9.");
        this->density->setConstraints(0.01f, 30.0f);

        this->gravitySourceCategory->setDescription("The gravity source category, to which this game object should be attracted. Planetary systems builds are possible.");
        this->collisionPosition->setDescription("Sets an offset to the collision position of the collision hull. This may be necessary when e.g. capsule is used and the origin point of the mesh is not in the middle of geometry.");
        this->collisionDirection->setDescription("Sets an offset collision direction for the collision hull. The collision hull will be rotated according to the given direction.");
        this->gyroscopicTorque->setDescription("Enables gyroscopic precision for torque etc. See: https://www.youtube.com/watch?v=BCVQFoPO5qQ, https://www.youtube.com/watch?v=UlErvZoU7Q0");

        this->constraintDirection->setDescription("Sets the axis around which the game object only can be rotated.");
        this->constraintAxis->setDescription("Sets the normal axis at which the game object only can be moved. E.g. setting (0, 0, 1), the game object can be moved at x-y axis.");
    }

    PhysicsActiveComponent::~PhysicsActiveComponent()
    {
        // A destroyed body must not stay in the drop through slot (a new component could get the same address)
        const PhysicsActiveComponent* expected = this;
        droppingComponent.compare_exchange_strong(expected, nullptr);

        guardWarningTimes.erase(this);
    }

    bool PhysicsActiveComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        this->gravity->setValue(AppStateManager::getSingletonPtr()->getOgreNewtModule()->getGlobalGravity());

        this->parseCommonProperties(propertyElement);

        return true;
    }

    void PhysicsActiveComponent::parseCommonProperties(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CollisionSize")
        {
            this->collisionSize->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OffsetPosition")
        {
            this->collisionPosition->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OffsetDirection")
        {
            this->collisionDirection->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Mass")
        {
            this->mass->setValue(XMLConverter::getAttribReal(propertyElement, "data", 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MassOrigin")
        {
            this->massOrigin->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LinearDamping")
        {
            this->linearDamping->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.001f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AngularDamping")
        {
            this->angularDamping->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3(0.01f, 0.01f, 0.01f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Density")
        {
            this->density->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Gravity")
        {
            this->gravity->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3(0.0f, -16.8f, 0.0f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "GravitySourceCategory")
        {
            this->gravitySourceCategory->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ConstraintDirection")
        {
            this->constraintDirection->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Speed")
        {
            this->speed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MinSpeed")
        {
            this->minSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MaxSpeed")
        {
            this->maxSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CollisionType")
        {
            this->collisionType->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ConstraintAxis")
        {
            this->constraintAxis->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3::ZERO));
            propertyElement = propertyElement->next_sibling("property");
        }

        /*if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AsSoftBody")
        {
            this->asSoftBody->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }*/

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "EnableGyroscopicTorque")
        {
            this->gyroscopicTorque->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Collidable")
        {
            this->collidable->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        // Snapshot loaded, game object pointer should exist, set transform
        if (nullptr != this->gameObjectPtr)
        {
            bool oldIsDynamic = this->gameObjectPtr->isDynamic();
            this->gameObjectPtr->setDynamic(true);
            Ogre::Vector3 position = this->gameObjectPtr->getPosition();
            Ogre::Quaternion orientation = this->gameObjectPtr->getOrientation();
            // This must be done this way, because pos, orientation must be set at once, else orientation will be the old one
            if (nullptr != this->physicsBody)
            {
                this->physicsBody->setPositionOrientation(position, orientation);
            }
            this->setScale(this->gameObjectPtr->getScale());
            this->gameObjectPtr->setDynamic(oldIsDynamic);
        }
    }

    GameObjectCompPtr PhysicsActiveComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PhysicsActiveCompPtr clonedCompPtr(boost::make_shared<PhysicsActiveComponent>());

        // main properties
        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setMass(this->mass->getReal());
        clonedCompPtr->setMassOrigin(this->massOrigin->getVector3());
        clonedCompPtr->setLinearDamping(this->linearDamping->getReal());
        clonedCompPtr->setAngularDamping(this->angularDamping->getVector3());
        clonedCompPtr->setDensity(this->density->getReal());
        clonedCompPtr->setGravity(this->gravity->getVector3());
        clonedCompPtr->setGravitySourceCategory(this->gravitySourceCategory->getString());
        clonedCompPtr->setConstraintDirection(this->constraintDirection->getVector3());
        clonedCompPtr->setSpeed(this->speed->getReal());
        clonedCompPtr->setMinSpeed(this->minSpeed->getReal());
        clonedCompPtr->setMaxSpeed(this->maxSpeed->getReal());
        // clonedCompPtr->setDefaultPoseName(this->defaultPoseName);
        clonedCompPtr->setCollisionType(this->collisionType->getListSelectedValue());
        // do not use constraintAxis variable, because its being manipulated during physics body creation
        clonedCompPtr->setConstraintAxis(this->constraintAxis->getVector3());

        clonedCompPtr->setCollisionSize(this->collisionSize->getVector3());
        clonedCompPtr->setCollisionPosition(this->collisionPosition->getVector3());
        clonedCompPtr->setCollisionDirection(this->collisionDirection->getVector3());
        clonedCompPtr->setAsSoftBody(this->asSoftBody->getBool());
        clonedCompPtr->setGyroscopicTorqueEnabled(this->gyroscopicTorque->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCollidable(this->collidable->getBool());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool PhysicsActiveComponent::postInit(void)
    {
        bool success = PhysicsComponent::postInit();
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsActiveComponent] Init physics active component for game object: " + this->gameObjectPtr->getName());

        this->initialPosition = this->gameObjectPtr->getSceneNode()->getPosition();
        this->initialScale = this->gameObjectPtr->getSceneNode()->getScale();
        this->initialOrientation = this->gameObjectPtr->getSceneNode()->getOrientation();

        // Physics active component must be dynamic, else a mess occurs
        this->gameObjectPtr->setDynamic(true);
        this->gameObjectPtr->getAttribute(GameObject::AttrDynamic())->setVisible(false);

        auto physicsCompoundConnectionCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsCompoundConnectionComponent>());
        if (nullptr == physicsCompoundConnectionCompPtr)
        {
            if (false == this->createDynamicBody())
            {
                return false;
            }
        }

        return success;
    }

    bool PhysicsActiveComponent::connect(void)
    {
        PhysicsComponent::connect();

        this->setGravitySourceCategory(this->gravitySourceCategory->getString());

        this->lastTime = static_cast<double>(this->timer.getMilliseconds()) * 0.001;

        return true;
    }

    bool PhysicsActiveComponent::disconnect(void)
    {
        PhysicsComponent::disconnect();

        this->up = Ogre::Vector3::ZERO;
        this->forward = Ogre::Vector3::ZERO;
        this->right = Ogre::Vector3::ZERO;
        this->resetForce();
        this->destroyLineMap();

        return true;
    }

    void PhysicsActiveComponent::onRemoveComponent(void)
    {
        /*if (nullptr != this->physicsBody)
            this->physicsBody->removeNodeUpdateNotify();*/

        this->releaseConstraintDirection();
        this->releaseConstraintAxis();

        this->removeCppContactCallback();

        this->destroyLineMap();

        this->physicsAttractors.clear();
        this->springs.clear();
        this->detachAndDestroyAllForceObserver();
        this->gravitySourceGameObjects.clear();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsActiveComponent] Destructor physics active component for game object: " + this->gameObjectPtr->getName());

        PhysicsComponent::onRemoveComponent();
    }

    void PhysicsActiveComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (false == notSimulating && nullptr != this->physicsBody)
        {
            this->guardAgainstPhysicsExplosion();
        }

        if (true == this->bConnected)
        {
            // Get the gravity direction from the physics component
            if (true == this->gravityDirection.isZeroLength())
            {
                // Default on a plane or terrain
                this->gravityDirection = Ogre::Vector3::NEGATIVE_UNIT_Y;
            }

            // Calculates orientation vectors relative to planet surface
            this->up = -this->gravityDirection;
            // Gets the mesh's default direction
            Ogre::Vector3 defaultDirection = this->gameObjectPtr->getDefaultDirection();

            // Stores current entity rotation as quaternion
            Ogre::Quaternion currentRotation = this->getOrientation();

            // Calculates forward vector based on the current rotation and the default direction
            // First, gets the forward direction in the character's local space
            this->forward = currentRotation * defaultDirection;
            // Projects it onto the plane perpendicular to up vector
            this->forward = forward - up * forward.dotProduct(up);

            if (this->forward.squaredLength() < 0.001f * 0.001f) // = 0.000001f
            {
                // Fallback if forward is too small
                // Use a vector perpendicular to up that's close to our preferred direction
                Ogre::Vector3 worldForward;
                if (defaultDirection.dotProduct(Ogre::Vector3::UNIT_Z) > 0.7f)
                {
                    worldForward = Ogre::Vector3::UNIT_Z;
                }
                else if (defaultDirection.dotProduct(Ogre::Vector3::UNIT_X) > 0.7f)
                {
                    worldForward = Ogre::Vector3::UNIT_X;
                }
                else
                {
                    worldForward = Ogre::Vector3::UNIT_Y;
                }

                // Find a suitable forward vector perpendicular to up
                this->forward = worldForward - up * worldForward.dotProduct(up);
                if (this->forward.squaredLength() < 0.001f * 0.001f)
                {
                    this->forward = up.crossProduct(Ogre::Vector3(1.0f, 0.0f, 0.0f));
                    if (this->forward.squaredLength() < 0.001f * 0.001f)
                    {
                        this->forward = up.crossProduct(Ogre::Vector3(0.0f, 0.0f, 1.0f));
                    }
                }
            }
            this->forward.normalise();

            // Calculate right from forward and up (ensures orthogonality)
            this->right = this->forward.crossProduct(up);
            this->right.normalise();
        }

        if (true == this->usesBounds)
        {
            Ogre::Vector3 position = this->physicsBody->getPosition();
            Ogre::Vector3 newPosition = this->physicsBody->getPosition();

            if (position.x < this->minBounds.x)
            {
                newPosition.x = this->minBounds.x + dt;
            }
            else if (position.x > this->maxBounds.x)
            {
                newPosition.x = this->maxBounds.x - dt;
            }

            if (position.y < this->minBounds.y)
            {
                newPosition.y = this->minBounds.y + dt;
            }
            else if (position.y > this->maxBounds.y)
            {
                newPosition.y = this->maxBounds.y - dt;
            }

            if (position.z < this->minBounds.z)
            {
                newPosition.z = this->minBounds.z + dt;
            }
            else if (position.z > this->maxBounds.z)
            {
                newPosition.z = this->maxBounds.z - dt;
            }

            this->physicsBody->setKinematicPositionOrientation(newPosition, this->physicsBody->getOrientation());
        }
    }

    void PhysicsActiveComponent::guardAgainstPhysicsExplosion(void)
    {
        // Far beyond anything a game object does on purpose (m/s, rad/s, m)
        static constexpr Ogre::Real maxSaneSpeed = 1000.0f;
        static constexpr Ogre::Real maxSaneOmega = 1000.0f;
        static constexpr Ogre::Real maxSaneCoordinate = 1000000.0f;
        // Faster than any game object moves on purpose, but still far from an explosion. Below this the position is remembered as safe.
        static constexpr Ogre::Real calmSpeed = 150.0f;
        static constexpr Ogre::Real calmOmega = 150.0f;

        const Ogre::Vector3 position = this->physicsBody->getPosition();
        const Ogre::Vector3 velocity = this->physicsBody->getVelocity();
        const Ogre::Vector3 omega = this->physicsBody->getOmega();

        auto isFiniteVector = [](const Ogre::Vector3& vector)
        {
            return std::isfinite(vector.x) && std::isfinite(vector.y) && std::isfinite(vector.z);
        };

        const bool isSane = isFiniteVector(position) && isFiniteVector(velocity) && isFiniteVector(omega) && std::abs(position.x) < maxSaneCoordinate && std::abs(position.y) < maxSaneCoordinate && std::abs(position.z) < maxSaneCoordinate &&
                            velocity.squaredLength() < maxSaneSpeed * maxSaneSpeed && omega.squaredLength() < maxSaneOmega * maxSaneOmega;

        if (true == isSane)
        {
            // Attention: the position to go back to is only taken while the body is still calm. Formerly it was taken up to 1000 m/s, so during the
            // frames in which an explosion builds up it already raced through the level, and the guard put it back 40 m away, e.g. inside or under a
            // platform (Lax fell through a platform after the guard).
            const bool isCalm = velocity.squaredLength() < calmSpeed * calmSpeed && omega.squaredLength() < calmOmega * calmOmega;
            if (true == isCalm)
            {
                this->lastSanePosition = position;
                this->hasSanePosition = true;
            }
            else
            {
                // Early warning while an explosion may be building up: what does the body touch right now? At most one line per body and second.
                const auto now = std::chrono::steady_clock::now();
                auto warningIt = guardWarningTimes.find(this);
                if (warningIt == guardWarningTimes.end() || now - warningIt->second >= std::chrono::seconds(1))
                {
                    guardWarningTimes[this] = now;
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsActiveComponent] PhysicsGuard warning: fast game object: " + this->gameObjectPtr->getName() + " position: " + Ogre::StringConverter::toString(position) +
                                                                                            " velocity: " + Ogre::StringConverter::toString(velocity) + " omega: " + Ogre::StringConverter::toString(omega) +
                                                                                            describeBodyContacts(this->physicsBody, this->ogreNewt));
                }
            }
            return;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsActiveComponent] PhysicsGuard: physics explosion of game object: " + this->gameObjectPtr->getName() + " position: " + Ogre::StringConverter::toString(position) +
                                                                                " velocity: " + Ogre::StringConverter::toString(velocity) + " omega: " + Ogre::StringConverter::toString(omega) + " -> velocity and omega zero" +
                                                                                (true == this->hasSanePosition ? ", back to last sane position: " + Ogre::StringConverter::toString(this->lastSanePosition) : "") +
                                                                                describeBodyContacts(this->physicsBody, this->ogreNewt));

        this->physicsBody->setVelocity(Ogre::Vector3::ZERO);
        this->physicsBody->setOmega(Ogre::Vector3::ZERO);

        if (true == this->hasSanePosition)
        {
            this->setPosition(this->lastSanePosition);
        }
    }

    Ogre::String PhysicsActiveComponent::getClassName(void) const
    {
        return "PhysicsActiveComponent";
    }

    Ogre::String PhysicsActiveComponent::getParentClassName(void) const
    {
        return "PhysicsComponent";
    }

    bool PhysicsActiveComponent::canStaticAddComponent(GameObject* gameObject)
    {
        return true;
    }

    bool PhysicsActiveComponent::createDynamicBody(void)
    {
        this->destroyCollision();
        this->destroyBody();

        // Always snapshot the current transform as "initial" for this body
        // this->initialPosition = this->gameObjectPtr->getSceneNode()->getPosition();
        // this->initialScale = this->gameObjectPtr->getSceneNode()->getScale();
        // this->initialOrientation = this->gameObjectPtr->getSceneNode()->getOrientation();

        // --- existing code from here on unchanged ---
        Ogre::Vector3 inertia = Ogre::Vector3(1.0f, 1.0f, 1.0f);

        Ogre::Quaternion collisionOrientation = Ogre::Quaternion::IDENTITY;
        if (Ogre::Vector3::ZERO != this->collisionDirection->getVector3())
        {
            collisionOrientation = MathHelper::getInstance()->degreesToQuat(this->collisionDirection->getVector3());
        }

        Ogre::Vector3 calculatedMassOrigin = Ogre::Vector3::ZERO;

        OgreNewt::CollisionPtr collisionPtr;

        GraphicsModule::RenderCommand renderCommand = [this, &inertia, collisionOrientation, &calculatedMassOrigin, &collisionPtr]()
        {
            collisionPtr = this->createDynamicCollision(inertia, this->collisionSize->getVector3(), this->collisionPosition->getVector3(), collisionOrientation, calculatedMassOrigin, this->gameObjectPtr->getCategoryId());
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsActiveComponent::createDynamicCollision");

        this->physicsBody = new OgreNewt::Body(this->ogreNewt, this->gameObjectPtr->getSceneManager(), collisionPtr);

        NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->registerRenderCallbackForBody(this->physicsBody);

        if (Ogre::Vector3::ZERO != this->massOrigin->getVector3())
        {
            calculatedMassOrigin = this->massOrigin->getVector3();
        }

        Ogre::Real weightedMass = this->mass->getReal();
        inertia *= weightedMass;
        this->physicsBody->setMassMatrix(weightedMass, inertia);
        this->physicsBody->getMassMatrix(this->savedMass, this->savedInertia);
        this->physicsBody->setCenterOfMass(calculatedMassOrigin);

        this->physicsBody->setGravity(this->gravity->getVector3());
        this->physicsBody->setLinearDamping(this->linearDamping->getReal());
        this->physicsBody->setAngularDamping(this->angularDamping->getVector3());

        // set user data for ogrenewt
        this->physicsBody->setUserData(OgreNewt::Any(static_cast<PhysicsComponent*>(this)));

        this->physicsBody->attachNode(this->gameObjectPtr->getSceneNode());

        this->setPosition(this->initialPosition);
        this->setOrientation(this->initialOrientation);

        // Must be set after body set its position! And orientation must be correct.
        this->setConstraintAxis(this->constraintAxis->getVector3());
        this->setConstraintDirection(this->constraintDirection->getVector3());

        this->setCollidable(this->collidable->getBool());

        this->physicsBody->setType(this->gameObjectPtr->getCategoryId());

        const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), this->ogreNewt);
        this->physicsBody->setMaterialGroupID(materialId);

        this->setActivated(this->activated->getBool());

        return true;
    }

    void PhysicsActiveComponent::createSoftBody(void)
    {
        // Collision must be recreated
        Ogre::Vector3 inertia = Ogre::Vector3(1.0f, 1.0f, 1.0f);

        Ogre::Quaternion collisionOrientation = Ogre::Quaternion::IDENTITY; // this->gameObjectPtr->getSceneNode()->getOrientation();
        if (Ogre::Vector3::ZERO != this->collisionDirection->getVector3())
        {
            collisionOrientation = MathHelper::getInstance()->degreesToQuat(this->collisionDirection->getVector3());
        }

        Ogre::Vector3 calculatedMassOrigin = Ogre::Vector3::ZERO;

        // Create collision for specific collision type
        OgreNewt::CollisionPtr collisionPtr = this->createDynamicCollision(inertia, this->collisionSize->getVector3(), this->collisionPosition->getVector3(), collisionOrientation, calculatedMassOrigin, this->gameObjectPtr->getCategoryId());
        // Create from that collision a deformable collision
        OgreNewt::CollisionPtr deformableCollisionPtr = this->createDeformableCollision(collisionPtr);

        const OgreNewt::MaterialID* materialId = this->physicsBody->getMaterialGroupID();

        // this->physicsBody->setCollision(deformableCollisionPtr);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->detachNode();
            this->physicsBody->removeForceAndTorqueCallback();
            this->physicsBody->removeNodeUpdateNotify();
            this->physicsBody->removeDestructorCallback();
            delete this->physicsBody;
            this->physicsBody = nullptr;
        }

        this->physicsBody = new OgreNewt::Body(this->ogreNewt, this->gameObjectPtr->getSceneManager(), deformableCollisionPtr);

        this->physicsBody->setGravity(this->gravity->getVector3());
        NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->registerRenderCallbackForBody(this->physicsBody);

        if (Ogre::Vector3::ZERO != this->massOrigin->getVector3())
        {
            calculatedMassOrigin = this->massOrigin->getVector3();
        }

        Ogre::Real weightedMass = this->mass->getReal(); /** scale.x * scale.y * scale.z;*/ // scale is not used anymore, because if big game objects are scaled down, the mass is to low!

        // apply mass and scale to inertia (the bigger the object, the more mass)
        inertia *= weightedMass;
        this->physicsBody->setMassMatrix(weightedMass, inertia);
        this->physicsBody->getMassMatrix(this->savedMass, this->savedInertia);

        // set mass origin
        this->physicsBody->setCenterOfMass(calculatedMassOrigin);

        this->physicsBody->setLinearDamping(this->linearDamping->getReal());
        this->physicsBody->setAngularDamping(this->angularDamping->getVector3());

        this->setActivated(this->activated->getBool());

        // set user data for ogrenewt
        this->physicsBody->setUserData(OgreNewt::Any(dynamic_cast<PhysicsComponent*>(this)));

        this->physicsBody->attachNode(this->gameObjectPtr->getSceneNode());

        this->setPosition(this->initialPosition);
        this->setOrientation(this->initialOrientation);

        this->setConstraintAxis(this->constraintAxis->getVector3());
        // Pin the object stand in pose and not fall down
        this->setConstraintDirection(this->constraintDirection->getVector3());

        this->physicsBody->setType(this->gameObjectPtr->getCategoryId());
        this->physicsBody->setMaterialGroupID(materialId);
    }

    void PhysicsActiveComponent::reCreateCollision(bool overwrite)
    {
        if (nullptr == this->physicsBody)
        {
            return;
        }

        this->destroyCollision();

        // Collision must be recreated
        Ogre::Vector3 inertia = Ogre::Vector3(1.0f, 1.0f, 1.0f);

        Ogre::Quaternion collisionOrientation = Ogre::Quaternion::IDENTITY; // this->gameObjectPtr->getSceneNode()->getOrientation();
        if (Ogre::Vector3::ZERO != this->collisionDirection->getVector3())
        {
            collisionOrientation = MathHelper::getInstance()->degreesToQuat(this->collisionDirection->getVector3());
        }

        Ogre::Vector3 calculatedMassOrigin = Ogre::Vector3::ZERO;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, &inertia, collisionOrientation, &calculatedMassOrigin]()
        {
            // Set the new collision hull
            this->physicsBody->setCollision(this->createDynamicCollision(inertia, this->collisionSize->getVector3(), this->collisionPosition->getVector3(), collisionOrientation, calculatedMassOrigin, this->gameObjectPtr->getCategoryId()));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsActiveComponent::reCreateCollision");

        if (Ogre::Vector3::ZERO != this->massOrigin->getVector3())
        {
            calculatedMassOrigin = this->massOrigin->getVector3();
        }
        Ogre::Real weightedMass = this->mass->getReal();
        inertia *= weightedMass;
        this->physicsBody->setMassMatrix(weightedMass, inertia);
        this->physicsBody->getMassMatrix(this->savedMass, this->savedInertia);
        this->physicsBody->setCenterOfMass(calculatedMassOrigin);

        // Re-apply material group ID — reCreateCollision creates a fresh body
        // which resets m_shapeMaterial.m_userId to 0
        const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), this->ogreNewt);
        this->physicsBody->setMaterialGroupID(materialId);

        if (true == this->bShowDebugData)
        {
            GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->physicsBody->showDebugCollision(false, false);
                if (true == this->bShowDebugData)
                {
                    this->physicsBody->showDebugCollision(false, this->bShowDebugData);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsActiveComponent::showDebugData");
        }
    }

    void PhysicsActiveComponent::createCompoundBody(const std::vector<PhysicsActiveComponent*>& physicsComponentList)
    {
        Ogre::SceneNode* rootNode = this->gameObjectPtr->getSceneNode(); // Bed
        Ogre::SceneNode* rootParent = rootNode->getParentSceneNode();    // RootSceneNode

        // Treat the current root transform as the new "initial" for the compound
        this->initialPosition = rootNode->getPosition();
        this->initialScale = rootNode->getScale();
        this->initialOrientation = rootNode->getOrientation();

        // Clean existing bodies/collisions once
        this->destroyBody();
        this->destroyCollision();
        for (PhysicsActiveComponent* partComp : physicsComponentList)
        {
            if (nullptr == partComp || partComp == this)
            {
                continue; // never treat root as child
            }
            partComp->destroyBody();
            partComp->destroyCollision();
        }

        // One part per collision of the compound. Attention: formerly the inertia of the LAST part (per unit mass) times the whole mass was
        // used for the compound and the centre of mass was a sum of AABB sizes times mass origin factors, not a position. A compound with
        // parts off its origin (a hammer: handle + head) turned around a wrong point and with a wrong inertia. Now each part keeps the
        // values its shape reports (calculateInertialMatrix in createDynamicCollision: inertia per unit mass about the shape's centre of
        // mass, centre of mass in shape space) and they are combined in body space below.
        struct CompoundPart
        {
            Ogre::Real mass = 0.0f;
            Ogre::Vector3 position = Ogre::Vector3::ZERO;
            Ogre::Quaternion orientation = Ogre::Quaternion::IDENTITY;
            Ogre::Vector3 unitInertia = Ogre::Vector3(1.0f, 1.0f, 1.0f);
            Ogre::Vector3 shapeMassOrigin = Ogre::Vector3::ZERO;
        };
        std::vector<CompoundPart> compoundParts;
        std::vector<OgreNewt::CollisionPtr> compoundCollisionList;

        // Root (bed) collision
        CompoundPart rootPart;
        rootPart.mass = this->getMass();
        rootPart.position = this->collisionPosition->getVector3();
        if (Ogre::Vector3::ZERO != this->collisionDirection->getVector3())
        {
            rootPart.orientation = MathHelper::getInstance()->degreesToQuat(this->collisionDirection->getVector3());
        }

        // Replaced the legacy ENQUEUE_RENDER_COMMAND_MULTI_WAIT macro: the captured values are
        // spelled out here rather than hidden behind the macro's _4(...) argument list.
        NOWA::GraphicsModule::RenderCommand compoundCollisionCommand = [this, &compoundCollisionList, &rootPart]()
        {
            compoundCollisionList.emplace_back(this->createDynamicCollision(rootPart.unitInertia, this->collisionSize->getVector3(), rootPart.position, rootPart.orientation, rootPart.shapeMassOrigin, this->gameObjectPtr->getCategoryId()));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(compoundCollisionCommand), "PhysicsActiveComponent::createDynamicCollisionForCompound");
        compoundParts.emplace_back(rootPart);

        // The collision offsets are in body space (metres), the root node scale is not applied to them.
        const Ogre::Vector3 rootScale = rootNode->getScale();

        // Children (chairs etc.)
        for (PhysicsActiveComponent* partComp : physicsComponentList)
        {
            if (!partComp || partComp == this)
            {
                continue;
            }

            Ogre::SceneNode* partNode = partComp->getOwner()->getSceneNode();
            if (nullptr == partNode)
            {
                continue;
            }

            // world pose before parenting change
            const Ogre::Vector3 worldPos = partNode->_getDerivedPosition();
            const Ogre::Quaternion worldOri = partNode->_getDerivedOrientation();

            // local pose relative to bed
            const Ogre::Vector3 localPos = rootNode->convertWorldToLocalPosition(worldPos);
            const Ogre::Quaternion localOri = rootNode->convertWorldToLocalOrientation(worldOri);

            // reparent Root -> Bed
            if (Ogre::SceneNode* currentParent = partNode->getParentSceneNode())
            {
                if (currentParent != rootNode)
                {
                    currentParent->removeChild(partNode);
                }
            }
            if (partNode->getParentSceneNode() != rootNode)
            {
                rootNode->addChild(partNode);
            }

            // keep world transform
            partNode->setPosition(localPos);
            partNode->setOrientation(localOri);
            partNode->setInheritScale(false);

            // Attention: formerly localPos/localOri were used as the collision offset directly: the root scale was missing (the node
            // position is in the scaled space of the root, the collision is not) and the part's own collision offset and direction
            // (Offset Position, Offset Direction of its PhysicsActiveComponent) were ignored.
            Ogre::Quaternion partCollisionOrientation = Ogre::Quaternion::IDENTITY;
            if (Ogre::Vector3::ZERO != partComp->getCollisionDirection())
            {
                partCollisionOrientation = MathHelper::getInstance()->degreesToQuat(partComp->getCollisionDirection());
            }

            CompoundPart part;
            part.mass = partComp->getMass();
            part.position = (localPos * rootScale) + (localOri * partComp->getCollisionPosition());
            part.orientation = localOri * partCollisionOrientation;

            // Attention: like the root collision on the render thread, a ConvexHull part reads the vertex data of its item.
            NOWA::GraphicsModule::RenderCommand partCollisionCommand = [this, partComp, &compoundCollisionList, &part]()
            {
                compoundCollisionList.emplace_back(partComp->createDynamicCollision(part.unitInertia, partComp->getCollisionSize(), part.position, part.orientation, part.shapeMassOrigin, this->gameObjectPtr->getCategoryId()));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(partCollisionCommand), "PhysicsActiveComponent::createDynamicCollisionForCompoundPart");
            compoundParts.emplace_back(part);
        }

        // Mass of the compound and its centre of mass (weighted by the part masses), in body space.
        Ogre::Real cumMass = 0.0f;
        Ogre::Vector3 weightedMassOrigin = Ogre::Vector3::ZERO;
        for (const CompoundPart& part : compoundParts)
        {
            const Ogre::Vector3 partMassOrigin = part.position + (part.orientation * part.shapeMassOrigin);
            cumMass += part.mass;
            weightedMassOrigin += partMassOrigin * part.mass;
        }
        if (cumMass <= 0.0f)
        {
            cumMass = 1.0f;
        }
        Ogre::Vector3 cumMassOrigin = weightedMassOrigin / cumMass;

        // Inertia about that centre of mass: each part's inertia turned into body space (only the diagonal is used, like for a single
        // body) plus the parallel axis term for its distance to the common centre of mass.
        Ogre::Vector3 inertia = Ogre::Vector3::ZERO;
        for (const CompoundPart& part : compoundParts)
        {
            Ogre::Matrix3 rotation;
            part.orientation.ToRotationMatrix(rotation);

            const Ogre::Vector3 distance = (part.position + (part.orientation * part.shapeMassOrigin)) - cumMassOrigin;
            for (size_t axis = 0; axis < 3; ++axis)
            {
                Ogre::Real rotatedInertia = 0.0f;
                for (size_t k = 0; k < 3; ++k)
                {
                    rotatedInertia += rotation[axis][k] * rotation[axis][k] * part.unitInertia[k];
                }
                const Ogre::Real distanceSquared = distance.squaredLength() - (distance[axis] * distance[axis]);
                inertia[axis] += part.mass * (rotatedInertia + distanceSquared);
            }
        }
        // A part without a real shape (Null collision) reports no inertia: never hand a zero inertia to the solver.
        for (size_t axis = 0; axis < 3; ++axis)
        {
            if (inertia[axis] <= 0.0001f)
            {
                inertia[axis] = cumMass * 0.1f;
            }
        }

        // Like a single body: a set 'Mass Origin' of the root replaces the calculated one.
        if (Ogre::Vector3::ZERO != this->massOrigin->getVector3())
        {
            cumMassOrigin = this->massOrigin->getVector3();
        }

        OgreNewt::CollisionPrimitives::CompoundCollision* col;

        NOWA::GraphicsModule::RenderCommand collisionCommand = [this, &col, &compoundCollisionList]()
        {
            col = new OgreNewt::CollisionPrimitives::CompoundCollision(this->ogreNewt, compoundCollisionList, this->gameObjectPtr->getCategoryId());
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(collisionCommand), "PhysicsActiveComponent::createDynamicCollision");
        // Compound collision/body
        this->collisionPtr = OgreNewt::CollisionPtr(col);

        this->physicsBody = new OgreNewt::Body(this->ogreNewt, this->gameObjectPtr->getSceneManager(), this->collisionPtr);

        NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->registerRenderCallbackForBody(this->physicsBody);

        this->physicsBody->setGravity(this->gravity->getVector3());

        this->physicsBody->setMassMatrix(cumMass, inertia);
        this->physicsBody->getMassMatrix(this->savedMass, this->savedInertia);
        this->physicsBody->setCenterOfMass(cumMassOrigin);

        this->physicsBody->setLinearDamping(this->linearDamping->getReal());
        this->physicsBody->setAngularDamping(this->angularDamping->getVector3());

        this->setConstraintAxis(this->getConstraintAxis());
        this->setConstraintDirection(this->getConstraintDirection());

        this->setActivated(this->activated->getBool());
        this->setGyroscopicTorqueEnabled(this->gyroscopicTorque->getBool());

        this->physicsBody->setType(this->gameObjectPtr->getCategoryId());
        this->physicsBody->setUserData(OgreNewt::Any(static_cast<PhysicsComponent*>(this)));

        // Attention: the body transform MUST be set BEFORE attachNode(). attachNode() calls
        // updateNode(1.0, true), which pushes the body's CURRENT transform into the scene node via the
        // teleport path (GraphicsModule::setNodePosition / setNodeOrientation). A freshly constructed
        // body still sits at the identity transform, so the node was warped to 0 0 0 with identity
        // orientation first and only corrected by the following setPosition() / setOrientation() -
        // with one rendered frame in between, the object visibly flashed at the world origin.
        // setPositionOrientation() before attachNode() only sets the body (updateNode() returns early
        // without a node), so attachNode() now pushes the correct transform right away.
        this->physicsBody->setPositionOrientation(this->initialPosition, this->initialOrientation);

        this->physicsBody->attachNode(rootNode);

        this->setPosition(this->initialPosition);
        this->setOrientation(this->initialOrientation);

        const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), this->ogreNewt);
        this->physicsBody->setMaterialGroupID(materialId);

        unsigned int i = 0;
        boost::shared_ptr<JointComponent> jointCompPtr = nullptr;
        do
        {
            jointCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponentWithOccurrence<JointComponent>(i));
            if (jointCompPtr)
            {
                jointCompPtr->setBody(this->physicsBody);
                ++i;
            }
        } while (jointCompPtr);
    }

    void PhysicsActiveComponent::destroyCompoundBody(const std::vector<PhysicsActiveComponent*>& physicsComponentList)
    {
        Ogre::SceneNode* rootNode = this->gameObjectPtr->getSceneNode(); // Bed
        Ogre::SceneNode* rootParent = rootNode->getParentSceneNode();    // RootSceneNode

        // 1) reparent children back under Root, keeping their world transform
        for (PhysicsActiveComponent* partComp : physicsComponentList)
        {
            if (nullptr == partComp || partComp == this)
            {
                continue;
            }

            Ogre::SceneNode* partNode = partComp->getOwner()->getSceneNode();
            if (nullptr == partNode)
            {
                continue;
            }

            // world pose while still under Bed
            const Ogre::Vector3 worldPos = partNode->_getDerivedPosition();
            const Ogre::Quaternion worldOri = partNode->_getDerivedOrientation();

            // detach from Bed
            if (partNode->getParentSceneNode() == rootNode)
            {
                rootNode->removeChild(partNode);
            }

            // attach directly under Root
            if (nullptr != rootParent)
            {
                rootParent->addChild(partNode);
            }

            // IMPORTANT: just use worldPos/worldOri directly as local, assuming Root is identity
            partNode->setPosition(worldPos);
            partNode->setOrientation(worldOri);

            // kill compound body for child and recreate simple dynamic body if needed
            partComp->destroyBody();
            partComp->destroyCollision();
            partComp->createDynamicBody();
        }

        // 2) destroy compound body and recreate normal body for bed
        this->destroyBody();
        this->destroyCollision();
        this->createDynamicBody();
    }

    void PhysicsActiveComponent::setActivated(bool activated)
    {
        PhysicsComponent::setActivated(activated);
        this->activated->setValue(activated);

        if (nullptr == this->physicsBody)
        {
            return;
        }

        if (nullptr != this->ogreNewt && this->ogreNewt->isShuttingDown())
        {
            return;
        }

        if (false == activated)
        {
            // Wait for the running physics update FIRST. The force and torque callback is a
            // std::function bound to this component, and the physics thread may be calling it right
            // now; replacing it underneath that call is a data race. Only once Sync() has returned is
            // it safe to unbind, and only then is it safe for a caller to destroy this component.
            if (nullptr != this->ogreNewt)
            {
                this->ogreNewt->Sync();
            }

            this->physicsBody->removeForceAndTorqueCallback();

            // Only remove from world if it was actually added.
            // During createDynamicBody the body is not yet in the world -
            // in that case just store the flag and skip, the body will
            // simply never be added (enqueuePhysics checks m_isInWorld).
            if (this->physicsBody->isInWorld())
            {
                this->physicsBody->setUserData(OgreNewt::Any(nullptr));
                this->physicsBody->removeFromWorld();
            }
        }
        else
        {
            // Re-add to world if not already in it
            if (false == this->physicsBody->isInWorld())
            {
                this->ogreNewt->Sync();
                this->physicsBody->setUserData(OgreNewt::Any(static_cast<PhysicsComponent*>(this)));
                this->physicsBody->addToWorld();
            }

            if (this->savedMass > 0.0f)
            {
                this->physicsBody->setMassMatrix(this->savedMass, this->savedInertia);
            }
            this->physicsBody->unFreeze();
            this->physicsBody->setCustomForceAndTorqueCallback<PhysicsActiveComponent>(&PhysicsActiveComponent::moveCallback, this);
        }
    }

    bool PhysicsActiveComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void PhysicsActiveComponent::setGhost(bool ghost)
    {
        if (nullptr == this->physicsBody)
        {
            return;
        }

        if (nullptr != this->ogreNewt && this->ogreNewt->isShuttingDown())
        {
            return;
        }

        this->ghostActive = ghost;

        if (true == ghost)
        {
            // Remove force callback first — no more movement
            this->physicsBody->removeForceAndTorqueCallback();

            // Zero mass makes nd4 treat this as static in the solver,
            // but the body stays in the world so contacts still fire.
            // Safe to call from the logic thread because setMassMatrix
            // only writes m_mass/m_invMass — not touched by CalculateContacts.
            this->physicsBody->setMassMatrix(0.0f, Ogre::Vector3::ZERO);
            this->physicsBody->unFreeze();
            this->physicsBody->freeze();

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsActiveComponent] Ghost ON for: " + this->gameObjectPtr->getName());
        }
        else
        {
            // Restore full dynamic simulation
            if (this->savedMass > 0.0f)
            {
                this->physicsBody->setMassMatrix(this->savedMass, this->savedInertia);
            }
            this->physicsBody->unFreeze();
            this->physicsBody->setCustomForceAndTorqueCallback<PhysicsActiveComponent>(&PhysicsActiveComponent::moveCallback, this);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsActiveComponent] Ghost OFF for: " + this->gameObjectPtr->getName());
        }
    }

    bool PhysicsActiveComponent::isGhost(void) const
    {
        return this->ghostActive;
    }

    void PhysicsActiveComponent::setLinearDamping(Ogre::Real linearDamping)
    {
        this->linearDamping->setValue(linearDamping);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setLinearDamping(linearDamping);
        }
    }

    Ogre::Real PhysicsActiveComponent::getLinearDamping(void) const
    {
        return this->linearDamping->getReal();
    }

    void PhysicsActiveComponent::setAngularDamping(const Ogre::Vector3& angularDamping)
    {
        this->angularDamping->setValue(angularDamping);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setAngularDamping(angularDamping);
        }
    }

    const Ogre::Vector3 PhysicsActiveComponent::getAngularDamping(void) const
    {
        return this->angularDamping->getVector3();
    }

    void PhysicsActiveComponent::setDensity(Ogre::Real density)
    {
        this->density->setValue(density);
    }

    Ogre::Real PhysicsActiveComponent::getDensity(void) const
    {
        return this->density->getReal();
    }

    Ogre::Real PhysicsActiveComponent::getCurrentGravityStrength(void) const
    {
        return this->currentGravityStrength;
    }

    void PhysicsActiveComponent::setGyroscopicTorqueEnabled(bool gyroscopicTorque)
    {
        this->gyroscopicTorque->setValue(gyroscopicTorque);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->enableGyroscopicTorque(gyroscopicTorque);
        }
    }

    bool PhysicsActiveComponent::getGyroscopicTorqueEnabled(void) const
    {
        return this->gyroscopicTorque->getBool();
    }

    void PhysicsActiveComponent::setOmegaVelocity(const Ogre::Vector3& omegaVelocity)
    {
        this->physicsBody->setOmega(omegaVelocity);
    }

    void PhysicsActiveComponent::applyOmegaForceKeepUpright(Ogre::Real strength)
    {
        if (nullptr == this->physicsBody)
        {
            return;
        }

        // this->up and this->forward are computed every logic frame in
        // PhysicsActiveComponent::update() from gravityDirection and defaultDirection.
        // this->forward is already surface-projected, normalised, and accounts for
        // whatever defaultDirection the mesh uses (+X, -Z, etc.).

        // Re-project forward onto the surface plane to remove any floating point drift.
        Ogre::Vector3 surfaceForward = this->forward - this->forward.dotProduct(this->up) * this->up;
        if (surfaceForward.squaredLength() < 1e-6f)
        {
            // Degenerate: forward parallel to up. Kill angular velocity this frame.
            this->applyOmegaForce(Ogre::Vector3::ZERO);
            return;
        }
        surfaceForward.normalise();

        // Build the target orientation as a quaternion directly from the two basis vectors,
        // without going through a rotation matrix. This avoids any column-convention
        // assumption about which local axis is "forward" for this mesh.
        //
        // getRotationTo() gives the shortest-arc rotation from the body's current up
        // to the desired up (planet surface normal). We then apply a second rotation
        // to align forward within the horizontal plane.
        Ogre::Quaternion currentOrientation = this->physicsBody->getOrientation();

        // Step 1: compute the rotation that brings the body's current up axis to planet up.
        Ogre::Vector3 currentUp = currentOrientation * Ogre::Vector3::UNIT_Y;
        Ogre::Quaternion uprightRot = currentUp.getRotationTo(this->up);

        // Step 2: after applying uprightRot the body is level, but may have any yaw.
        // Compute the yaw correction: rotate the body's forward (after levelling) to
        // match surfaceForward, but only around the up axis.
        Ogre::Vector3 levelledForward = uprightRot * (currentOrientation * this->gameObjectPtr->getDefaultDirection());
        // Project levelledForward onto the horizontal plane
        levelledForward = levelledForward - levelledForward.dotProduct(this->up) * this->up;
        if (levelledForward.squaredLength() < 1e-6f)
        {
            // Cannot determine yaw -- apply only the upright correction.
            Ogre::Quaternion targetOrientation = uprightRot * currentOrientation;
            targetOrientation.normalise();
            this->applyOmegaForceRotateTo(targetOrientation, Ogre::Vector3::UNIT_SCALE, strength);
            return;
        }
        levelledForward.normalise();

        Ogre::Quaternion yawRot = levelledForward.getRotationTo(surfaceForward);

        // Combine: first level the body, then correct yaw.
        Ogre::Quaternion targetOrientation = yawRot * uprightRot * currentOrientation;
        targetOrientation.normalise();

        // Drive all three axes toward the target orientation.
        // This corrects yaw, pitch and roll simultaneously every frame,
        // preventing roll drift on spherical planet surfaces.
        this->applyOmegaForceRotateTo(targetOrientation, Ogre::Vector3::UNIT_SCALE, strength);
    }

    Ogre::Vector3 PhysicsActiveComponent::getOmegaVelocity(void) const
    {
        return this->physicsBody->getOmega();
    }

    Ogre::Vector3 PhysicsActiveComponent::getGravityDirection(void)
    {
        // Ensures the latest updated gravity value is read
        while (false == this->gravityUpdated.test_and_set())
            ; // Waits until a new update is available
        return this->gravityDirection;
    }

    void PhysicsActiveComponent::setOmegaVelocityRotateTo(const Ogre::Quaternion& resultOrientation, const Ogre::Vector3& axes, Ogre::Real strength)
    {
        if (nullptr == this->physicsBody)
        {
            return;
        }

        // Compute difference in orientation
        Ogre::Quaternion diffOrientation = this->physicsBody->getOrientation().Inverse() * resultOrientation;

        // Convert quaternion difference to angular velocity
        Ogre::Vector3 angularVelocity;
        Ogre::Degree angle;
        Ogre::Vector3 rotationAxis;

        diffOrientation.ToAngleAxis(angle, rotationAxis);

        // Ensure the rotation axis is valid (ToAngleAxis can return zero rotation)
        if (rotationAxis.isZeroLength())
        {
            return;
        }

        // Scale by strength
        angularVelocity = rotationAxis * angle.valueRadians() * strength;

        // Filter by axes
        angularVelocity.x *= axes.x;
        angularVelocity.y *= axes.y;
        angularVelocity.z *= axes.z;

        // Apply omega force
        this->setOmegaVelocity(angularVelocity);
    }

    void PhysicsActiveComponent::setOmegaVelocityRotateToDirection(const Ogre::Vector3& resultDirection, Ogre::Real strength)
    {
        if (nullptr == this->physicsBody)
        {
            return;
        }

        // Get the current forward direction from the physics body's orientation
        Ogre::Vector3 currentDir = this->physicsBody->getOrientation() * this->gameObjectPtr->getDefaultDirection();

        // Compute the rotation required to align currentDir with targetDir
        Ogre::Quaternion rotationQuat = currentDir.getRotationTo(resultDirection);

        // Convert quaternion rotation into angular velocity
        Ogre::Vector3 angularVelocity;
        Ogre::Degree angle;
        Ogre::Vector3 rotationAxis;

        rotationQuat.ToAngleAxis(angle, rotationAxis);

        // Ensure the rotation axis is valid (ToAngleAxis can return zero rotation)
        if (rotationAxis.isZeroLength())
        {
            return;
        }

        // Scale angular velocity by rotation strength
        angularVelocity = rotationAxis * angle.valueRadians() * strength;

        // Apply omega force to rotate towards the desired direction
        this->applyOmegaForce(angularVelocity);
    }

    void PhysicsActiveComponent::addImpulse(const Ogre::Vector3& deltaVector)
    {
        this->physicsBody->addImpulse(deltaVector, this->physicsBody->getPosition(), 1.0f / this->ogreNewt->getDesiredFps());
    }

    void PhysicsActiveComponent::setVelocity(const Ogre::Vector3& velocity)
    {
        this->physicsBody->setVelocity(velocity);
    }

    void PhysicsActiveComponent::setDirectionVelocity(Ogre::Real speed)
    {
        Ogre::Vector3 currentDirection = this->gameObjectPtr->getOrientation() * this->gameObjectPtr->getDefaultDirection();
        this->setVelocity(currentDirection * speed);
    }

    Ogre::Vector3 PhysicsActiveComponent::getVelocity(void) const
    {
        if (nullptr != this->physicsBody)
        {
            return this->physicsBody->getVelocity();
        }
        else
        {
            return Ogre::Vector3::ZERO;
        }
    }

    void PhysicsActiveComponent::resetForce(void)
    {
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setVelocity(Ogre::Vector3::ZERO);
            this->physicsBody->setOmega(Ogre::Vector3::ZERO);
            this->clearLatchedValues();
        }
    }

    void PhysicsActiveComponent::applyForce(const Ogre::Vector3& force)
    {
        // Set the command values
        this->forceCommand.vectorValue = force;

        // Mark as pending - this will be seen by the physics thread
        this->forceCommand.pending.store(true);
    }

    void PhysicsActiveComponent::applyRequiredForceForVelocity(const Ogre::Vector3& velocity)
    {
        // Set the command values
        this->requiredVelocityForForceCommand.vectorValue = velocity;

        // Mark as pending - this will be seen by the physics thread
        this->requiredVelocityForForceCommand.pending.store(true);
    }

    void PhysicsActiveComponent::applyRequiredForceForJumpVelocity(const Ogre::Vector3& velocity)
    {
        this->jumpForceCommand.vectorValue = velocity;
        this->jumpForceCommand.pending.store(true);
    }

    void PhysicsActiveComponent::applyDirectionForce(Ogre::Real speed)
    {
        Ogre::Vector3 currentDirection = this->gameObjectPtr->getOrientation() * this->gameObjectPtr->getDefaultDirection();
        this->applyRequiredForceForVelocity(currentDirection * speed);
    }

    Ogre::Vector3 PhysicsActiveComponent::getCurrentForceForVelocity(void) const
    {
        return this->requiredVelocityForForceCommand.vectorValue;
    }

    Ogre::Vector3 PhysicsActiveComponent::getForce(void) const
    {
        if (nullptr != this->physicsBody)
        {
            return this->physicsBody->getForce();
        }
        else
        {
            return Ogre::Vector3::ZERO;
        }
    }

    void PhysicsActiveComponent::applyOmegaForce(const Ogre::Vector3& omegaForce)
    {
        // Set the command values
        this->omegaForceCommand.vectorValue = omegaForce;

        // Mark as pending - this will be seen by the physics thread
        this->omegaForceCommand.pending.store(true);
    }

    void PhysicsActiveComponent::applyOmegaForceRotateTo(const Ogre::Quaternion& resultOrientation, const Ogre::Vector3& axes, Ogre::Real strength)
    {
        if (nullptr == this->physicsBody)
        {
            return;
        }

        Ogre::Quaternion current = this->physicsBody->getOrientation();
        Ogre::Quaternion diffOrientation = current.Inverse() * resultOrientation;

        // Ensure shortest path
        if (diffOrientation.w < 0.0f)
        {
            diffOrientation = -diffOrientation;
        }

        Ogre::Degree angle;
        Ogre::Vector3 rotationAxis;
        diffOrientation.ToAngleAxis(angle, rotationAxis);

        // Bug: the old guard tested rotationAxis.isZeroLength(), which is practically never
        // true - ToAngleAxis() returns a NORMALISED axis even for a zero angle (typically
        // 1,0,0), so its length is 1. The "already aligned" case lives in the ANGLE, not in
        // the axis. Without a real stop condition the latched omega kept a tiny residual value
        // and was re-applied every substep, so the body never came to rest.
        const Ogre::Degree ANGLE_TOLERANCE(0.5f);

        if (angle < ANGLE_TOLERANCE || true == rotationAxis.isZeroLength())
        {
            // Kill any residual angular velocity and release the latch, so ordinary physics
            // can rotate the body again.
            this->applyOmegaForce(Ogre::Vector3::ZERO);
            return;
        }

        // Convert to world space axis
        rotationAxis = current * rotationAxis;
        rotationAxis.normalise();

        // Clamp desired omega - never exceed a safe angular speed.
        // Without this, a 180-degree error with strength=5 gives ~15 rad/s
        // which overshoots every frame and oscillates forever.
        const Ogre::Real MAX_OMEGA = 2.0f; // rad/s - tune this

        Ogre::Real desiredSpeed = std::min(angle.valueRadians() * strength, MAX_OMEGA);

        Ogre::Vector3 angularVelocity = rotationAxis * desiredSpeed;

        // Filter by axes
        angularVelocity.x *= axes.x;
        angularVelocity.y *= axes.y;
        angularVelocity.z *= axes.z;

        // After filtering, the remaining rotation may be negligible even though the raw angle
        // was not - e.g. a pure pitch error while only the Y axis is allowed. Treat that as
        // done as well, otherwise the latch would hold a value that can never reduce the error.
        if (angularVelocity.squaredLength() < 0.0001f)
        {
            this->applyOmegaForce(Ogre::Vector3::ZERO);
            return;
        }

        this->applyOmegaForce(angularVelocity);
    }

    void PhysicsActiveComponent::applyOmegaForceRotateToDirection(const Ogre::Vector3& resultDirection, Ogre::Real strength)
    {
        if (nullptr == this->physicsBody)
        {
            return;
        }

        // Get the current forward direction from the physics body's orientation
        Ogre::Vector3 currentDir = this->physicsBody->getOrientation() * this->gameObjectPtr->getDefaultDirection();

        // Compute the rotation required to align currentDir with targetDir
        Ogre::Quaternion rotationQuat = currentDir.getRotationTo(resultDirection);

        // Convert quaternion rotation into angular velocity
        Ogre::Vector3 angularVelocity;
        Ogre::Degree angle;
        Ogre::Vector3 rotationAxis;

        rotationQuat.ToAngleAxis(angle, rotationAxis);

        // Ensure the rotation axis is valid (ToAngleAxis can return zero rotation)
        if (rotationAxis.isZeroLength())
        {
            return;
        }

        // Scale angular velocity by rotation strength
        angularVelocity = rotationAxis * angle.valueRadians() * strength;

        // Apply omega force to rotate towards the desired direction
        this->applyOmegaForce(angularVelocity);
    }

    void PhysicsActiveComponent::setMass(Ogre::Real mass)
    {
        if (mass <= 0.0f)
        {
            mass = 1.0f;
        }
        this->mass->setValue(mass);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setMassMatrix(mass, this->savedInertia);
            this->physicsBody->getMassMatrix(this->savedMass, this->savedInertia);
        }
    }

    Ogre::Real PhysicsActiveComponent::getMass(void) const
    {
        return this->mass->getReal();
    }

    void PhysicsActiveComponent::setMassOrigin(const Ogre::Vector3& massOrigin)
    {
        this->massOrigin->setValue(massOrigin);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setCenterOfMass(massOrigin);
        }
    }

    const Ogre::Vector3 PhysicsActiveComponent::getMassOrigin(void) const
    {
        return this->massOrigin->getVector3();
    }

    void PhysicsActiveComponent::setGravity(const Ogre::Vector3& gravity)
    {
        this->gravity->setValue(gravity);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setGravity(gravity);
        }
    }

    const Ogre::Vector3 PhysicsActiveComponent::getGravity(void) const
    {
        return this->gravity->getVector3();
    }

    void PhysicsActiveComponent::setMaxSpeed(Ogre::Real maxSpeed)
    {
        this->maxSpeed->setValue(maxSpeed);
    }

    Ogre::Real PhysicsActiveComponent::getMaxSpeed(void) const
    {
        return this->maxSpeed->getReal();
    }

    void PhysicsActiveComponent::setMinSpeed(Ogre::Real minSpeed)
    {
        this->minSpeed->setValue(minSpeed);
    }

    Ogre::Real PhysicsActiveComponent::getMinSpeed(void) const
    {
        return this->minSpeed->getReal();
    }

    void PhysicsActiveComponent::setSpeed(Ogre::Real speed)
    {
        this->speed->setValue(speed);
    }

    Ogre::Real PhysicsActiveComponent::getSpeed(void) const
    {
        return this->speed->getReal();
    }

    void PhysicsActiveComponent::setConstraintDirection(const Ogre::Vector3& constraintDirection)
    {
        if (true == constraintDirection.isZeroLength())
        {
            if (nullptr != this->upVector)
            {
                this->releaseConstraintDirection();
            }
        }

        this->constraintDirection->setValue(constraintDirection);
        // Only set pin, if there is no constraint axis, because constraint axis also uses pin
        if (nullptr != this->physicsBody && Ogre::Vector3::ZERO != constraintDirection && nullptr == this->upVector)
        {
            this->upVector = new OgreNewt::UpVector(this->physicsBody, constraintDirection);
        }
        else if (nullptr != this->upVector)
        {
            this->upVector->setPin(this->physicsBody, constraintDirection);
        }
    }

    const Ogre::Vector3 PhysicsActiveComponent::getConstraintDirection(void) const
    {
        return this->constraintDirection->getVector3();
    }

    void PhysicsActiveComponent::releaseConstraintDirection(void)
    {
        if (nullptr != this->upVector)
        {
            this->upVector->destroyJoint(this->ogreNewt);
            delete this->upVector;
            this->upVector = nullptr;
        }
    }

    void PhysicsActiveComponent::setConstraintAxis(const Ogre::Vector3& constraintAxis)
    {
        this->releaseConstraintAxis();

        // Representantive axis
        // E.g. 0 0 1, means motion is possible on x,y axis
        this->constraintAxis->setValue(constraintAxis);

        if (nullptr != this->physicsBody && Ogre::Vector3::ZERO != this->constraintAxis->getVector3())
        {
            this->planeConstraint = new OgreNewt::PlaneConstraint(this->physicsBody, nullptr, this->physicsBody->getPosition(), this->constraintAxis->getVector3());
        }
    }

    void PhysicsActiveComponent::releaseConstraintAxis(void)
    {
        if (nullptr != this->planeConstraint)
        {
            this->planeConstraint->destroyJoint(this->ogreNewt);
            delete this->planeConstraint;
            this->planeConstraint = nullptr;
        }
    }

    void PhysicsActiveComponent::releaseConstraintAxisPin(void)
    {
        // Pin can also be set for plane constraint
        if (nullptr != this->planeConstraint)
        {
            // this->planeConstraint->setPin(Ogre::Vector3::ZERO);
        }
    }

    void PhysicsActiveComponent::setCollisionDirection(const Ogre::Vector3& collisionDirection)
    {
        this->collisionDirection->setValue(collisionDirection);
        this->reCreateCollision();
    }

    const Ogre::Vector3 PhysicsActiveComponent::getCollisionDirection(void) const
    {
        return this->collisionDirection->getVector3();
    }

    void PhysicsActiveComponent::setCollisionPosition(const Ogre::Vector3& collisionPosition)
    {
        this->collisionPosition->setValue(collisionPosition);
        this->reCreateCollision();
    }

    const Ogre::Vector3 PhysicsActiveComponent::getCollisionPosition(void) const
    {
        return this->collisionPosition->getVector3();
    }

    void PhysicsActiveComponent::setCollisionSize(const Ogre::Vector3& collisionSize)
    {
        this->collisionSize->setValue(collisionSize);
        this->reCreateCollision();
    }

    const Ogre::Vector3 PhysicsActiveComponent::getCollisionSize(void) const
    {
        return this->collisionSize->getVector3();
    }

    const Ogre::Vector3 PhysicsActiveComponent::getConstraintAxis(void) const
    {
        return this->constraintAxis->getVector3();
    }

    void PhysicsActiveComponent::setAsSoftBody(bool asSoftBody)
    {
        this->asSoftBody->setValue(asSoftBody);
        if (true == asSoftBody)
        {
            this->createSoftBody();
        }
        /*else
        {
            this->reCreateCollision();
        }*/

        if (nullptr != this->physicsBody)
        {
            // this->physicsBody->setIsSoftBody(asSoftBody);
        }
    }

    bool PhysicsActiveComponent::getIsSoftBody(void) const
    {
        return this->asSoftBody->getBool();
    }

    void PhysicsActiveComponent::setGravitySourceCategory(const Ogre::String& gravitySourceCategory)
    {
        this->gravitySourceCategory->setValue(gravitySourceCategory);

        this->gravitySourceGameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromCategory(gravitySourceCategory);
    }

    Ogre::String PhysicsActiveComponent::getGravitySourceCategory(void) const
    {
        return this->gravitySourceCategory->getString();
    }

    bool PhysicsActiveComponent::reCreateBodyForItem(Ogre::Item* item)
    {
        if (nullptr == item)
        {
            return false;
        }

        // Step 1: destroy existing body and collision
        this->destroyCollision();
        this->destroyBody();

        // Step 2: create collision from the explicit item
        Ogre::Vector3 inertia = Ogre::Vector3(1.0f, 1.0f, 1.0f);
        Ogre::Quaternion collisionOrientation = Ogre::Quaternion::IDENTITY;
        if (Ogre::Vector3::ZERO != this->collisionDirection->getVector3())
        {
            collisionOrientation = MathHelper::getInstance()->degreesToQuat(this->collisionDirection->getVector3());
        }

        Ogre::Vector3 calculatedMassOrigin = Ogre::Vector3::ZERO;
        OgreNewt::CollisionPtr collisionPtr;

        GraphicsModule::RenderCommand renderCommand = [this, &inertia, collisionOrientation, &calculatedMassOrigin, &collisionPtr]()
        {
            collisionPtr = this->createDynamicCollision(inertia, this->collisionSize->getVector3(), this->collisionPosition->getVector3(), collisionOrientation, calculatedMassOrigin, this->gameObjectPtr->getCategoryId());
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsActiveComponent::reCreateCollisionForItem");

        // Step 3: create new body — mirrors createDynamicBody exactly
        this->physicsBody = new OgreNewt::Body(this->ogreNewt, this->gameObjectPtr->getSceneManager(), collisionPtr);
        NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->registerRenderCallbackForBody(this->physicsBody);

        if (Ogre::Vector3::ZERO != this->massOrigin->getVector3())
        {
            calculatedMassOrigin = this->massOrigin->getVector3();
        }

        Ogre::Real weightedMass = this->mass->getReal();
        inertia *= weightedMass;
        this->physicsBody->setMassMatrix(weightedMass, inertia);
        this->physicsBody->getMassMatrix(this->savedMass, this->savedInertia);
        this->physicsBody->setCenterOfMass(calculatedMassOrigin);
        this->physicsBody->setGravity(this->gravity->getVector3());
        this->physicsBody->setLinearDamping(this->linearDamping->getReal());
        this->physicsBody->setAngularDamping(this->angularDamping->getVector3());
        this->physicsBody->setUserData(OgreNewt::Any(static_cast<PhysicsComponent*>(this)));

        this->physicsBody->attachNode(this->gameObjectPtr->getSceneNode());
        this->setPosition(this->initialPosition);
        this->setOrientation(this->initialOrientation);
        this->setConstraintAxis(this->constraintAxis->getVector3());
        this->setConstraintDirection(this->constraintDirection->getVector3());
        this->setCollidable(this->collidable->getBool());
        this->physicsBody->setType(this->gameObjectPtr->getCategoryId());

        const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), this->ogreNewt);
        this->physicsBody->setMaterialGroupID(materialId);
        this->setActivated(this->activated->getBool());

        return this->physicsBody;
    }

    /*void PhysicsActiveComponent::setDefaultPoseName(const Ogre::String& defaultPoseName)
    {
        this->defaultPoseName = defaultPoseName;
    }

    const Ogre::String PhysicsActiveComponent::getDefaultPoseName(void) const
    {
        return this->defaultPoseName;
    }*/

    bool PhysicsActiveComponent::getHasAttraction(void) const
    {
        return this->hasAttraction;
    }

    bool PhysicsActiveComponent::getHasSpring(void) const
    {
        return this->hasSpring;
    }

    void PhysicsActiveComponent::actualizeValue(Variant* attribute)
    {
        this->actualizeCommonValue(attribute);
    }

    void PhysicsActiveComponent::actualizeCommonValue(Variant* attribute)
    {
        PhysicsComponent::actualizeValue(attribute);

        if (PhysicsActiveComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (GameObject::AttrClampY() == attribute->getName())
        {
            // Clamp physics y coordinate, if activated and something to clamp to
            if (nullptr != this->physicsBody)
            {
                this->setPosition(this->physicsBody->getPosition().x, this->gameObjectPtr->getSceneNode()->getPosition().y, this->physicsBody->getPosition().z);
            }
        }
        else if (PhysicsActiveComponent::AttrCollisionSize() == attribute->getName())
        {
            this->setCollisionSize(attribute->getVector3());
        }
        else if (PhysicsActiveComponent::AttrCollisionPosition() == attribute->getName())
        {
            this->setCollisionPosition(attribute->getVector3());
        }
        else if (PhysicsActiveComponent::AttrCollisionDirection() == attribute->getName())
        {
            this->setCollisionDirection(attribute->getVector3());
        }
        else if (PhysicsComponent::AttrMass() == attribute->getName())
        {
            this->setMass(attribute->getReal());
        }
        else if (PhysicsActiveComponent::AttrMassOrigin() == attribute->getName())
        {
            this->setMassOrigin(attribute->getVector3());
        }
        else if (PhysicsActiveComponent::AttrLinearDamping() == attribute->getName())
        {
            this->setLinearDamping(attribute->getReal());
        }
        else if (PhysicsActiveComponent::AttrAngularDamping() == attribute->getName())
        {
            this->setAngularDamping(attribute->getVector3());
        }
        else if (PhysicsActiveComponent::AttrDensity() == attribute->getName())
        {
            this->setDensity(attribute->getReal());
        }
        else if (PhysicsActiveComponent::AttrGravity() == attribute->getName())
        {
            this->setGravity(attribute->getVector3());
        }
        else if (PhysicsActiveComponent::AttrGravitySourceCategory() == attribute->getName())
        {
            this->gravitySourceCategory->setValue(attribute->getString());
        }
        else if (PhysicsActiveComponent::AttrConstraintDirection() == attribute->getName())
        {
            this->setConstraintDirection(attribute->getVector3());
        }
        else if (PhysicsActiveComponent::AttrForce() == attribute->getName())
        {
            this->applyForce(attribute->getVector3());
        }
        else if (PhysicsActiveComponent::AttrSpeed() == attribute->getName())
        {
            this->speed->setValue(attribute->getReal());
            // Is this necessary?
            // this->minSpeed->setValue(attribute->getReal());
        }
        else if (PhysicsActiveComponent::AttrMaxSpeed() == attribute->getName())
        {
            this->maxSpeed->setValue(attribute->getReal());
        }
        else if (PhysicsActiveComponent::AttrMinSpeed() == attribute->getName())
        {
            this->minSpeed->setValue(attribute->getReal());
        }
        else if (PhysicsComponent::AttrCollisionType() == attribute->getName())
        {
            // Only do something if the collision type changed
            this->setCollisionType(attribute->getListSelectedValue());
        }
        else if (PhysicsActiveComponent::AttrConstraintAxis() == attribute->getName())
        {
            this->setConstraintAxis(attribute->getVector3());
        }
        else if (PhysicsActiveComponent::AttrAsSoftBody() == attribute->getName())
        {
            this->setAsSoftBody(attribute->getBool());
        }
        else if (PhysicsActiveComponent::AttrEnableGyroscopicTorque() == attribute->getName())
        {
            this->setGyroscopicTorqueEnabled(attribute->getBool());
        }
        else if (PhysicsComponent::AttrCollidable() == attribute->getName())
        {
            this->setCollidable(attribute->getBool());
        }
    }

    void PhysicsActiveComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        this->writeCommonProperties(propertiesXML, doc);
    }

    void PhysicsActiveComponent::writeCommonProperties(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CollisionSize"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->collisionSize->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OffsetPosition"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->collisionPosition->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OffsetDirection"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->collisionDirection->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Mass"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->mass->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MassOrigin"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->massOrigin->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LinearDamping"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->linearDamping->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AngularDamping"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->angularDamping->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Density"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->density->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Gravity"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->gravity->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "GravitySourceCategory"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->gravitySourceCategory->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ConstraintDirection"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->constraintDirection->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Speed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->speed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MinSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->minSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MaxSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        /*propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DefaultPoseName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->defaultPoseName)));
        propertiesXML->append_node(propertyXML);*/

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CollisionType"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->collisionType->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ConstraintAxis"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->constraintAxis->getVector3())));
        propertiesXML->append_node(propertyXML);

        /*propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AsSoftBody"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->asSoftBody->getBool())));
        propertiesXML->append_node(propertyXML);*/

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "EnableGyroscopicTorque"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->gyroscopicTorque->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Collidable"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->collidable->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    void PhysicsActiveComponent::showDebugData(void)
    {
        GameObjectComponent::showDebugData();
        if (nullptr != this->physicsBody)
        {
            GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->physicsBody->showDebugCollision(false, this->bShowDebugData);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsActiveComponent::showDebugData");
        }
    }

    PhysicsActiveComponent::ContactData PhysicsActiveComponent::getContactBelow(int index, const Ogre::Vector3& offset, bool forceDrawLine, unsigned int categoryIds, bool useLocalOrientation)
    {
        if (nullptr == this->physicsBody)
        {
            return ContactData();
        }

        GameObject* gameObject = nullptr;
        Ogre::Real height = 500.0f; // Default invalid value for checking
        Ogre::Real slope = 0.0f;
        Ogre::Vector3 normal = Ogre::Vector3::ZERO;

        Ogre::Vector3 charPoint = Ogre::Vector3::ZERO;
        Ogre::Vector3 rayEndPoint = Ogre::Vector3::ZERO;
        Ogre::Vector3 targetDir = Ogre::Vector3::ZERO;

        if (false == useLocalOrientation)
        {
            targetDir = this->gravityDirection.isZeroLength() ? Ogre::Vector3::NEGATIVE_UNIT_Y : this->gravityDirection;
            charPoint = this->physicsBody->getPosition() + offset;
            rayEndPoint = charPoint + (targetDir * 500.0f);
        }
        else
        {
            // Compute the world-space position of the offset point (where the ray starts)
            charPoint = this->physicsBody->getPosition() + (this->physicsBody->getOrientation() * offset);

            // Compute the local downward direction, transformed into world space
            targetDir = this->physicsBody->getOrientation() * Ogre::Vector3::NEGATIVE_UNIT_Y;

            // Compute the end point of the ray by extending it downward
            rayEndPoint = charPoint + (targetDir * 500.0f); // 500 units below
        }

        // Create ray along the rotated downward direction
        // OgreNewt::BasicRaycast ray(this->ogreNewt, charPoint, rayEndPoint, true);

        // The own body is excluded here. A ray that starts inside its own collision hull
        // reports that hull as the closest hit, and since OgreNewt's ray callback is a
        // CLOSEST hit callback that shrinks the clip parameter, nothing behind it is ever
        // reported - the ground was simply never found. Measured with the 2D player: his
        // capsule has radius 0.3 while the ground rays spread only 0.224 sideways once he is
        // yawed by 90 degrees, so every ray started inside the capsule and returned the
        // player himself.
        // Attention: only the given categories. The player has the cudgel (Category Weapon, a kinematic hit box 1.2 m thick) at his hand: during
        // a salto the hand swings below the feet, the ray hit the box, the player was "on the ground" at once and the salto ended right after its
        // start. With the categories filtered in the ray itself, the ray passes such a body and finds the ground behind it.
        CategoryRaycast ray(categoryIds);
        ray.setIgnoreBody(this->physicsBody);
        ray.go(this->ogreNewt, charPoint, rayEndPoint, true);

        if (this->bShowDebugData || forceDrawLine)
        {
            // Get a key from id and user index to match a line when drawing is enabled
            Ogre::String key = std::to_string(this->gameObjectPtr->getId()) + std::to_string(index) + "getContactBelow";
            auto it = this->drawLineMap.find(key);
            if (it == this->drawLineMap.cend())
            {
                NOWA::GraphicsModule::RenderCommand command = [this, key, charPoint, rayEndPoint]
                {
                    Ogre::SceneNode* debugLineNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();
                    debugLineNode->setName("getContactBelow");
                    Ogre::ManualObject* debugLineObject = this->gameObjectPtr->getSceneManager()->createManualObject();
                    debugLineObject->setQueryFlags(0 << 0);
                    debugLineObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                    debugLineObject->setCastShadows(false);
                    debugLineNode->attachObject(debugLineObject);
                    this->drawLineMap.emplace(key, std::make_pair(debugLineNode, debugLineObject));
                    debugLineObject->clear();
                    debugLineObject->begin("RedNoLighting", Ogre::OperationType::OT_LINE_LIST);
                    debugLineObject->position(charPoint);
                    debugLineObject->index(0);
                    debugLineObject->position(rayEndPoint);
                    debugLineObject->index(1);
                    debugLineObject->end();
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(command), "CameraBehaviorComponent::setActivated");
            }
            else
            {
                // Attention: the pointer is captured, not the iterator 'it'. The iterator dies with the next emplace (rehash) and with
                // destroyLineMap, while the closure still runs on the render thread -> ManualObject::clear on garbage.
                Ogre::ManualObject* trackedLineObject = it->second.second;
                auto closureFunction = [trackedLineObject, charPoint, rayEndPoint](Ogre::Real renderDt)
                {
                    Ogre::ManualObject* debugLineObject = trackedLineObject;
                    debugLineObject->clear();
                    debugLineObject->begin("RedNoLighting", Ogre::OperationType::OT_LINE_LIST);
                    debugLineObject->position(charPoint);
                    debugLineObject->index(0);
                    debugLineObject->position(rayEndPoint);
                    debugLineObject->index(1);
                    debugLineObject->end();
                };
                Ogre::String id = this->getLineClosureId(it->first);
                NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
            }
        }

        // Back to the plain closest hit: the self exclusion now happens in the ray's own
        // prefilter (see setIgnoreBody above), so the nearest hit reported here can no
        // longer be this body. Walking multiple hits was pointless anyway - OgreNewt's
        // BasicRaycast stores at most ONE entry, because its ray callback shrinks the clip
        // parameter to the closest contact and Newton stops reporting anything behind it.
        OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();
        if (info.mBody)
        {
            unsigned int type = info.mBody->getType();
            unsigned int finalType = type & categoryIds;

            if (type == finalType)
            {
                height = info.mDistance * 500.0f;

                normal = info.mNormal;
                slope = Ogre::Math::ACos(-targetDir.dotProduct(normal) / (targetDir.length() * normal.length())).valueDegrees();

                Ogre::SceneNode* tempNode = static_cast<Ogre::SceneNode*>(info.mBody->getOgreNode());
                if (nullptr == tempNode)
                {
                    // No scene node (e.g. a PlanetTerraComponent LOD collision tile): the game object comes from the body user data
                    return PhysicsActiveComponent::ContactData(getGameObjectFromBodyUserData(info.mBody), height, normal, slope);
                }

                const Ogre::Any& userAny = tempNode->getUserObjectBindings().getUserAny();
                if (!userAny.isEmpty())
                {
                    try
                    {
                        gameObject = Ogre::any_cast<GameObject*>(userAny);
                    }
                    catch (Ogre::Exception&)
                    {
                        return PhysicsActiveComponent::ContactData(nullptr, height, normal, slope);
                    }
                }
            }
        }

        return PhysicsActiveComponent::ContactData(gameObject, height, normal, slope);
    }

    PhysicsActiveComponent::ContactData PhysicsActiveComponent::getContactAhead(int index, const Ogre::Vector3& offset, Ogre::Real length, bool forceDrawLine, unsigned int categoryIds)
    {
        if (nullptr == this->physicsBody)
        {
            return ContactData();
        }

        GameObject* gameObject = nullptr;
        Ogre::Real height = 500.0f;
        Ogre::Real slope = 0.0f;
        Ogre::Vector3 normal = Ogre::Vector3::UNIT_SCALE * 100.0f;
        Ogre::Vector3 rayEndPoint = Ogre::Vector3::ZERO;
        Ogre::Vector3 targetDir = Ogre::Vector3::ZERO;

        // Get the default direction (mesh forward direction)
        Ogre::Vector3 defaultDir = this->gameObjectPtr->getDefaultDirection();

        // Create a rotation from the Z-axis to the default direction
        Ogre::Quaternion defaultRot = Ogre::Vector3::UNIT_Z.getRotationTo(defaultDir);

        // Apply both the default rotation and the body's orientation to the offset
        Ogre::Vector3 charPoint = this->physicsBody->getPosition() + (this->physicsBody->getOrientation() * defaultRot * offset);

        // Get the forward direction in world space
        Ogre::Vector3 forwardDir = this->physicsBody->getOrientation() * defaultDir;

        // If we have a gravity direction, we need to adjust our "ahead" direction to be perpendicular to gravity
        if (false == this->gravityDirection.isZeroLength())
        {
            // Project the forward direction onto the plane perpendicular to gravity
            // by removing the component of forward that's parallel to gravity
            Ogre::Real dot = forwardDir.dotProduct(this->gravityDirection);
            forwardDir = forwardDir - (this->gravityDirection * dot);

            // If after projection we have a zero vector (rare case where forward was exactly parallel to gravity)
            // we need a fallback direction
            if (true == forwardDir.isZeroLength())
            {
                // Create an arbitrary perpendicular vector to gravity
                if (this->gravityDirection != Ogre::Vector3::UNIT_X)
                {
                    forwardDir = this->gravityDirection.crossProduct(Ogre::Vector3::UNIT_X);
                }
                else
                {
                    forwardDir = this->gravityDirection.crossProduct(Ogre::Vector3::UNIT_Y);
                }
            }

            // Normalize to ensure we have a unit direction
            forwardDir.normalise();
        }

        // Compute the end point of the ray by extending it in the forward direction
        rayEndPoint = charPoint + (forwardDir * length);

        // Create ray along the adjusted forward direction
        // OgreNewt::BasicRaycast ray(this->ogreNewt, charPoint, rayEndPoint, true);
        // The own body is excluded here. A ray that starts inside its own collision hull
        // reports that hull as the closest hit, and since OgreNewt's ray callback is a
        // CLOSEST hit callback that shrinks the clip parameter, nothing behind it is ever
        // reported - the ground was simply never found. Measured with the 2D player: his
        // capsule has radius 0.3 while the ground rays spread only 0.224 sideways once he is
        // yawed by 90 degrees, so every ray started inside the capsule and returned the
        // player himself.
        OgreNewt::BasicRaycast ray;
        ray.setIgnoreBody(this->physicsBody);
        ray.go(this->ogreNewt, charPoint, rayEndPoint, true);
        OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();

        if (true == this->bShowDebugData || true == forceDrawLine)
        {
            // Get a key from id and user index to match a line, when line drawing is set to on
            Ogre::String key = std::to_string(this->gameObjectPtr->getId()) + std::to_string(index) + "getContactAhead";
            auto it = this->drawLineMap.find(key);
            if (it == this->drawLineMap.cend())
            {
                NOWA::GraphicsModule::RenderCommand debugLineCommand = [this, key, charPoint, rayEndPoint]()
                {
                    Ogre::SceneNode* debugLineNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();
                    debugLineNode->setName("getContactAhead");
                    Ogre::ManualObject* debugLineObject = this->gameObjectPtr->getSceneManager()->createManualObject();
                    debugLineObject->setQueryFlags(0 << 0);
                    debugLineObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                    debugLineObject->setCastShadows(false);
                    debugLineNode->attachObject(debugLineObject);
                    this->drawLineMap.emplace(key, std::make_pair(debugLineNode, debugLineObject));
                    debugLineObject->clear();
                    debugLineObject->begin("RedNoLighting", Ogre::OperationType::OT_LINE_LIST);
                    debugLineObject->position(charPoint);
                    debugLineObject->index(0);
                    debugLineObject->position(rayEndPoint);
                    debugLineObject->index(1);
                    debugLineObject->end();
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(debugLineCommand), "PhysicsActiveComponent::debugLine");
            }
            else
            {
                // ENQUEUE_RENDER_COMMAND_MULTI("PhysicsActiveComponent::getContactAhead::Draw", _3(it, charPoint, rayEndPoint),
                // {
                // Attention: the pointer is captured, not the iterator 'it'. The iterator dies with the next emplace (rehash) and with
                // destroyLineMap, while the closure still runs on the render thread -> ManualObject::clear on garbage.
                Ogre::ManualObject* trackedLineObject = it->second.second;
                auto closureFunction = [trackedLineObject, charPoint, rayEndPoint](Ogre::Real renderDt)
                {
                    Ogre::ManualObject* debugLineObject = trackedLineObject;
                    debugLineObject->clear();
                    debugLineObject->begin("RedNoLighting", Ogre::OperationType::OT_LINE_LIST);
                    debugLineObject->position(charPoint);
                    debugLineObject->index(0);
                    debugLineObject->position(rayEndPoint);
                    debugLineObject->index(1);
                    debugLineObject->end();
                };
                Ogre::String id = this->getLineClosureId(it->first);
                NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
                // });
            }
        }

        // get contact result
        // OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();
        if (info.mBody)
        {
            unsigned int type = info.mBody->getType();
            unsigned int finalType = type & categoryIds;
            if (type == finalType)
            {
                //* 500 da bei der distanz ein Wert zwischen [0,1] rauskommt also zb. 0.0019
                // Die Distanz ist relativ zur Länge des Raystrahls
                // d. h. wenn der Raystrahl nichts mehr trifft wird in diesem Fall
                // die Distanz > 500, da prozentural, es wird vorher skaliert
                height = info.mDistance * 500.0f;

                // Y
                //|
                //|___ Normale
                // Winkel zwischen Y-Richtung und der normalen eines Objektes errechnen
                Ogre::Vector3 vec = Ogre::Vector3::UNIT_Y;
                normal = info.mNormal;
                slope = Ogre::Math::ACos(vec.dotProduct(normal) / (vec.length() * normal.length())).valueDegrees();

                Ogre::SceneNode* tempNode = static_cast<Ogre::SceneNode*>(info.mBody->getOgreNode());
                if (nullptr == tempNode)
                {
                    // No scene node (e.g. a PlanetTerraComponent LOD collision tile): the game object comes from the body user data
                    return PhysicsActiveComponent::ContactData(getGameObjectFromBodyUserData(info.mBody), height, normal, slope);
                }

                const Ogre::Any& userAny = tempNode->getUserObjectBindings().getUserAny();
                if (!userAny.isEmpty())
                {
                    try
                    {
                        // here no shared_ptr because in this scope the game object should not extend the lifecycle! Only shared where really necessary
                        gameObject = Ogre::any_cast<GameObject*>(userAny);
                    }
                    catch (Ogre::Exception&)
                    {
                        return PhysicsActiveComponent::ContactData(nullptr, height, normal, slope);
                    }
                }
            }
        }
        return std::move(PhysicsActiveComponent::ContactData(gameObject, height, normal, slope));
    }

    PhysicsActiveComponent::ContactData PhysicsActiveComponent::getContactAbove(int index, const Ogre::Vector3& offset, bool forceDrawLine, unsigned int categoryIds, bool useLocalOrientation)
    {
        if (nullptr == this->physicsBody)
        {
            return ContactData();
        }

        GameObject* gameObject = nullptr;
        Ogre::Real height = 500.0f; // Default invalid value for checking
        Ogre::Real slope = 0.0f;
        Ogre::Vector3 normal = Ogre::Vector3::ZERO;

        Ogre::Vector3 charPoint = Ogre::Vector3::ZERO;
        Ogre::Vector3 rayEndPoint = Ogre::Vector3::ZERO;
        Ogre::Vector3 targetDir = Ogre::Vector3::ZERO;

        if (false == useLocalOrientation)
        {
            targetDir = this->gravityDirection.isZeroLength() ? Ogre::Vector3::UNIT_Y : -this->gravityDirection;
            charPoint = this->physicsBody->getPosition() + (this->physicsBody->getOrientation() * offset);
            rayEndPoint = charPoint + (targetDir * 500.0f);
        }
        else
        {
            // Compute the world-space position of the offset point (where the ray starts)
            charPoint = this->physicsBody->getPosition() + (this->physicsBody->getOrientation() * offset);

            // Compute the local downward direction, transformed into world space
            targetDir = this->physicsBody->getOrientation() * Ogre::Vector3::UNIT_Y;

            // Compute the end point of the ray by extending it downward
            rayEndPoint = charPoint + (targetDir * 500.0f); // 500 units below
        }

        // Create ray along the rotated downward direction
        // OgreNewt::BasicRaycast ray(this->ogreNewt, charPoint, rayEndPoint, true);
        // The own body is excluded here. A ray that starts inside its own collision hull
        // reports that hull as the closest hit, and since OgreNewt's ray callback is a
        // CLOSEST hit callback that shrinks the clip parameter, nothing behind it is ever
        // reported - the ground was simply never found. Measured with the 2D player: his
        // capsule has radius 0.3 while the ground rays spread only 0.224 sideways once he is
        // yawed by 90 degrees, so every ray started inside the capsule and returned the
        // player himself.
        OgreNewt::BasicRaycast ray;
        ray.setIgnoreBody(this->physicsBody);
        ray.go(this->ogreNewt, charPoint, rayEndPoint, true);
        OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();

        // Debug drawing
        if (this->bShowDebugData || forceDrawLine)
        {
            Ogre::Vector3 fromPosition = charPoint;
            Ogre::Vector3 toPosition = rayEndPoint;

            Ogre::String key = std::to_string(this->gameObjectPtr->getId()) + std::to_string(index) + "getContactAbove";
            auto it = this->drawLineMap.find(key);
            if (it == this->drawLineMap.cend())
            {
                NOWA::GraphicsModule::RenderCommand debugLineCommand = [this, key, fromPosition, toPosition]()
                {
                    Ogre::SceneNode* debugLineNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();
                    debugLineNode->setName("getContactAbove");
                    Ogre::ManualObject* debugLineObject = this->gameObjectPtr->getSceneManager()->createManualObject();
                    debugLineObject->setQueryFlags(0 << 0);
                    debugLineObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                    debugLineObject->setCastShadows(false);
                    debugLineNode->attachObject(debugLineObject);
                    this->drawLineMap.emplace(key, std::make_pair(debugLineNode, debugLineObject));

                    debugLineObject->clear();
                    debugLineObject->begin("RedNoLighting", Ogre::OperationType::OT_LINE_LIST);
                    debugLineObject->position(fromPosition);
                    debugLineObject->index(0);
                    debugLineObject->position(toPosition);
                    debugLineObject->index(1);
                    debugLineObject->end();
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(debugLineCommand), "PhysicsActiveComponent::debugLine");
            }
            else
            {
                // ENQUEUE_RENDER_COMMAND_MULTI("PhysicsActiveComponent::getContactAbove::Draw", _3(it, charPoint, rayEndPoint),
                // {
                // Attention: the pointer is captured, not the iterator 'it'. The iterator dies with the next emplace (rehash) and with
                // destroyLineMap, while the closure still runs on the render thread -> ManualObject::clear on garbage.
                Ogre::ManualObject* trackedLineObject = it->second.second;
                auto closureFunction = [trackedLineObject, charPoint, rayEndPoint](Ogre::Real renderDt)
                {
                    Ogre::ManualObject* debugLineObject = trackedLineObject;
                    debugLineObject->clear();
                    debugLineObject->begin("RedNoLighting", Ogre::OperationType::OT_LINE_LIST);
                    debugLineObject->position(charPoint);
                    debugLineObject->index(0);
                    debugLineObject->position(rayEndPoint);
                    debugLineObject->index(1);
                    debugLineObject->end();
                };
                Ogre::String id = this->getLineClosureId(it->first);
                NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
                // });
            }
        }

        // OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();
        if (info.mBody)
        {
            unsigned int type = info.mBody->getType();
            unsigned int finalType = type & categoryIds;
            if (type == finalType)
            {
                height = info.mDistance * 500.0f;

                normal = info.mNormal;
                slope = Ogre::Math::ACos(-targetDir.dotProduct(normal) / (targetDir.length() * normal.length())).valueDegrees();

                Ogre::SceneNode* tempNode = static_cast<Ogre::SceneNode*>(info.mBody->getOgreNode());
                if (nullptr == tempNode)
                {
                    // No scene node (e.g. a PlanetTerraComponent LOD collision tile): the game object comes from the body user data
                    return PhysicsActiveComponent::ContactData(getGameObjectFromBodyUserData(info.mBody), height, normal, slope);
                }

                const Ogre::Any& userAny = tempNode->getUserObjectBindings().getUserAny();
                if (!userAny.isEmpty())
                {
                    try
                    {
                        gameObject = Ogre::any_cast<GameObject*>(userAny);
                    }
                    catch (Ogre::Exception&)
                    {
                        return PhysicsActiveComponent::ContactData(nullptr, height, normal, slope);
                    }
                }
            }
        }

        return PhysicsActiveComponent::ContactData(gameObject, height, normal, slope);
    }

    PhysicsActiveComponent::ContactData PhysicsActiveComponent::getContactToDirection(int index, const Ogre::Vector3& direction, const Ogre::Vector3& offset, Ogre::Real from, Ogre::Real to, bool forceDrawLine, unsigned int categoryIds)
    {
        if (nullptr == this->physicsBody)
        {
            return ContactData();
        }

        GameObject* gameObject = nullptr;
        Ogre::Real height = 500.0f;
        Ogre::Real slope = 0.0f;
        Ogre::Vector3 normal = Ogre::Vector3::UNIT_SCALE * 100.0f;

        // Get the default direction (mesh forward direction)
        Ogre::Vector3 defaultDir = this->gameObjectPtr->getDefaultDirection();

        // Create a rotation from the Z-axis to the default direction
        Ogre::Quaternion defaultRot = Ogre::Vector3::UNIT_Z.getRotationTo(defaultDir);

        // Apply both the default rotation and the body's orientation to the offset
        Ogre::Vector3 position = this->physicsBody->getPosition() + (this->physicsBody->getOrientation() * defaultRot * offset);

        // Adjust the direction based on gravity if needed
        Ogre::Vector3 adjustedDirection = direction;
        if (false == this->gravityDirection.isZeroLength())
        {
            // Project the direction onto the plane perpendicular to gravity
            Ogre::Real dot = direction.dotProduct(this->gravityDirection);
            adjustedDirection = direction - (this->gravityDirection * dot);

            // If after projection we have a zero vector, we need a fallback direction
            if (true == adjustedDirection.isZeroLength())
            {
                // Create an arbitrary perpendicular vector to gravity
                if (this->gravityDirection != Ogre::Vector3::UNIT_X)
                {
                    adjustedDirection = this->gravityDirection.crossProduct(Ogre::Vector3::UNIT_X);
                }
                else
                {
                    adjustedDirection = this->gravityDirection.crossProduct(Ogre::Vector3::UNIT_Y);
                }
            }

            // Normalize to ensure we have a unit direction
            adjustedDirection.normalise();
        }

        // Calculate the start and end positions for the ray
        Ogre::Vector3 fromPosition = position + (adjustedDirection * from);
        Ogre::Vector3 toPosition = position + (adjustedDirection * to);

        // Create ray
        // OgreNewt::BasicRaycast ray(this->ogreNewt, fromPosition, toPosition, true);
        // The own body is excluded here. A ray that starts inside its own collision hull
        // reports that hull as the closest hit, and since OgreNewt's ray callback is a
        // CLOSEST hit callback that shrinks the clip parameter, nothing behind it is ever
        // reported - the ground was simply never found. Measured with the 2D player: his
        // capsule has radius 0.3 while the ground rays spread only 0.224 sideways once he is
        // yawed by 90 degrees, so every ray started inside the capsule and returned the
        // player himself.
        // Attention: only the given categories, filtered in the ray itself (as in getContactBelow). With the plain closest hit, any other body in
        // between (e.g. the cudgel's hit box at the hand) was the hit, its category did not match, and nothing was reported - the body of the given
        // categories behind it was never found.
        CategoryRaycast ray(categoryIds);
        ray.setIgnoreBody(this->physicsBody);
        ray.go(this->ogreNewt, fromPosition, toPosition, true);
        OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();

        if (true == this->bShowDebugData || true == forceDrawLine)
        {
            // Get a key from id and user index to match a line, when line drawing is set to on
            Ogre::String key = std::to_string(this->gameObjectPtr->getId()) + std::to_string(index) + "getContactToDirection";
            auto it = this->drawLineMap.find(key);
            if (it == this->drawLineMap.cend())
            {
                NOWA::GraphicsModule::RenderCommand debugLineCommand = [this, key, fromPosition, toPosition]()
                {
                    Ogre::SceneNode* debugLineNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();
                    debugLineNode->setName("getContactToDirection");
                    Ogre::ManualObject* debugLineObject = this->gameObjectPtr->getSceneManager()->createManualObject();
                    debugLineObject->setQueryFlags(0 << 0);
                    debugLineObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_OBJECTS_ALWAYS_IN_FOREGROUND);
                    debugLineObject->setCastShadows(false);
                    debugLineNode->attachObject(debugLineObject);
                    this->drawLineMap.emplace(key, std::make_pair(debugLineNode, debugLineObject));
                    debugLineObject->clear();
                    debugLineObject->begin("RedNoLighting", Ogre::OperationType::OT_LINE_LIST);
                    debugLineObject->position(fromPosition);
                    debugLineObject->index(0);
                    debugLineObject->position(toPosition);
                    debugLineObject->index(1);
                    debugLineObject->end();
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(debugLineCommand), "PhysicsActiveComponent::debugLine");
            }
            else
            {
                // ENQUEUE_RENDER_COMMAND_MULTI("PhysicsActiveComponent::getContactToDirection::Draw", _3(it, charPoint, rayEndPoint),
                // {
                // Attention: the pointer is captured, not the iterator 'it'. The iterator dies with the next emplace (rehash) and with
                // destroyLineMap, while the closure still runs on the render thread -> ManualObject::clear on garbage.
                Ogre::ManualObject* trackedLineObject = it->second.second;
                auto closureFunction = [trackedLineObject, fromPosition, toPosition](Ogre::Real renderDt)
                {
                    Ogre::ManualObject* debugLineObject = trackedLineObject;
                    debugLineObject->clear();
                    debugLineObject->begin("RedNoLighting", Ogre::OperationType::OT_LINE_LIST);
                    debugLineObject->position(fromPosition);
                    debugLineObject->index(0);
                    debugLineObject->position(toPosition);
                    debugLineObject->index(1);
                    debugLineObject->end();
                };
                Ogre::String id = this->getLineClosureId(it->first);
                NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
                // });
            }
        }

        // get contact result
        // OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();
        if (info.mBody)
        {
            unsigned int type = info.mBody->getType();
            unsigned int finalType = type & categoryIds;
            if (type == finalType)
            {
                height = info.mDistance * 500.0f;

                Ogre::Vector3 vec = Ogre::Vector3::UNIT_Y;
                normal = info.mNormal;
                slope = Ogre::Math::ACos(vec.dotProduct(normal) / (vec.length() * normal.length())).valueDegrees();

                Ogre::SceneNode* tempNode = static_cast<Ogre::SceneNode*>(info.mBody->getOgreNode());
                if (nullptr == tempNode)
                {
                    // No scene node (e.g. a PlanetTerraComponent LOD collision tile): the game object comes from the body user data
                    return PhysicsActiveComponent::ContactData(getGameObjectFromBodyUserData(info.mBody), height, normal, slope);
                }

                const Ogre::Any& userAny = tempNode->getUserObjectBindings().getUserAny();
                if (!userAny.isEmpty())
                {
                    try
                    {
                        // here no shared_ptr because in this scope the game object should not extend the lifecycle! Only shared where really necessary
                        gameObject = Ogre::any_cast<GameObject*>(userAny);
                    }
                    catch (Ogre::Exception&)
                    {
                        return PhysicsActiveComponent::ContactData(nullptr, height, normal, slope);
                    }
                }
            }
        }
        return std::move(PhysicsActiveComponent::ContactData(gameObject, height, normal, slope));
    }

    GameObject* PhysicsActiveComponent::getContact(int index, const Ogre::Vector3& direction, const Ogre::Vector3& offset, Ogre::Real from, Ogre::Real to, bool forceDrawLine, unsigned int categoryIds)
    {
        if (nullptr == this->physicsBody)
        {
            return nullptr;
        }

        GameObject* gameObject = nullptr;
        Ogre::Real height = 500.0f;
        Ogre::Real slope = 0.0f;
        Ogre::Vector3 normal = Ogre::Vector3::UNIT_SCALE * 100.0f;

        // Get the default direction (mesh forward direction)
        Ogre::Vector3 defaultDir = this->gameObjectPtr->getDefaultDirection();

        // Create a rotation from the Z-axis to the default direction
        Ogre::Quaternion defaultRot = Ogre::Vector3::UNIT_Z.getRotationTo(defaultDir);

        // Apply both the default rotation and the body's orientation to the offset
        Ogre::Vector3 position = this->physicsBody->getPosition() + (this->physicsBody->getOrientation() * defaultRot * offset);

        // Adjust the direction based on gravity if needed
        Ogre::Vector3 adjustedDirection = direction;
        if (false == this->gravityDirection.isZeroLength())
        {
            // Project the direction onto the plane perpendicular to gravity
            Ogre::Real dot = direction.dotProduct(this->gravityDirection);
            adjustedDirection = direction - (this->gravityDirection * dot);

            // If after projection we have a zero vector, we need a fallback direction
            if (true == adjustedDirection.isZeroLength())
            {
                // Create an arbitrary perpendicular vector to gravity
                if (this->gravityDirection != Ogre::Vector3::UNIT_X)
                {
                    adjustedDirection = this->gravityDirection.crossProduct(Ogre::Vector3::UNIT_X);
                }
                else
                {
                    adjustedDirection = this->gravityDirection.crossProduct(Ogre::Vector3::UNIT_Y);
                }
            }

            // Normalize to ensure we have a unit direction
            adjustedDirection.normalise();
        }

        // Calculate the start and end positions for the ray
        Ogre::Vector3 fromPosition = position + (adjustedDirection * from);
        Ogre::Vector3 toPosition = position + (adjustedDirection * to);

        // Create ray
        // OgreNewt::BasicRaycast ray(this->ogreNewt, fromPosition, toPosition, true);
        // The own body is excluded here. A ray that starts inside its own collision hull
        // reports that hull as the closest hit, and since OgreNewt's ray callback is a
        // CLOSEST hit callback that shrinks the clip parameter, nothing behind it is ever
        // reported - the ground was simply never found. Measured with the 2D player: his
        // capsule has radius 0.3 while the ground rays spread only 0.224 sideways once he is
        // yawed by 90 degrees, so every ray started inside the capsule and returned the
        // player himself.
        OgreNewt::BasicRaycast ray;
        ray.setIgnoreBody(this->physicsBody);
        ray.go(this->ogreNewt, fromPosition, toPosition, true);
        OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();

        if (true == forceDrawLine)
        {
            // Get a key from id and user index to match a line, when line drawing is set to on
            Ogre::String key = std::to_string(this->gameObjectPtr->getId()) + std::to_string(index) + "getContact";
            auto it = this->drawLineMap.find(key);
            if (it == this->drawLineMap.cend())
            {
                // Only 'key' is captured: unlike the other three debug blocks this one just
                // creates the node and registers it, the line itself is drawn by the tracked
                // closure in the else branch below. The original macro passed _1(key) only.
                NOWA::GraphicsModule::RenderCommand debugLineCommand = [this, key]()
                {
                    Ogre::SceneNode* debugLineNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();
                    debugLineNode->setName("getContact");
                    Ogre::ManualObject* debugLineObject = this->gameObjectPtr->getSceneManager()->createManualObject();
                    debugLineObject->setQueryFlags(0 << 0);
                    debugLineObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                    debugLineObject->setCastShadows(false);
                    debugLineNode->attachObject(debugLineObject);
                    this->drawLineMap.emplace(key, std::make_pair(debugLineNode, debugLineObject));
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(debugLineCommand), "PhysicsActiveComponent::getContact");
            }
            else
            {
                // ENQUEUE_RENDER_COMMAND_MULTI("PhysicsActiveComponent::getContact::Draw", _3(it, charPoint, rayEndPoint),
                // {
                // Attention: the pointer is captured, not the iterator 'it'. The iterator dies with the next emplace (rehash) and with
                // destroyLineMap, while the closure still runs on the render thread -> ManualObject::clear on garbage.
                Ogre::ManualObject* trackedLineObject = it->second.second;
                auto closureFunction = [trackedLineObject, fromPosition, toPosition](Ogre::Real renderDt)
                {
                    Ogre::ManualObject* debugLineObject = trackedLineObject;
                    debugLineObject->clear();
                    debugLineObject->begin("RedNoLighting", Ogre::OperationType::OT_LINE_LIST);
                    debugLineObject->position(fromPosition);
                    debugLineObject->index(0);
                    debugLineObject->position(toPosition);
                    debugLineObject->index(1);
                    debugLineObject->end();
                };
                Ogre::String id = this->getLineClosureId(it->first);
                NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
                // });
            }
        }

        // get contact result
        // OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();
        if (info.mBody)
        {
            unsigned int type = info.mBody->getType();
            unsigned int finalType = type & categoryIds;
            if (type == finalType)
            {
                Ogre::SceneNode* tempNode = static_cast<Ogre::SceneNode*>(info.mBody->getOgreNode());
                if (nullptr == tempNode)
                {
                    // No scene node (e.g. a PlanetTerraComponent LOD collision tile): the game object comes from the body user data
                    return getGameObjectFromBodyUserData(info.mBody);
                }

                const Ogre::Any& userAny = tempNode->getUserObjectBindings().getUserAny();
                if (!userAny.isEmpty())
                {
                    try
                    {
                        // here no shared_ptr because in this scope the game object should not extend the lifecycle! Only shared where really necessary
                        gameObject = Ogre::any_cast<GameObject*>(userAny);
                    }
                    catch (Ogre::Exception&)
                    {
                        return gameObject;
                    }
                }
            }
        }
        return gameObject;
    }

    bool PhysicsActiveComponent::getFixedContactToDirection(int index, const Ogre::Vector3& direction, const Ogre::Vector3& offset, Ogre::Real scale, unsigned int categoryIds)
    {
        if (nullptr == this->physicsBody)
        {
            return false;
        }

        // Get the default direction (mesh forward direction)
        Ogre::Vector3 defaultDir = this->gameObjectPtr->getDefaultDirection();

        // Create a rotation from the Z-axis to the default direction
        Ogre::Quaternion defaultRot = Ogre::Vector3::UNIT_Z.getRotationTo(defaultDir);

        // Apply both the default rotation and the body's orientation to the offset
        Ogre::Vector3 position = this->physicsBody->getPosition() + (this->physicsBody->getOrientation() * defaultRot * offset);

        // Adjust the direction based on gravity if needed
        Ogre::Vector3 adjustedDirection = direction;
        if (false == this->gravityDirection.isZeroLength())
        {
            // Project the direction onto the plane perpendicular to gravity
            Ogre::Real dot = direction.dotProduct(this->gravityDirection);
            adjustedDirection = direction - (this->gravityDirection * dot);

            // If after projection we have a zero vector, we need a fallback direction
            if (true == adjustedDirection.isZeroLength())
            {
                // Create an arbitrary perpendicular vector to gravity
                if (this->gravityDirection != Ogre::Vector3::UNIT_X)
                {
                    adjustedDirection = this->gravityDirection.crossProduct(Ogre::Vector3::UNIT_X);
                }
                else
                {
                    adjustedDirection = this->gravityDirection.crossProduct(Ogre::Vector3::UNIT_Y);
                }
            }

            // Normalize to ensure we have a unit direction
            adjustedDirection.normalise();
        }

        // Calculate the start and end positions for the ray
        Ogre::Vector3 fromPosition = position + adjustedDirection;
        Ogre::Vector3 toPosition = position + (adjustedDirection * scale);

        // Create ray
        // OgreNewt::BasicRaycast ray(this->ogreNewt, fromPosition, toPosition, true);

        // get contact result
        // OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();

        // The own body is excluded here. A ray that starts inside its own collision hull
        // reports that hull as the closest hit, and since OgreNewt's ray callback is a
        // CLOSEST hit callback that shrinks the clip parameter, nothing behind it is ever
        // reported - the ground was simply never found. Measured with the 2D player: his
        // capsule has radius 0.3 while the ground rays spread only 0.224 sideways once he is
        // yawed by 90 degrees, so every ray started inside the capsule and returned the
        // player himself.
        OgreNewt::BasicRaycast ray;
        ray.setIgnoreBody(this->physicsBody);
        ray.go(this->ogreNewt, fromPosition, toPosition, true);
        OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();
        if (info.mBody)
        {
            unsigned int type = info.mBody->getType();
            unsigned int finalType = type & categoryIds;
            if (type == finalType)
            {
                try
                {
                    PhysicsActiveComponent* phsicsActiveComponent = OgreNewt::any_cast<PhysicsActiveComponent*>(info.getBody()->getUserData());

                    if (phsicsActiveComponent)
                    {
                        return true;
                    }
                    else
                    {
                        return false;
                    }
                }
                catch (...)
                {
                    // if its a game object or else, catch the throw and return from the function
                    return false;
                }
            }
        }
        return false;
    }

    Ogre::Real PhysicsActiveComponent::determineGameObjectHeight(const Ogre::Vector3& positionOffset1, const Ogre::Vector3& positionOffset2, unsigned int categoryIds)
    {
        if (nullptr == this->physicsBody)
        {
            return 0.0f;
        }

        Ogre::Real height = 500.0f;

        // Get the default direction (mesh forward direction)
        Ogre::Vector3 defaultDir = this->gameObjectPtr->getDefaultDirection();

        // Create a rotation from the Z-axis to the default direction
        Ogre::Quaternion defaultRot = Ogre::Vector3::UNIT_Z.getRotationTo(defaultDir);

        // Apply both the default rotation and the body's orientation to the positionOffset1
        Ogre::Vector3 charPoint = this->physicsBody->getPosition() + (this->physicsBody->getOrientation() * defaultRot * positionOffset1);

        // Compute the local downward direction, transformed into world space
        Ogre::Vector3 localDown = this->physicsBody->getOrientation() * Ogre::Vector3::NEGATIVE_UNIT_Y;

        // Compute the end point of the ray by extending it downward
        Ogre::Vector3 rayEndPoint = charPoint + (localDown * 500.0f); // 500 units below

        // Create ray along the rotated downward direction
        // OgreNewt::BasicRaycast ray(this->ogreNewt, charPoint, rayEndPoint, true);
        // OgreNewt::BasicRaycast::BasicRaycastInfo& info = ray.getFirstHit();
        // The own body is excluded here. A ray that starts inside its own collision hull
        // reports that hull as the closest hit, and since OgreNewt's ray callback is a
        // CLOSEST hit callback that shrinks the clip parameter, nothing behind it is ever
        // reported - the ground was simply never found. Measured with the 2D player: his
        // capsule has radius 0.3 while the ground rays spread only 0.224 sideways once he is
        // yawed by 90 degrees, so every ray started inside the capsule and returned the
        // player himself.
        OgreNewt::BasicRaycast ray;
        ray.setIgnoreBody(this->physicsBody);
        ray.go(this->ogreNewt, charPoint, rayEndPoint, true);
        OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();

        if (info.mBody)
        {
            unsigned int type = info.mBody->getType();
            unsigned int finalType = type & categoryIds;
            if (type == finalType)
            {
                height = info.mDistance * 500.0f;

                Ogre::Vector3 charPoint = this->physicsBody->getPosition() + (this->physicsBody->getOrientation() * defaultRot * positionOffset2);

                // ray = OgreNewt::BasicRaycast(this->ogreNewt, charPoint, charPoint + rayEndPoint, true);
                // Same self exclusion as for the primary ray above.
                OgreNewt::BasicRaycast ray2;
                ray2.setIgnoreBody(this->physicsBody);
                ray2.go(this->ogreNewt, charPoint, charPoint + rayEndPoint, true);
                info = ray2.getFirstHit();
                if (info.mBody)
                {
                    if (info.mDistance * 500.0f < height)
                    {
                        height = info.mDistance * 500.0f;
                    }
                }
            }
        }
        return height;
    }

    void PhysicsActiveComponent::setBounds(const Ogre::Vector3& minBounds, const Ogre::Vector3& maxBounds)
    {
        this->usesBounds = true;
        this->minBounds = minBounds;
        this->maxBounds = maxBounds;
    }

    void PhysicsActiveComponent::removeBounds(void)
    {
        this->usesBounds = false;
    }

    void PhysicsActiveComponent::attachForceObserver(IForceObserver* forceObserver)
    {
        // Take ownership immediately in a shared_ptr
        std::shared_ptr<IForceObserver> holder(forceObserver);

        std::unique_lock<std::shared_mutex> lk(this->forceObserversMutex);
        auto it = forceObservers.find(holder->getName());
        if (it == forceObservers.end())
        {
            forceObservers.emplace(holder->getName(), std::move(holder));
        }
    }

    void PhysicsActiveComponent::detachAndDestroyForceObserver(const Ogre::String& name)
    {
        std::unique_lock<std::shared_mutex> lk(this->forceObserversMutex);
        auto it = forceObservers.find(name);
        if (it != forceObservers.end())
        {
            // Make it inert for any in-flight calls
            it->second->deactivate();
            // Erase container reference. Real destruction happens after any
            // in-flight physics-thread copies (shared_ptr) go out of scope.
            forceObservers.erase(it);
        }
    }

    void PhysicsActiveComponent::reactOnContactSolving(luabind::object closureFunction)
    {
        this->contactSolvingClosureFunction = closureFunction;
    }

    void PhysicsActiveComponent::detachAndDestroyAllForceObserver(void)
    {
        std::unique_lock<std::shared_mutex> lk(forceObserversMutex);
        for (auto& kv : forceObservers)
        {
            kv.second->deactivate();
        }
        forceObservers.clear(); // shared_ptr handles lifetime
    }

    void PhysicsActiveComponent::setContactSolvingEnabled(bool enable)
    {
        if (nullptr == this->gameObjectPtr || nullptr == this->physicsBody)
        {
            return;
        }
        if (true == enable)
        {
            this->physicsBody->setContactCallback<PhysicsActiveComponent>(&PhysicsActiveComponent::contactCallback, this);
        }
        else
        {
            this->physicsBody->removeContactCallback();
        }
    }

    void PhysicsActiveComponent::addJointSpringComponent(unsigned long id)
    {
        bool alreadyFound = false;
        for (size_t i = 0; i < this->springs.size(); i++)
        {
            if (this->springs[i] == id)
            {
                alreadyFound = true;
                break;
            }
        }
        if (false == alreadyFound)
        {
            this->springs.emplace_back(id);
        }
        if (this->springs.size() > 0)
        {
            this->hasSpring = true;
        }
    }

    void PhysicsActiveComponent::removeJointSpringComponent(unsigned long id)
    {
        for (size_t i = 0; i < this->springs.size(); i++)
        {
            if (this->springs[i] == id)
            {
                this->springs.erase(this->springs.begin() + i);
                break;
            }
        }
        if (0 == this->springs.size())
        {
            this->hasSpring = false;
        }
    }

    void PhysicsActiveComponent::addJointAttractorComponent(unsigned long id)
    {
        bool alreadyFound = false;
        for (size_t i = 0; i < this->physicsAttractors.size(); i++)
        {
            if (this->physicsAttractors[i] == id)
            {
                alreadyFound = true;
                break;
            }
        }
        if (false == alreadyFound)
        {
            this->physicsAttractors.emplace_back(id);
        }
        if (this->physicsAttractors.size() > 0)
        {
            this->hasAttraction = true;
        }
    }

    void PhysicsActiveComponent::removeJointAttractorComponent(unsigned long id)
    {
        for (size_t i = 0; i < this->physicsAttractors.size(); i++)
        {
            if (this->physicsAttractors[i] == id)
            {
                this->physicsAttractors.erase(this->physicsAttractors.begin() + i);
                break;
            }
        }
        if (0 == this->physicsAttractors.size())
        {
            this->hasAttraction = false;
        }
    }

    void PhysicsActiveComponent::setCppContactCallback(std::function<void(GameObjectPtr, const OgreNewt::ContactSnapshot&)> callback)
    {
        this->cppContactCallback = std::move(callback);
        // Enable the contact callback on the body if not already active.
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setContactCallback<PhysicsActiveComponent>(&PhysicsActiveComponent::contactCallback, this);
        }
    }

    void PhysicsActiveComponent::removeCppContactCallback()
    {
        this->cppContactCallback = nullptr;
    }

    Ogre::String PhysicsActiveComponent::getLineClosureId(const Ogre::String& key) const
    {
        // One closure per line. The key contains the game object id, the user index and the kind of ray
        // (e.g. "getContactBelow"). Formerly the id was built from this->index and the node name, which is the same
        // for all rays of one kind: two getContactBelow rays with different user indices shared one closure.
        return this->gameObjectPtr->getName() + this->getClassName() + "::drawLineMap_" + key;
    }

    void PhysicsActiveComponent::destroyLineMap(void)
    {
        if (true == this->drawLineMap.empty())
        {
            return;
        }

        // Attention: the closures are removed BEFORE the lines are destroyed, and through the closure queue.
        // An update of a line closure (updateTrackedClosure in getContactBelow etc.) may still wait in that queue.
        // Removed directly on the render thread (as before), that waiting update re-registered the closure
        // afterwards, and it drew into the already destroyed ManualObject: crash in ManualObject::clear on
        // disconnect with debug data shown. The queue is processed in order, so this removal comes after it, and the render
        // thread processes the closure queue before it executes the closures of a frame: whether the destroy below runs before
        // or after that, no closure is executed with a destroyed line.
        for (auto it = this->drawLineMap.cbegin(); it != this->drawLineMap.cend(); ++it)
        {
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->getLineClosureId(it->first));
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            for (auto it = this->drawLineMap.cbegin(); it != this->drawLineMap.cend(); ++it)
            {
                Ogre::SceneNode* debugLineNode = it->second.first;
                Ogre::ManualObject* debugLineObject = it->second.second;
                debugLineObject->clear();

                debugLineNode->detachAllObjects();
                NOWA::GraphicsModule::getInstance()->removeTrackedNode(debugLineNode);
                this->gameObjectPtr->getSceneManager()->destroySceneNode(debugLineNode);
                debugLineNode = nullptr;

                gameObjectPtr->getSceneManager()->destroyMovableObject(debugLineObject);
                debugLineObject = nullptr;
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsActiveComponent::destroyLineMap");

        this->drawLineMap.clear();
    }

    void PhysicsActiveComponent::clearLatchedValues(void)
    {
        // Releases the latched steering velocity. Must be called whenever the agent shall stop being driven,
        // e.g. from resetForce() and when MovingBehavior switches to NONE / STOP.
        this->hasLatchedVelocity = false;
        this->latchedVelocity = Ogre::Vector3::ZERO;
        this->hasLatchedOmega = false;
        this->latchedOmega = Ogre::Vector3::ZERO;
        this->airCarrierVelocity = Ogre::Vector3::ZERO;
    }

    void PhysicsActiveComponent::setCarrierVelocity(const Ogre::Vector3& carrierVelocity)
    {
        this->carrierVelocity = carrierVelocity;
        // The contacts of a substep are processed after the force callbacks, so the value is used in the next substep. Two substeps of slack, then it runs out.
        this->carrierSubsteps = 8;
    }

    void PhysicsActiveComponent::setVerticalLatchFree(void)
    {
        // Like setCarrierVelocity: used in the next substep, two substeps of slack, then it runs out.
        this->freeVerticalSubsteps = 2;
    }

    bool PhysicsActiveComponent::hasActiveVelocityLatch(void) const
    {
        return this->hasLatchedVelocity;
    }

    void PhysicsActiveComponent::setDropThrough(Ogre::Real seconds, unsigned long platformId)
    {
        dropThroughPlatformId.store(platformId, std::memory_order_relaxed);
        dropThroughUntilNs.store(steadyNowNs() + static_cast<long long>(seconds * 1.0e9), std::memory_order_relaxed);
        droppingComponent.store(this, std::memory_order_release);
    }

    bool PhysicsActiveComponent::isDroppingThrough(void) const
    {
        if (droppingComponent.load(std::memory_order_relaxed) != this)
        {
            return false;
        }
        return steadyNowNs() < dropThroughUntilNs.load(std::memory_order_relaxed);
    }

    unsigned long PhysicsActiveComponent::getDropThroughPlatformId(void) const
    {
        if (droppingComponent.load(std::memory_order_relaxed) != this)
        {
            return 0;
        }
        return dropThroughPlatformId.load(std::memory_order_relaxed);
    }

    Ogre::Vector3 PhysicsActiveComponent::getUp(void) const
    {
        return this->up;
    }

    Ogre::Vector3 PhysicsActiveComponent::getRight(void) const
    {
        return this->right;
    }

    Ogre::Vector3 PhysicsActiveComponent::getForward(void) const
    {
        return this->forward;
    }

    void PhysicsActiveComponent::moveCallback(OgreNewt::Body* body, Ogre::Real timeStep, int threadIndex)
    {
        // This moveCallback is called in the physics thread!

        // Clear stale force and torque from previous substep FIRST.
        body->setForce(Ogre::Vector3::ZERO);
        body->setTorque(Ogre::Vector3::ZERO);

        Ogre::Real mass = 0.0f;
        Ogre::Vector3 inertia = Ogre::Vector3::ZERO;
        body->getMassMatrix(mass, inertia);

        // The force observers (only the pickers attach one: NOWA-Design picker with Ctrl, GameObjectPicker / PickerComponent) are copied here
        // once, at the top instead of further below (same single shared lock per substep as before), because the velocity latch below must know,
        // whether the body is held by a picker.
        std::vector<std::shared_ptr<IForceObserver>> local;
        {
            std::shared_lock<std::shared_mutex> lk(forceObserversMutex);
            local.reserve(forceObservers.size());
            for (const auto& kv : forceObservers)
            {
                local.push_back(kv.second);
            }
        }
        const bool heldByPicker = false == local.empty();

        // Attention: the gravity direction is collected in this local and written to the member only ONCE, after the gravity block. Formerly the
        // member was set to -Y here at the start of every substep and only later to the direction to the planet. The logic thread reads it at any
        // time (update() builds up/forward from it, the player controller its upDir, jump and turn axis, getGravityDirection): whenever it read
        // inside that window it got world -Y. On a planet, where the real up is far from world Y, the player was then turned and steered along a
        // wrong axis for one frame, again and again (turning away while walking, velocity pushed into the ground on a ramp).
        Ogre::Vector3 newGravityDirection = Ogre::Vector3::NEGATIVE_UNIT_Y;

        /////////////////Magnetic attraction behaviour//////////////////////////////////////
        // Attention: This must run BEFORE the gravity block. 'hasAttraction' decides whether the gravity is
        // scaled by mass, and it is written here. Evaluating gravity first used the state of the PREVIOUS
        // substep, so the gravity magnitude lagged one substep behind the attraction state.

        Ogre::Vector3 attractionForce = Ogre::Vector3::ZERO;
        bool anyAttraction = false;

        for (auto it = this->physicsAttractors.cbegin(); it != this->physicsAttractors.cend(); ++it)
        {
            boost::shared_ptr<JointAttractorComponent> jointAttractorCompPtr = boost::dynamic_pointer_cast<JointAttractorComponent>(NOWA::makeStrongPtr(AppStateManager::getSingletonPtr()->getGameObjectController()->getJointComponent(*it)));

            // Attention: The former code dereferenced this pointer unconditionally
            if (nullptr == jointAttractorCompPtr)
            {
                continue;
            }

            Ogre::Vector3 attractorDirection = body->getPosition() - jointAttractorCompPtr->getOwner()->getPosition();
            Ogre::Real squaredDistance = attractorDirection.squaredLength();

            if (squaredDistance < 0.0001f)
            {
                continue;
            }
            attractorDirection.normalise();

            if (squaredDistance <= jointAttractorCompPtr->getAttractionDistance() * jointAttractorCompPtr->getAttractionDistance())
            {
                if (squaredDistance < 5.0f * 5.0f)
                {
                    squaredDistance = 5.0f * 5.0f;
                }

                anyAttraction = true;
                Ogre::Real attractorForce = (-1.0f * jointAttractorCompPtr->getMagneticStrength()) / squaredDistance;
                attractionForce += attractorDirection * attractorForce;
            }
        }

        // Attention: 'hasAttraction' must reflect ALL attractors, not just the last one of the loop.
        // The former code overwrote it in every iteration, so only the last attractor decided.
        this->hasAttraction = anyAttraction;

        /////////////////////Standard gravity force/////////////////////////////////////

        Ogre::Vector3 wholeForce = body->getGravity();

        if (false == this->hasAttraction)
        {
            wholeForce *= mass;
        }

        if (false == this->gravitySourceGameObjects.empty())
        {
            Ogre::Real nearestPlanetDistance = std::numeric_limits<Ogre::Real>::max();
            GameObjectPtr nearestGravitySourceObject;

            for (size_t i = 0; i < this->gravitySourceGameObjects.size(); i++)
            {
                // Attention: Do not abuse 'wholeForce' as a scratch variable here. If no physics component is
                // found below, the leftover direction vector was added to the body as an actual force.
                Ogre::Vector3 toGravitySource = this->getPosition() - this->gravitySourceGameObjects[i]->getPosition();
                Ogre::Real squaredDistanceToGravitySource = toGravitySource.squaredLength();

                if (squaredDistanceToGravitySource < nearestPlanetDistance)
                {
                    nearestPlanetDistance = squaredDistanceToGravitySource;
                    nearestGravitySourceObject = this->gravitySourceGameObjects[i];
                }
            }

            bool gravitySourceApplied = false;

            if (nullptr != nearestGravitySourceObject)
            {
                auto gravitySourcePhysicsComponentPtr = NOWA::makeStrongPtr(nearestGravitySourceObject->getComponent<PhysicsComponent>());
                if (nullptr != gravitySourcePhysicsComponentPtr)
                {
                    Ogre::Vector3 directionToPlanet = this->getPosition() - gravitySourcePhysicsComponentPtr->getPosition();

                    if (directionToPlanet.squaredLength() > 0.0001f)
                    {
                        directionToPlanet.normalise();

                        Ogre::Real gravityAcceleration = -this->gravity->getVector3().length();

                        newGravityDirection = -directionToPlanet;
                        wholeForce = directionToPlanet * (mass * gravityAcceleration);

                        this->currentGravityStrength = gravityAcceleration;
                        this->gravityUpdated.test_and_set();
                        gravitySourceApplied = true;
                    }
                }
            }

            if (false == gravitySourceApplied)
            {
                newGravityDirection = Ogre::Vector3::NEGATIVE_UNIT_Y;
                this->currentGravityStrength = 0.0f;
                this->gravityUpdated.clear();
            }
        }
        else
        {
            newGravityDirection = Ogre::Vector3::NEGATIVE_UNIT_Y;
            this->currentGravityStrength = 0.0f;
            this->gravityUpdated.clear();
        }

        this->gravityDirection = newGravityDirection;

        wholeForce += attractionForce;

        // Checks if a force command is pending.
        if (this->forceCommand.pending.load())
        {
            bool expected = false;
            if (this->forceCommand.inProgress.compare_exchange_strong(expected, true))
            {
                wholeForce += this->forceCommand.vectorValue;

                this->forceCommand.pending.store(false);
                this->forceCommand.inProgress.store(false);
            }
        }

        // Checks if a required force for velocity command is pending.
        // Skip velocity override when a jump is pending -- the jump impulse must not
        // be wiped by the movement setForce call in the same substep.
        bool latchJustSet = false;
        if (this->requiredVelocityForForceCommand.pending.load() && false == this->jumpForceCommand.pending.load())
        {
            bool expected = false;
            if (this->requiredVelocityForForceCommand.inProgress.compare_exchange_strong(expected, true))
            {
                // Latches the target velocity, so that additional physics substeps between two logic frames
                // keep steering instead of coasting on damping only. This removes the micro stutter of flying
                // and walking agents when the physics runs at a higher rate than the logic loop.
                this->latchedVelocity = this->requiredVelocityForForceCommand.vectorValue;
                this->hasLatchedVelocity = true;
                latchJustSet = true;

                this->requiredVelocityForForceCommand.pending.store(false);
                this->requiredVelocityForForceCommand.inProgress.store(false);
            }
        }

        // A moving ground (conveyor belt, slider) carries the agent: its velocity is added to the latched one, see setCarrierVelocity.
        // Only while it stands on it: a jump ends the carrying at once, in the air no carrier velocity works on the body.
        Ogre::Vector3 latchTargetVelocity = this->latchedVelocity;
        // The contact with the carrier lasts a few substeps after the jump and sets the carrier velocity again: a body that moves
        // up fast (it jumped) is not carried.
        bool leavesCarrier = true == this->jumpForceCommand.pending.load();
        if (false == leavesCarrier && this->carrierSubsteps > 0)
        {
            Ogre::Vector3 upAxis = -body->getGravity();
            if (upAxis.squaredLength() > 0.0001f)
            {
                upAxis.normalise();
                leavesCarrier = body->getVelocity().dotProduct(upAxis) > 2.0f;
            }
        }
        if (true == leavesCarrier)
        {
            this->carrierSubsteps = 0;
        }

        // Attention: the carrier velocity must not be counted twice. A player whose feet are sunk slightly into a slider (jumped up through it
        // from below and landed again) is reported 'in air' by the ground rays, which start inside the platform. The walking state then latches
        // the horizontal velocity the body already has (airborne carry-over), and that velocity already contains the carrier speed. Adding the
        // carrier velocity on top every frame made it grow without limit: the player was thrown forward. So when the freshly latched velocity is
        // the body's own velocity, and the body is clearly carried already, the carrier part is taken out of the latch again.
        // Not triggered for a standing player (latch 0), a walking one (latch = walk speed, far from the body speed) and the start of a ride
        // (the body is not carried yet).
        if (true == latchJustSet && this->carrierSubsteps > 0)
        {
            const Ogre::Real carrierSpeed = this->carrierVelocity.length();
            if (carrierSpeed > 0.1f)
            {
                Ogre::Vector3 upAxis = -body->getGravity();
                if (upAxis.squaredLength() > 0.0001f)
                {
                    upAxis.normalise();
                }
                else
                {
                    upAxis = Ogre::Vector3::UNIT_Y;
                }

                const Ogre::Vector3 bodyVelocity = body->getVelocity();
                const Ogre::Vector3 bodyHorizontal = bodyVelocity - upAxis * bodyVelocity.dotProduct(upAxis);
                const Ogre::Vector3 latchHorizontal = this->latchedVelocity - upAxis * this->latchedVelocity.dotProduct(upAxis);

                const bool bodyAlreadyCarried = bodyHorizontal.dotProduct(this->carrierVelocity / carrierSpeed) > carrierSpeed * 0.5f;
                const bool latchIsBodyVelocity = (latchHorizontal - bodyHorizontal).length() < carrierSpeed * 0.4f;

                if (true == bodyAlreadyCarried && true == latchIsBodyVelocity)
                {
                    // DEBUG (remove later): must only appear on the 'sunk in' landing, never while riding normally
                    /* Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                         "[AirCarryFix] latch=" + Ogre::StringConverter::toString(this->latchedVelocity) + " body=" + Ogre::StringConverter::toString(bodyVelocity) + " carrier=" + Ogre::StringConverter::toString(this->carrierVelocity));*/

                    this->latchedVelocity -= this->carrierVelocity;
                    latchTargetVelocity = this->latchedVelocity;
                }
            }
        }

        if (this->carrierSubsteps > 0)
        {
            latchTargetVelocity += this->carrierVelocity;
            this->carrierSubsteps--;
        }

        // Standing on a ground that moves up and down (a spring): the latch steers only sideways, see setVerticalLatchFree
        const bool verticalLatchFree = this->freeVerticalSubsteps > 0;
        if (true == verticalLatchFree)
        {
            this->freeVerticalSubsteps--;
        }

        // Attention: not while a picker holds the body. The latch stays set until clearLatchedValues (the player controller, the AI and
        // applyRequiredForceForVelocity latch every frame) and drives the body back to its latched velocity with up to 300 m/s2 in every
        // substep. The spring of the picker lost against it: the player, an enemy or anything that had been moved by velocity once
        // could no longer be held with the rope and the spring. The latch itself is kept, it applies again after the release.
        if (true == this->hasLatchedVelocity && false == heldByPicker && false == this->jumpForceCommand.pending.load() && timeStep > 0.0f)
        {
            Ogre::Vector3 latchAcceleration = (latchTargetVelocity - body->getVelocity()) / timeStep;

            if (true == verticalLatchFree)
            {
                Ogre::Vector3 down = body->getGravity();
                if (down.squaredLength() > 0.0001f)
                {
                    down.normalise();
                }
                else
                {
                    down = Ogre::Vector3::NEGATIVE_UNIT_Y;
                }
                latchAcceleration -= down * latchAcceleration.dotProduct(down);
            }

            // Attention: without a limit this reaches the target velocity in ONE substep, whatever it takes.
            // A body pinned between the kinematic weapon and the ground cannot get there, so the force grew
            // every substep until the solver exploded (crash in ndBodyDynamic::IntegrateGyroSubstep).
            const Ogre::Real maximumLatchAcceleration = 300.0f;
            if (latchAcceleration.squaredLength() > maximumLatchAcceleration * maximumLatchAcceleration)
            {
                latchAcceleration = latchAcceleration.normalisedCopy() * maximumLatchAcceleration;
            }

            limitLatchIntoContacts(body, latchAcceleration);

            if (false == latchAcceleration.isNaN())
            {
                body->setForce(latchAcceleration * mass);
            }
        }

        // Checks if a jump force command is pending.
        if (this->jumpForceCommand.pending.load())
        {
            bool expected = false;
            if (this->jumpForceCommand.inProgress.compare_exchange_strong(expected, true))
            {
                // The jump velocity only, no carrier velocity: in the air nothing carries the body
                Ogre::Vector3 velocityToApply = this->jumpForceCommand.vectorValue;
                Ogre::Vector3 moveForce = (velocityToApply - body->getVelocity()) * mass / timeStep;
                body->addForce(moveForce);

                this->jumpForceCommand.pending.store(false);
                this->jumpForceCommand.inProgress.store(false);
            }
        }

        // Checks if an omega force command is pending.
        if (this->omegaForceCommand.pending.load())
        {
            bool expected = false;
            if (this->omegaForceCommand.inProgress.compare_exchange_strong(expected, true))
            {
                // Latch it, exactly like requiredVelocityForForceCommand does for the linear
                // case. The command is consumed by the first substep after a logic frame, but
                // several substeps run per frame and each of them starts with setTorque(ZERO)
                // at the top of this callback. Without a latch the body simply coasted on
                // angular damping from substep two onwards, which is why forces worked and
                // rotation did not.
                this->latchedOmega = this->omegaForceCommand.vectorValue;
                this->hasLatchedOmega = true;

                this->omegaForceCommand.pending.store(false);
                this->omegaForceCommand.inProgress.store(false);
            }
        }

        if (true == this->hasLatchedOmega)
        {
            body->setBodyAngularVelocity(this->latchedOmega, timeStep);

            // A zero omega means "stop rotating" - hold it for this frame, then release the
            // latch so ordinary physics (collisions, joints) can rotate the body again.
            if (this->latchedOmega.squaredLength() < 0.0000001f)
            {
                this->hasLatchedOmega = false;
            }
        }

        /////////////////Force observer//////////////////////////////////////////

        // 'local' was copied at the top of this callback.
        for (const auto& obs : local)
        {
            obs->onForceAdd(body, timeStep, threadIndex);
        }

        /////////////////////Spring Joint behaviour/////////////////////////////////////

        for (auto it = this->springs.cbegin(); it != this->springs.cend(); ++it)
        {
            boost::shared_ptr<JointSpringComponent> jointSpringCompPtr = boost::dynamic_pointer_cast<JointSpringComponent>(NOWA::makeStrongPtr(AppStateManager::getSingletonPtr()->getGameObjectController()->getJointComponent(*it)));

            if (nullptr == jointSpringCompPtr)
            {
                continue;
            }

            auto predecessorJointSpringCompPtr = NOWA::makeStrongPtr(AppStateManager::getSingletonPtr()->getGameObjectController()->getJointComponent(jointSpringCompPtr->getPredecessorId()));
            if (nullptr != predecessorJointSpringCompPtr)
            {
                Ogre::Vector3 anchorPosition = predecessorJointSpringCompPtr->getBody()->getPosition() + jointSpringCompPtr->getAnchorOffsetPosition();
                Ogre::Vector3 springPosition = this->getPosition() + jointSpringCompPtr->getSpringOffsetPosition();

                Ogre::Vector3 dragForce = ((anchorPosition - springPosition) * mass * jointSpringCompPtr->getSpringStrength()) - body->getVelocity();

                if (jointSpringCompPtr->getShowLine())
                {
                    jointSpringCompPtr->drawLine(anchorPosition, this->getPosition());
                }

                wholeForce += dragForce;
            }
        }

        // addForce accumulates on top of whatever setForce placed (thrust or zero).
        body->addForce(wholeForce);
    }

    void PhysicsActiveComponent::contactCallback(OgreNewt::Body* otherBody, OgreNewt::Contact* contact)
    {
        if (nullptr == otherBody || nullptr == contact)
        {
            return;
        }

        PhysicsComponent* otherPhysicsComponent = OgreNewt::any_cast<PhysicsComponent*>(otherBody->getUserData());

        // Resolved ONCE here for both paths. A body that cannot be cast to a physics component
        // has no owning game object - the normal case for e.g. ragdoll bones. The C++ path
        // below already guarded this; the lua path dereferenced the very same pointer two
        // lines further down without any check.
        GameObjectPtr otherGameObjectPtr = (nullptr != otherPhysicsComponent) ? otherPhysicsComponent->getOwner() : nullptr;

        // C++ closure path
        if (this->cppContactCallback)
        {
            OgreNewt::ContactSnapshot snapshot = contact->createSnapshot();
            auto cb = this->cppContactCallback;
            NOWA::AppStateManager::LogicCommand cmd = [cb, otherGameObjectPtr, snapshot]()
            {
                cb(otherGameObjectPtr, snapshot);
            };
            NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(cmd));
        }

        if (nullptr == otherGameObjectPtr)
        {
            return;
        }

        if (nullptr != this->gameObjectPtr->getLuaScript() && true == this->contactSolvingClosureFunction.is_valid())
        {
            // Snapshot NOW — contact ptr is dangling by logic thread execution time
            OgreNewt::ContactSnapshot contactSnapshot = contact->createSnapshot();

            // The command runs on the logic thread while this callback comes from a physics
            // worker, and the component may be gone by then - 'this' is used below to read the
            // closure.
            boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

            // Never ever give shared pointer to lua! else gameobject is destroyed much to late, causing endles hang!
            //
            // The shared pointer is captured by the COMMAND, not handed to lua - it keeps the
            // other game object alive until the call has happened, and .get() below still
            // passes a raw pointer as the policy requires. Previously getOwner() was called
            // inside the command, so the shared pointer died immediately and
            // otherPhysicsComponent itself could already be destroyed by then.
            NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, otherGameObjectPtr, contactSnapshot]()
            {
                boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
                if (nullptr == strongThis)
                {
                    return;
                }

                if (false == this->contactSolvingClosureFunction.is_valid())
                {
                    return;
                }

                luabind::call_function<void>(this->contactSolvingClosureFunction, otherGameObjectPtr.get(), contactSnapshot);
            };
            NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
        }
    }

    void PhysicsActiveComponent::updateCallback(OgreNewt::Body* body)
    {
        /*if (true == this->bConnected)
        {
            double dt = (static_cast<double>(this->timer.getMilliseconds()) * 0.001) - this->lastTime;
            this->lastTime += dt;

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "Physics dt: " + Ogre::StringConverter::toString(dt));
        }*/

        // Does not work, because its called to often, do not know, how to solve this, because OgreNewt::update is called from appstate manager in appstate in update function and called to often
        // if (nullptr != this->gameObjectPtr->getLuaScript())
        //{
        //	// call the fixed physics update
        //	this->gameObjectPtr->getLuaScript()->callTableFunction("physicsUpdate");
        //}
    }

}; // namespace end