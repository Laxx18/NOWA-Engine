#include "NOWAPrecompiled.h"
#include "GroundAlignComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "main/AppStateManager.h"
#include "modules/LuaScriptApi.h"
#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    namespace
    {
        /**
         * @brief	Runs in every substep of the force and torque callback of the body (physics thread). Sets only the angular velocity around the
         *			tilt axis, see GroundAlignComponent. It never touches the component itself, only the shared state.
         */
        class GroundAlignForceObserver : public PhysicsActiveComponent::IForceObserver
        {
        public:
            explicit GroundAlignForceObserver(std::shared_ptr<GroundAlignComponent::SharedState> state) : state(std::move(state))
            {
            }

            virtual void onForceAdd(OgreNewt::Body* body, Ogre::Real timeStep, int threadIndex) override
            {
                if (nullptr == body || nullptr == this->state || false == this->state->active.load(std::memory_order_acquire) || timeStep <= 0.0f)
                {
                    return;
                }

                ndBodyKinematic* newtonBody = body->getNewtonBody();
                if (nullptr == newtonBody)
                {
                    return;
                }

                // The matrix of this substep (Body::getOrientation is only updated after the step, for the scene node)
                const Ogre::Vector3& longLocal = this->state->longLocal;
                const ndVector longWorld = newtonBody->GetMatrix().RotateVector(ndVector(longLocal.x, longLocal.y, longLocal.z, ndFloat32(0.0f)));

                const Ogre::Vector3& axis = this->state->axis;
                Ogre::Radian angleRadian(0.0f);
                if (false == MathHelper::getInstance()->getSignedAngleAroundAxis(axis, this->state->reference, Ogre::Vector3(longWorld.m_x, longWorld.m_y, longWorld.m_z), angleRadian))
                {
                    return;
                }
                const Ogre::Real angle = angleRadian.valueRadians();
                this->state->currentAngle.store(angle, std::memory_order_relaxed);

                const Ogre::Real minAngle = this->state->minAngle.load(std::memory_order_relaxed);
                const Ogre::Real maxAngle = this->state->maxAngle.load(std::memory_order_relaxed);
                const Ogre::Real stiffness = this->state->stiffness.load(std::memory_order_relaxed);
                const Ogre::Real maxOmega = this->state->maxOmega.load(std::memory_order_relaxed);

                const Ogre::Vector3 omega = body->getOmega();
                const Ogre::Real axisOmega = omega.dotProduct(axis);
                Ogre::Real newAxisOmega = axisOmega;

                if (true == this->state->grounded.load(std::memory_order_relaxed))
                {
                    // On the ground: driven to the slope (within the limits). Pushing or jumping on one end can not turn it anymore.
                    const Ogre::Real wanted = Ogre::Math::Clamp(this->state->targetAngle.load(std::memory_order_relaxed), minAngle, maxAngle);
                    newAxisOmega = Ogre::Math::Clamp(MathHelper::getInstance()->wrapRadianAngle(wanted - angle) * stiffness, -maxOmega, maxOmega);
                }
                else if (angle > maxAngle)
                {
                    // In the air: free between the limits, beyond them back (and never further out)
                    newAxisOmega = std::min(axisOmega, std::max((maxAngle - angle) * stiffness, -maxOmega));
                }
                else if (angle < minAngle)
                {
                    newAxisOmega = std::max(axisOmega, std::min((minAngle - angle) * stiffness, maxOmega));
                }

                if (newAxisOmega == axisOmega)
                {
                    return;
                }

                // Only the part around the axis changes, the physics keeps the rest
                body->setBodyAngularVelocity(omega + axis * (newAxisOmega - axisOmega), timeStep);
            }

        private:
            std::shared_ptr<GroundAlignComponent::SharedState> state;
        };
    }

    GroundAlignComponent::GroundAlignComponent() :
        GameObjectComponent(),
        name("GroundAlignComponent"),
        activated(new Variant(GroundAlignComponent::AttrActivated(), true, this->attributes)),
        tiltAxis(new Variant(GroundAlignComponent::AttrTiltAxis(), Ogre::Vector3::UNIT_Z, this->attributes)),
        alignToGround(new Variant(GroundAlignComponent::AttrAlignToGround(), true, this->attributes)),
        minAngle(new Variant(GroundAlignComponent::AttrMinAngle(), -40.0f, this->attributes)),
        maxAngle(new Variant(GroundAlignComponent::AttrMaxAngle(), 40.0f, this->attributes)),
        rayHalfDistance(new Variant(GroundAlignComponent::AttrRayHalfDistance(), 0.6f, this->attributes)),
        rayHeight(new Variant(GroundAlignComponent::AttrRayHeight(), 0.5f, this->attributes)),
        airGap(new Variant(GroundAlignComponent::AttrAirGap(), 0.6f, this->attributes)),
        groundCategories(new Variant(GroundAlignComponent::AttrGroundCategories(), Ogre::String("All-Player-Enemy-Weapon-Item"), this->attributes)),
        stiffness(new Variant(GroundAlignComponent::AttrStiffness(), 20.0f, this->attributes)),
        maxOmega(new Variant(GroundAlignComponent::AttrMaxOmega(), 8.0f, this->attributes)),
        physicsActiveComponent(nullptr),
        groundCategoryId(0),
        restMeasured(false),
        restHeight(0.0f),
        angleOffset(0.0f),
        groundAngle(0.0f)
    {
        this->activated->setDescription("If false, the body turns freely again (only the physics).");
        this->tiltAxis->setDescription("The world axis the body turns around. 2.5D: 0 0 1 (the camera axis). Best the same as 'ConstraintDirection' of the "
                                       "physics component. Used from the next start of the simulation on.");
        this->alignToGround->setDescription("If true, on the ground the angle follows the slope under the body (two rays down, front and back). "
                                            "If false, only 'Min Angle' and 'Max Angle' work.");
        this->minAngle->setDescription("Smallest angle in degrees around the tilt axis, counted from the orientation the body was placed with.");
        this->minAngle->setConstraints(-180.0f, 180.0f);
        this->maxAngle->setDescription("Biggest angle in degrees around the tilt axis, counted from the orientation the body was placed with.");
        this->maxAngle->setConstraints(-180.0f, 180.0f);
        this->rayHalfDistance->setDescription("Metres from the middle to the front and the back ray, along the travel direction (about half the wheel base).");
        this->rayHalfDistance->setConstraints(0.05f, 20.0f);
        this->rayHeight->setDescription("Metres above the position of the body, where the rays start.");
        this->rayHeight->setConstraints(0.0f, 20.0f);
        this->airGap->setDescription("Metres the body may be higher than at rest and still counts as on the ground. Higher: it is in the air, only the limits work.");
        this->airGap->setConstraints(0.0f, 20.0f);
        this->groundCategories->setDescription("Categories the rays hit as ground, e.g. 'All-Player-Enemy-Danger'. The own body is always ignored.");
        this->stiffness->setDescription("How hard the angle is driven to its target: angular velocity = angle error * stiffness (1/s).");
        this->stiffness->setConstraints(0.0f, 200.0f);
        this->maxOmega->setDescription("Highest angular velocity in rad/s, which this component sets.");
        this->maxOmega->setConstraints(0.0f, 100.0f);
    }

    GroundAlignComponent::~GroundAlignComponent()
    {
    }

    void GroundAlignComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<GroundAlignComponent>(GroundAlignComponent::getStaticClassId(), GroundAlignComponent::getStaticClassName());
    }

    void GroundAlignComponent::initialise()
    {
    }

    void GroundAlignComponent::shutdown()
    {
    }

    void GroundAlignComponent::uninstall()
    {
    }

    void GroundAlignComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    const Ogre::String& GroundAlignComponent::getName() const
    {
        return this->name;
    }

    bool GroundAlignComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GroundAlignComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GroundAlignComponent::AttrTiltAxis())
        {
            this->tiltAxis->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3::UNIT_Z));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GroundAlignComponent::AttrAlignToGround())
        {
            this->alignToGround->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GroundAlignComponent::AttrMinAngle())
        {
            this->minAngle->setValue(XMLConverter::getAttribReal(propertyElement, "data", -40.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GroundAlignComponent::AttrMaxAngle())
        {
            this->maxAngle->setValue(XMLConverter::getAttribReal(propertyElement, "data", 40.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GroundAlignComponent::AttrRayHalfDistance())
        {
            this->rayHalfDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.6f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GroundAlignComponent::AttrRayHeight())
        {
            this->rayHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GroundAlignComponent::AttrAirGap())
        {
            this->airGap->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.6f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GroundAlignComponent::AttrGroundCategories())
        {
            this->groundCategories->setValue(XMLConverter::getAttrib(propertyElement, "data", "All-Player-Enemy-Weapon-Item"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GroundAlignComponent::AttrStiffness())
        {
            this->stiffness->setValue(XMLConverter::getAttribReal(propertyElement, "data", 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GroundAlignComponent::AttrMaxOmega())
        {
            this->maxOmega->setValue(XMLConverter::getAttribReal(propertyElement, "data", 8.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    GameObjectCompPtr GroundAlignComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        GroundAlignComponentPtr clonedCompPtr(boost::make_shared<GroundAlignComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setTiltAxis(this->tiltAxis->getVector3());
        clonedCompPtr->setAlignToGround(this->alignToGround->getBool());
        clonedCompPtr->setMinAngle(this->minAngle->getReal());
        clonedCompPtr->setMaxAngle(this->maxAngle->getReal());
        clonedCompPtr->setRayHalfDistance(this->rayHalfDistance->getReal());
        clonedCompPtr->setRayHeight(this->rayHeight->getReal());
        clonedCompPtr->setAirGap(this->airGap->getReal());
        clonedCompPtr->setGroundCategories(this->groundCategories->getString());
        clonedCompPtr->setStiffness(this->stiffness->getReal());
        clonedCompPtr->setMaxOmega(this->maxOmega->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool GroundAlignComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GroundAlignComponent] Init component for game object: " + this->gameObjectPtr->getName());
        this->observerName = this->gameObjectPtr->getName() + "_GroundAlign" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        return true;
    }

    void GroundAlignComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();
        this->detachObserver();
    }

    bool GroundAlignComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->groundCategoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->groundCategories->getString());
        this->restMeasured = false;
        this->restHeight = 0.0f;
        this->angleOffset = 0.0f;
        this->groundAngle = 0.0f;

        this->attachObserver();

        return true;
    }

    bool GroundAlignComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->detachObserver();

        return true;
    }

    void GroundAlignComponent::attachObserver(void)
    {
        this->detachObserver();

        auto physicsActiveCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsActiveComponent>());
        if (nullptr == physicsActiveCompPtr || nullptr == physicsActiveCompPtr->getBody())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GroundAlignComponent] Game object: " + this->gameObjectPtr->getName() + " has no physics active component with a body, nothing is aligned.");
            return;
        }

        // A fresh state for each run: an observer of the run before may still be referenced by a physics substep in flight
        this->sharedState = std::make_shared<SharedState>();

        Ogre::Vector3 axis = this->tiltAxis->getVector3();
        if (axis.squaredLength() < 0.000001f)
        {
            axis = Ogre::Vector3::UNIT_Z;
        }
        axis.normalise();

        // Reference direction in the plane around the axis: world x (2.5D: along the travel direction), else world y
        Ogre::Vector3 reference = Ogre::Vector3::UNIT_X - axis * axis.dotProduct(Ogre::Vector3::UNIT_X);
        if (reference.squaredLength() < 0.01f)
        {
            reference = Ogre::Vector3::UNIT_Y - axis * axis.dotProduct(Ogre::Vector3::UNIT_Y);
        }
        reference.normalise();

        this->sharedState->axis = axis;
        this->sharedState->reference = reference;
        // The long axis of the body in its own space: points along the reference as placed, so the placed orientation has the angle 0.
        // Works also for a mesh rotated by 90 degrees around y (the cart in Level23).
        this->sharedState->longLocal = physicsActiveCompPtr->getOrientation().Inverse() * reference;
        this->writeLimits();
        this->sharedState->active.store(this->activated->getBool(), std::memory_order_release);

        this->physicsActiveComponent = physicsActiveCompPtr.get();
        GroundAlignForceObserver* observer = new GroundAlignForceObserver(this->sharedState);
        observer->setName(this->observerName);
        physicsActiveCompPtr->attachForceObserver(observer);
    }

    void GroundAlignComponent::detachObserver(void)
    {
        if (nullptr != this->sharedState)
        {
            this->sharedState->active.store(false, std::memory_order_release);
        }

        // Fetched again: the physics component may be gone already (it destroys its observers itself then)
        if (nullptr != this->physicsActiveComponent && nullptr != this->gameObjectPtr)
        {
            auto physicsActiveCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsActiveComponent>());
            if (nullptr != physicsActiveCompPtr)
            {
                physicsActiveCompPtr->detachAndDestroyForceObserver(this->observerName);
            }
        }
        this->physicsActiveComponent = nullptr;
        this->sharedState.reset();
    }

    void GroundAlignComponent::writeLimits(void)
    {
        if (nullptr == this->sharedState)
        {
            return;
        }
        Ogre::Real minimum = Ogre::Degree(this->minAngle->getReal()).valueRadians();
        Ogre::Real maximum = Ogre::Degree(this->maxAngle->getReal()).valueRadians();
        if (minimum > maximum)
        {
            std::swap(minimum, maximum);
        }
        this->sharedState->minAngle.store(minimum, std::memory_order_relaxed);
        this->sharedState->maxAngle.store(maximum, std::memory_order_relaxed);
        this->sharedState->stiffness.store(this->stiffness->getReal(), std::memory_order_relaxed);
        this->sharedState->maxOmega.store(this->maxOmega->getReal(), std::memory_order_relaxed);
    }

    void GroundAlignComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || nullptr == this->sharedState)
        {
            return;
        }

        this->sharedState->active.store(this->activated->getBool(), std::memory_order_release);
        if (false == this->activated->getBool())
        {
            return;
        }

        if (true == this->alignToGround->getBool())
        {
            this->measureGround();
        }
        else
        {
            this->sharedState->grounded.store(false, std::memory_order_relaxed);
        }
    }

    void GroundAlignComponent::measureGround(void)
    {
        auto physicsActiveCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsActiveComponent>());
        if (nullptr == physicsActiveCompPtr || nullptr == physicsActiveCompPtr->getBody())
        {
            this->sharedState->grounded.store(false, std::memory_order_relaxed);
            return;
        }

        Ogre::Vector3 up = -physicsActiveCompPtr->getGravity();
        if (up.squaredLength() < 0.000001f)
        {
            up = Ogre::Vector3::UNIT_Y;
        }
        up.normalise();

        const Ogre::Vector3& axis = this->sharedState->axis;
        const Ogre::Vector3& reference = this->sharedState->reference;
        const Ogre::Real halfDistance = this->rayHalfDistance->getReal();
        const Ogre::Real rayHeight = this->rayHeight->getReal();

        // Two rays down, in front of and behind the middle along the travel direction (world offsets, the own body is ignored by the ray)
        const PhysicsActiveComponent::ContactData front = physicsActiveCompPtr->getContactBelow(0, reference * halfDistance + up * rayHeight, false, this->groundCategoryId, false);
        const PhysicsActiveComponent::ContactData back = physicsActiveCompPtr->getContactBelow(1, -reference * halfDistance + up * rayHeight, false, this->groundCategoryId, false);
        if (front.getHeight() >= 500.0f || back.getHeight() >= 500.0f)
        {
            this->sharedState->grounded.store(false, std::memory_order_relaxed);
            this->groundAngle = 0.0f;
            return;
        }

        // The ground rises towards the front, when the front ray is shorter. A positive turn around the axis lifts the front, if the axis
        // cross the reference points up (2.5D: z cross x = y), else the sign is the other way round.
        const Ogre::Real slope = Ogre::Math::ATan2(back.getHeight() - front.getHeight(), 2.0f * halfDistance).valueRadians();
        const Ogre::Real sign = axis.crossProduct(reference).dotProduct(up) >= 0.0f ? 1.0f : -1.0f;
        this->groundAngle = slope * sign;

        const Ogre::Real height = (front.getHeight() + back.getHeight()) * 0.5f;

        Ogre::Radian bodyAngleRadian(0.0f);
        MathHelper::getInstance()->getSignedAngleAroundAxis(axis, reference, physicsActiveCompPtr->getOrientation() * this->sharedState->longLocal, bodyAngleRadian);
        const Ogre::Real bodyAngle = bodyAngleRadian.valueRadians();

        if (false == this->restMeasured)
        {
            // At the start it stands as placed: that is "on the ground", and its angle to the ground (the mesh may be a bit tilted)
            this->restMeasured = true;
            this->restHeight = height;
            this->angleOffset = MathHelper::getInstance()->wrapRadianAngle(bodyAngle - this->groundAngle);
            if (Ogre::Math::Abs(this->angleOffset) > 0.2f)
            {
                this->angleOffset = 0.0f;
            }
        }

        const bool grounded = height <= this->restHeight + this->airGap->getReal();
        this->sharedState->targetAngle.store(this->groundAngle + this->angleOffset, std::memory_order_relaxed);
        this->sharedState->grounded.store(grounded, std::memory_order_relaxed);
        if (false == grounded)
        {
            this->groundAngle = 0.0f;
        }
    }

    void GroundAlignComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (GroundAlignComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (GroundAlignComponent::AttrTiltAxis() == attribute->getName())
        {
            this->setTiltAxis(attribute->getVector3());
        }
        else if (GroundAlignComponent::AttrAlignToGround() == attribute->getName())
        {
            this->setAlignToGround(attribute->getBool());
        }
        else if (GroundAlignComponent::AttrMinAngle() == attribute->getName())
        {
            this->setMinAngle(attribute->getReal());
        }
        else if (GroundAlignComponent::AttrMaxAngle() == attribute->getName())
        {
            this->setMaxAngle(attribute->getReal());
        }
        else if (GroundAlignComponent::AttrRayHalfDistance() == attribute->getName())
        {
            this->setRayHalfDistance(attribute->getReal());
        }
        else if (GroundAlignComponent::AttrRayHeight() == attribute->getName())
        {
            this->setRayHeight(attribute->getReal());
        }
        else if (GroundAlignComponent::AttrAirGap() == attribute->getName())
        {
            this->setAirGap(attribute->getReal());
        }
        else if (GroundAlignComponent::AttrGroundCategories() == attribute->getName())
        {
            this->setGroundCategories(attribute->getString());
        }
        else if (GroundAlignComponent::AttrStiffness() == attribute->getName())
        {
            this->setStiffness(attribute->getReal());
        }
        else if (GroundAlignComponent::AttrMaxOmega() == attribute->getName())
        {
            this->setMaxOmega(attribute->getReal());
        }
    }

    void GroundAlignComponent::writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        auto addProperty = [&](const char* type, const Ogre::String& attributeName, char* data)
        {
            xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", type));
            propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(attributeName.c_str())));
            propertyXML->append_attribute(doc.allocate_attribute("data", data));
            propertiesXML->append_node(propertyXML);
        };

        addProperty("12", GroundAlignComponent::AttrActivated(), XMLConverter::ConvertString(doc, this->activated->getBool()));
        addProperty("9", GroundAlignComponent::AttrTiltAxis(), XMLConverter::ConvertString(doc, this->tiltAxis->getVector3()));
        addProperty("12", GroundAlignComponent::AttrAlignToGround(), XMLConverter::ConvertString(doc, this->alignToGround->getBool()));
        addProperty("6", GroundAlignComponent::AttrMinAngle(), XMLConverter::ConvertString(doc, this->minAngle->getReal()));
        addProperty("6", GroundAlignComponent::AttrMaxAngle(), XMLConverter::ConvertString(doc, this->maxAngle->getReal()));
        addProperty("6", GroundAlignComponent::AttrRayHalfDistance(), XMLConverter::ConvertString(doc, this->rayHalfDistance->getReal()));
        addProperty("6", GroundAlignComponent::AttrRayHeight(), XMLConverter::ConvertString(doc, this->rayHeight->getReal()));
        addProperty("6", GroundAlignComponent::AttrAirGap(), XMLConverter::ConvertString(doc, this->airGap->getReal()));
        addProperty("7", GroundAlignComponent::AttrGroundCategories(), XMLConverter::ConvertString(doc, this->groundCategories->getString()));
        addProperty("6", GroundAlignComponent::AttrStiffness(), XMLConverter::ConvertString(doc, this->stiffness->getReal()));
        addProperty("6", GroundAlignComponent::AttrMaxOmega(), XMLConverter::ConvertString(doc, this->maxOmega->getReal()));
    }

    void GroundAlignComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        if (nullptr != this->sharedState)
        {
            this->sharedState->active.store(activated, std::memory_order_release);
        }
    }

    bool GroundAlignComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void GroundAlignComponent::setTiltAxis(const Ogre::Vector3& tiltAxis)
    {
        this->tiltAxis->setValue(tiltAxis);
    }

    Ogre::Vector3 GroundAlignComponent::getTiltAxis(void) const
    {
        return this->tiltAxis->getVector3();
    }

    void GroundAlignComponent::setAlignToGround(bool alignToGround)
    {
        this->alignToGround->setValue(alignToGround);
    }

    bool GroundAlignComponent::getAlignToGround(void) const
    {
        return this->alignToGround->getBool();
    }

    void GroundAlignComponent::setMinAngle(Ogre::Real minAngle)
    {
        this->minAngle->setValue(Ogre::Math::Clamp(minAngle, -180.0f, 180.0f));
        this->writeLimits();
    }

    Ogre::Real GroundAlignComponent::getMinAngle(void) const
    {
        return this->minAngle->getReal();
    }

    void GroundAlignComponent::setMaxAngle(Ogre::Real maxAngle)
    {
        this->maxAngle->setValue(Ogre::Math::Clamp(maxAngle, -180.0f, 180.0f));
        this->writeLimits();
    }

    Ogre::Real GroundAlignComponent::getMaxAngle(void) const
    {
        return this->maxAngle->getReal();
    }

    void GroundAlignComponent::setRayHalfDistance(Ogre::Real rayHalfDistance)
    {
        this->rayHalfDistance->setValue(Ogre::Math::Clamp(rayHalfDistance, 0.05f, 20.0f));
    }

    Ogre::Real GroundAlignComponent::getRayHalfDistance(void) const
    {
        return this->rayHalfDistance->getReal();
    }

    void GroundAlignComponent::setRayHeight(Ogre::Real rayHeight)
    {
        this->rayHeight->setValue(Ogre::Math::Clamp(rayHeight, 0.0f, 20.0f));
    }

    Ogre::Real GroundAlignComponent::getRayHeight(void) const
    {
        return this->rayHeight->getReal();
    }

    void GroundAlignComponent::setAirGap(Ogre::Real airGap)
    {
        this->airGap->setValue(Ogre::Math::Clamp(airGap, 0.0f, 20.0f));
    }

    Ogre::Real GroundAlignComponent::getAirGap(void) const
    {
        return this->airGap->getReal();
    }

    void GroundAlignComponent::setGroundCategories(const Ogre::String& groundCategories)
    {
        this->groundCategories->setValue(groundCategories);
        if (nullptr != this->sharedState)
        {
            this->groundCategoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(groundCategories);
        }
    }

    Ogre::String GroundAlignComponent::getGroundCategories(void) const
    {
        return this->groundCategories->getString();
    }

    void GroundAlignComponent::setStiffness(Ogre::Real stiffness)
    {
        this->stiffness->setValue(Ogre::Math::Clamp(stiffness, 0.0f, 200.0f));
        this->writeLimits();
    }

    Ogre::Real GroundAlignComponent::getStiffness(void) const
    {
        return this->stiffness->getReal();
    }

    void GroundAlignComponent::setMaxOmega(Ogre::Real maxOmega)
    {
        this->maxOmega->setValue(Ogre::Math::Clamp(maxOmega, 0.0f, 100.0f));
        this->writeLimits();
    }

    Ogre::Real GroundAlignComponent::getMaxOmega(void) const
    {
        return this->maxOmega->getReal();
    }

    bool GroundAlignComponent::isOnGround(void) const
    {
        return nullptr != this->sharedState && true == this->sharedState->grounded.load(std::memory_order_relaxed);
    }

    Ogre::Real GroundAlignComponent::getGroundAngle(void) const
    {
        return Ogre::Radian(this->groundAngle).valueDegrees();
    }

    Ogre::Real GroundAlignComponent::getTiltAngle(void) const
    {
        if (nullptr == this->sharedState)
        {
            return 0.0f;
        }
        return Ogre::Radian(this->sharedState->currentAngle.load(std::memory_order_relaxed)).valueDegrees();
    }

    // Lua registration part

    GroundAlignComponent* getGroundAlignComponent(GameObject* gameObject)
    {
        return makeStrongPtr<GroundAlignComponent>(gameObject->getComponent<GroundAlignComponent>()).get();
    }

    GroundAlignComponent* getGroundAlignComponentFromIndex(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<GroundAlignComponent>(gameObject->getComponentWithOccurrence<GroundAlignComponent>(occurrenceIndex)).get();
    }

    GroundAlignComponent* getGroundAlignComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<GroundAlignComponent>(gameObject->getComponentFromName<GroundAlignComponent>(name)).get();
    }

    void GroundAlignComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<GroundAlignComponent, GameObjectComponent>("GroundAlignComponent")
                .def("setActivated", &GroundAlignComponent::setActivated)
                .def("isActivated", &GroundAlignComponent::isActivated)
                .def("setAlignToGround", &GroundAlignComponent::setAlignToGround)
                .def("getAlignToGround", &GroundAlignComponent::getAlignToGround)
                .def("setMinAngle", &GroundAlignComponent::setMinAngle)
                .def("getMinAngle", &GroundAlignComponent::getMinAngle)
                .def("setMaxAngle", &GroundAlignComponent::setMaxAngle)
                .def("getMaxAngle", &GroundAlignComponent::getMaxAngle)
                .def("setStiffness", &GroundAlignComponent::setStiffness)
                .def("getStiffness", &GroundAlignComponent::getStiffness)
                .def("isOnGround", &GroundAlignComponent::isOnGround)
                .def("getGroundAngle", &GroundAlignComponent::getGroundAngle)
                .def("getTiltAngle", &GroundAlignComponent::getTiltAngle)];

        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "class inherits GameObjectComponent", GroundAlignComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "void setActivated(bool activated)", "If false, the body turns freely again (only the physics).");
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "bool isActivated()", "Gets whether the component is activated.");
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "void setAlignToGround(bool alignToGround)", "If true, on the ground the angle follows the slope under the body. If false, only the limits work.");
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "bool getAlignToGround()", "Gets whether the angle follows the ground.");
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "void setMinAngle(float degrees)", "Smallest angle in degrees around the tilt axis, counted from the placed orientation.");
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "float getMinAngle()", "Gets the smallest angle in degrees.");
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "void setMaxAngle(float degrees)", "Biggest angle in degrees around the tilt axis, counted from the placed orientation.");
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "float getMaxAngle()", "Gets the biggest angle in degrees.");
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "void setStiffness(float stiffness)", "How hard the angle is driven to its target (angular velocity = angle error * stiffness).");
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "float getStiffness()", "Gets the stiffness.");
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "bool isOnGround()", "Gets whether the body is on the ground right now.");
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "float getGroundAngle()", "Gets the slope under the body in degrees around the tilt axis, 0 in the air.");
        LuaScriptApi::getInstance()->addClassToCollection("GroundAlignComponent", "float getTiltAngle()", "Gets the current angle of the body in degrees around the tilt axis, counted from the placed orientation.");

        gameObjectClass.def("getGroundAlignComponent", (GroundAlignComponent * (*)(GameObject*)) & getGroundAlignComponent);
        gameObjectClass.def("getGroundAlignComponentFromIndex", (GroundAlignComponent * (*)(GameObject*, unsigned int)) & getGroundAlignComponentFromIndex);
        gameObjectClass.def("getGroundAlignComponentFromName", &getGroundAlignComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "GroundAlignComponent getGroundAlignComponent()", "Gets the component. This can be used if the game object has this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "GroundAlignComponent getGroundAlignComponentFromIndex(unsigned int occurrenceIndex)",
            "Gets the component by the given occurence index, since a game object may this component maybe several times.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "GroundAlignComponent getGroundAlignComponentFromName(string name)", "Gets the component from name.");

        gameObjectControllerClass.def("castGroundAlignComponent", &GameObjectController::cast<GroundAlignComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "GroundAlignComponent castGroundAlignComponent(GroundAlignComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool GroundAlignComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Needs a physics active component (or a derived one), once per game object
        auto physicsActiveCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PhysicsActiveComponent>());
        auto existingCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<GroundAlignComponent>());
        return nullptr != physicsActiveCompPtr && nullptr == existingCompPtr;
    }

} // namespace NOWA
