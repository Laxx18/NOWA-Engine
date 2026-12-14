#include "NOWAPrecompiled.h"
#include "PhysicsBuoyancyComponent.h"
#include "Math/Simple/OgreAabb.h"
#include "PhysicsActiveComponent.h"
#include "RenderQueueEnums.h"
#include "main/AppStateManager.h"
#include "utilities/XMLConverter.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    // ============================================================
    // PhysicsBuoyancyTriggerCallback (Lua/event layer)
    // ============================================================
    PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback::PhysicsBuoyancyTriggerCallback(GameObject* owner, Ogre::Real waterToSolidVolumeRatio, Ogre::Real viscosity, LuaScript* luaScript, luabind::object& enterClosureFunction,
        luabind::object& insideClosureFunction, luabind::object& leaveClosureFunction) :
        OgreNewt::BuoyancyForceTriggerCallback(waterToSolidVolumeRatio, viscosity),
        owner(owner),
        luaScript(luaScript),
        onInsideFunctionAvailable(true),
        categoryId(0),
        enterClosureFunction(boost::make_shared<luabind::object>(enterClosureFunction)),
        insideClosureFunction(boost::make_shared<luabind::object>(insideClosureFunction)),
        leaveClosureFunction(boost::make_shared<luabind::object>(leaveClosureFunction))
    {
        // Created on the logic thread, see the comment of the closure members in the header
        if (false == insideClosureFunction.is_valid())
        {
            this->onInsideFunctionAvailable = false;
        }
    }

    PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback::~PhysicsBuoyancyTriggerCallback()
    {
    }

    void PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback::OnEnter(const OgreNewt::Body* visitor)
    {
        // Base: set per-body density in ND4 material
        OgreNewt::BuoyancyForceTriggerCallback::OnEnter(visitor);

        // Note: visitor is the body ENTERING the volume (not the body that owns this trigger).
        PhysicsComponent* visitorPhysicsComponent = OgreNewt::any_cast<PhysicsComponent*>(visitor->getUserData());
        if (nullptr == visitorPhysicsComponent)
        {
            return;
        }

        GameObjectPtr visitorGameObjectPtr = visitorPhysicsComponent->getOwner();
        if (nullptr == visitorGameObjectPtr)
        {
            // The physics component was null checked but its owner was not - a component
            // being torn down right now has none.
            return;
        }

        // Only allow for physics active components
        auto physicsActiveComponent = NOWA::makeStrongPtr(visitorGameObjectPtr->getComponent<PhysicsActiveComponent>());
        if (nullptr == physicsActiveComponent)
        {
            return;
        }

        // Check for correct category
        unsigned int type = visitorGameObjectPtr->getCategoryId();
        unsigned int finalType = type & this->categoryId;
        if (type != finalType)
        {
            return;
        }

        if (nullptr == luaScript)
        {
            return;
        }

        // The closure is taken into the command instead of being read from 'this' at
        // execution time. This callback is owned by the component and destroyed with it, and
        // the command runs one or more frames later - reading this->enterClosureFunction then
        // would touch freed memory. Unlike the GUI components there is no shared_from_this()
        // here to weak-reference, so freezing the closure is the available protection.
        // Attention: this runs on a Newton worker thread. Only the shared pointer is copied, never the luabind::object, see the header.
        boost::shared_ptr<luabind::object> callback = this->getClosure(this->enterClosureFunction);
        if (nullptr == callback || false == callback->is_valid())
        {
            return;
        }

        NOWA::AppStateManager::LogicCommand logicCommand = [callback = std::move(callback), visitorGameObjectPtr]()
        {
            try
            {
                luabind::call_function<void>(*callback, visitorGameObjectPtr.get());
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;

                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback] "
                                                                                "Caught error in 'reactOnEnter' Error: " +
                                                                                    Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    void PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback::OnInside(const OgreNewt::Body* visitor)
    {
        // Base does nothing (no physics) - we only use this for Lua callbacks.
        OgreNewt::BuoyancyForceTriggerCallback::OnInside(visitor);

        if (false == this->onInsideFunctionAvailable)
        {
            return;
        }

        PhysicsComponent* visitorPhysicsComponent = OgreNewt::any_cast<PhysicsComponent*>(visitor->getUserData());
        if (nullptr == visitorPhysicsComponent)
        {
            return;
        }

        GameObjectPtr visitorGameObjectPtr = visitorPhysicsComponent->getOwner();
        if (nullptr == visitorGameObjectPtr)
        {
            return;
        }

        auto physicsActiveComponent = NOWA::makeStrongPtr(visitorGameObjectPtr->getComponent<PhysicsActiveComponent>());
        if (nullptr == physicsActiveComponent)
        {
            return;
        }

        unsigned int type = visitorGameObjectPtr->getCategoryId();
        unsigned int finalType = type & this->categoryId;
        if (type != finalType)
        {
            return;
        }

        if (nullptr == luaScript)
        {
            return;
        }

        // See OnEnter() for why the closure is taken rather than read through 'this', and why only the shared pointer is copied.
        boost::shared_ptr<luabind::object> callback = this->getClosure(this->insideClosureFunction);
        if (nullptr == callback || false == callback->is_valid())
        {
            return;
        }

        NOWA::AppStateManager::LogicCommand logicCommand = [callback = std::move(callback), visitorGameObjectPtr]()
        {
            try
            {
                luabind::call_function<void>(*callback, visitorGameObjectPtr.get());
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;

                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback] "
                                                                                "Caught error in 'reactOnInside' Error: " +
                                                                                    Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    void PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback::OnExit(const OgreNewt::Body* visitor)
    {
        // Base does nothing (no physics).
        OgreNewt::BuoyancyForceTriggerCallback::OnExit(visitor);

        PhysicsComponent* visitorPhysicsComponent = OgreNewt::any_cast<PhysicsComponent*>(visitor->getUserData());
        if (nullptr == visitorPhysicsComponent)
        {
            return;
        }

        GameObjectPtr visitorGameObjectPtr = visitorPhysicsComponent->getOwner();
        if (nullptr == visitorGameObjectPtr)
        {
            return;
        }

        auto physicsActiveComponent = NOWA::makeStrongPtr(visitorGameObjectPtr->getComponent<PhysicsActiveComponent>());
        if (nullptr == physicsActiveComponent)
        {
            return;
        }

        unsigned int type = visitorGameObjectPtr->getCategoryId();
        unsigned int finalType = type & this->categoryId;
        if (type != finalType)
        {
            return;
        }

        if (nullptr == luaScript)
        {
            return;
        }

        // See OnEnter() for why the closure is taken rather than read through 'this', and why only the shared pointer is copied.
        boost::shared_ptr<luabind::object> callback = this->getClosure(this->leaveClosureFunction);
        if (nullptr == callback || false == callback->is_valid())
        {
            return;
        }

        NOWA::AppStateManager::LogicCommand logicCommand = [callback = std::move(callback), visitorGameObjectPtr]()
        {
            try
            {
                luabind::call_function<void>(*callback, visitorGameObjectPtr.get());
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;

                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback] "
                                                                                "Caught error in 'reactOnLeave' Error: " +
                                                                                    Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    bool PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback::getDensityOverride(const OgreNewt::Body* visitor, Ogre::Real& outDensity) const
    {
        if (nullptr == visitor)
        {
            return false;
        }

        PhysicsComponent* visitorPhysicsComponent = OgreNewt::any_cast<PhysicsComponent*>(visitor->getUserData());
        if (nullptr == visitorPhysicsComponent)
        {
            return false;
        }

        GameObjectPtr visitorGameObjectPtr = visitorPhysicsComponent->getOwner();
        if (nullptr == visitorGameObjectPtr)
        {
            return false;
        }

        // Categories: until now they only filtered the Lua callbacks (OnEnter/OnInside/OnExit), the buoyancy force and the
        // water drag hit EVERY body in the volume. So the Brachiosaurus (Enemy) floated in Level30's Pool_0 (Categories Player).
        // A negative density tells OgreNewt's applyBuoyancy to leave this body alone completely (no lift, no drag, no waves).
        // categoryId 0 = connect has not run yet, everything floats as before.
        if (0 != this->categoryId)
        {
            const unsigned int type = visitorGameObjectPtr->getCategoryId();
            if (type != (type & this->categoryId))
            {
                outDensity = -1.0f;
                return true;
            }
        }

        // Only bodies with a PhysicsActiveComponent carry a per-object Density - anything
        // else (e.g. static geometry that somehow ended up inside the water volume) has no
        // override, so the trigger volume's own WaterToSolidVolumeRatio is used instead.
        auto physicsActiveComponent = NOWA::makeStrongPtr(visitorGameObjectPtr->getComponent<PhysicsActiveComponent>());
        if (nullptr == physicsActiveComponent)
        {
            return false;
        }

        outDensity = physicsActiveComponent->getDensity();
        return true;
    }

    void PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback::setLuaScript(LuaScript* luaScript)
    {
        this->luaScript = luaScript;
        // Attention: must also become true again. It was only ever set to false, and since the callback is created in postInit (before the
        // Lua script called reactOnInside), the inside closure was never called.
        boost::shared_ptr<luabind::object> insideClosure = this->getClosure(this->insideClosureFunction);
        this->onInsideFunctionAvailable = nullptr != insideClosure && true == insideClosure->is_valid();
    }

    void PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback::setCategoryId(unsigned int categoryId)
    {
        this->categoryId = categoryId;
    }

    void PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback::setTriggerFunctions(luabind::object& enterClosureFunction, luabind::object& insideClosureFunction, luabind::object& leaveClosureFunction)
    {
        // Called on the logic thread: the new luabind::objects are created here. A Newton thread may still hold the old shared pointer,
        // it is moved into its command and released on the logic thread too.
        boost::shared_ptr<luabind::object> newEnterClosureFunction = boost::make_shared<luabind::object>(enterClosureFunction);
        boost::shared_ptr<luabind::object> newInsideClosureFunction = boost::make_shared<luabind::object>(insideClosureFunction);
        boost::shared_ptr<luabind::object> newLeaveClosureFunction = boost::make_shared<luabind::object>(leaveClosureFunction);
        {
            std::lock_guard<std::mutex> lock(this->closureMutex);
            this->enterClosureFunction.swap(newEnterClosureFunction);
            this->insideClosureFunction.swap(newInsideClosureFunction);
            this->leaveClosureFunction.swap(newLeaveClosureFunction);
        }

        // See setLuaScript(): true again, as soon as Lua set an inside closure
        this->onInsideFunctionAvailable = insideClosureFunction.is_valid();
    }

    boost::shared_ptr<luabind::object> PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback::getClosure(const boost::shared_ptr<luabind::object>& closure) const
    {
        std::lock_guard<std::mutex> lock(this->closureMutex);
        return closure;
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    PhysicsBuoyancyComponent::PhysicsBuoyancyComponent() :
        PhysicsComponent(),
        waterToSolidVolumeRatio(new Variant(PhysicsBuoyancyComponent::AttrWaterToSolidVolumeRatio(), 0.9f, this->attributes)),
        viscosity(new Variant(PhysicsBuoyancyComponent::AttrViscosity(), 0.995f, this->attributes)),
        // FIX: was -19.8 - exactly double real gravity (-9.81), and double
        // OgreNewtBuoyancyTriggerVolume's own internal default. Since buoyant force is
        // computed directly from this value (force = gravity * -displacedMass) while the
        // body's actual fall is governed by the real physics world gravity, a doubled
        // value here meant the buoyant force was calculated roughly twice as strong
        // relative to gravity as it should be - floating objects would shoot out of the
        // water / bob far too violently / sit far too high. Almost certainly a 9.8 -> 19.8
        // typo.
        buoyancyGravity(new Variant(PhysicsBuoyancyComponent::AttrBuoyancyGravity(), Ogre::Vector3(0.0f, -9.81f, 0.0f), this->attributes)),
        offsetHeight(new Variant(PhysicsBuoyancyComponent::AttrOffsetHeight(), 6, this->attributes)),
        categories(new Variant(PhysicsBuoyancyComponent::AttrCategories(), Ogre::String("All"), this->attributes)),
        waveAmplitude(new Variant(PhysicsBuoyancyComponent::AttrWaveAmplitude(), 0.0f, this->attributes)),
        waveFrequency(new Variant(PhysicsBuoyancyComponent::AttrWaveFrequency(), 0.3f, this->attributes)),

        physicsBuoyancyTriggerCallback(nullptr),
        newleyCreated(true),
        categoriesId(GameObjectController::ALL_CATEGORIES_ID),
        debugWaterPlaneNode(nullptr),
        debugWaterPlaneObject(nullptr)
    {
        std::vector<Ogre::String> modes({"Surface", "Submerged"});
        buoyancyMode = new Variant(PhysicsBuoyancyComponent::AttrBuoyancyMode(), modes, this->attributes);
        std::vector<Ogre::String> collisionTypes(1);
        collisionTypes[0] = "ConvexHull";
        this->collisionType->setValue(collisionTypes);
        this->collisionType->setVisible(false);
        this->mass->setVisible(false);

        this->waterToSolidVolumeRatio->setDescription("Relative density (water = 1) for bodies without a PhysicsActiveComponent. < 1 floats, 1 hovers, > 1 sinks. "
                                                      "Attention: Bodies with a PhysicsActiveComponent use their own 'Density' attribute instead.");
        this->viscosity->setDescription("Damping factor per physics step, range [0, 1]. 1 = no damping. Surface mode damps the vertical velocity, Submerged mode all axes. Rotation is always damped.");
        this->buoyancyGravity->setDescription("Gravity, against which the buoyancy force acts. Should match the gravity of the bodies, else they will not hover with density 1.");
        this->offsetHeight->setDescription("Only for Buoyancy Mode 'Surface': ABSOLUTE world Y height of the water surface (not relative to this game object). "
                                           "Everything below is water. 0 = detect the surface via raycast. Enable 'Show Debug Data' to see the surface as a grid.");
        this->waveAmplitude->setDescription("Acceleration of the wave force in m/s^2. 0 = no waves. Surface: vertical bobbing, Submerged: gentle 3D drift. Each body has its own phase.");
        this->waveFrequency->setDescription("Wave frequency in Hz, e.g. 0.3 - 0.5 for gentle movement.");
        this->buoyancyMode->setDescription("Surface: Archimedes buoyancy below the water surface (OffsetHeight). Submerged: The whole volume is water, bodies hover (density 1) and drift gently with the waves.");
        this->buoyancyMode->addUserData(GameObject::AttrActionNeedRefresh());
    }

    PhysicsBuoyancyComponent::~PhysicsBuoyancyComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsBuoyancyComponent] Destructor physics buoyancy component for game object: " + this->gameObjectPtr->getName());

        this->physicsBuoyancyTriggerCallback = nullptr;
    }

    bool PhysicsBuoyancyComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CollisionType")
        {
            this->collisionType->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", ""));
            // For artifact component only tree collision hull is possible
            // this->collisionType->setReadOnly(true);
            // Do not double the propagation, in gameobjectfactory there is also a propagation
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WaterToSolidVolumeRatio")
        {
            this->waterToSolidVolumeRatio->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Viscosity")
        {
            this->viscosity->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BuoyancyGravity")
        {
            this->buoyancyGravity->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OffsetHeight")
        {
            this->offsetHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Categories")
        {
            this->categories->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WaveAmplitude")
        {
            this->waveAmplitude->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WaveFrequency")
        {
            this->waveFrequency->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BuoyancyMode")
        {
            this->buoyancyMode->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "Surface"));
            this->offsetHeight->setVisible("Surface" == this->buoyancyMode->getListSelectedValue());
            propertyElement = propertyElement->next_sibling("property");
        }

        this->newleyCreated = false;
        return true;
    }

    GameObjectCompPtr PhysicsBuoyancyComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PhysicsBuoyancyCompPtr clonedCompPtr(boost::make_shared<PhysicsBuoyancyComponent>());

        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCollisionType(this->collisionType->getListSelectedValue());

        clonedCompPtr->setWaterToSolidVolumeRatio(this->waterToSolidVolumeRatio->getReal());
        clonedCompPtr->setViscosity(this->viscosity->getReal());
        clonedCompPtr->setBuoyancyGravity(this->buoyancyGravity->getVector3());
        clonedCompPtr->setOffsetHeight(this->offsetHeight->getReal());
        clonedCompPtr->setCategories(this->categories->getString());
        clonedCompPtr->setWaveAmplitude(this->waveAmplitude->getReal());
        clonedCompPtr->setWaveFrequency(this->waveFrequency->getReal());
        clonedCompPtr->setBuoyancyMode(this->buoyancyMode->getListSelectedValue());
        // Bug in newton, setting afterwards collidable to true, will not work, hence do not clone this property
        // clonedCompPtr->setCollidable(this->collidable->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool PhysicsBuoyancyComponent::postInit(void)
    {
        bool success = PhysicsComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsBuoyancyComponent] Init physics buoyancy component for game object: " + this->gameObjectPtr->getName());

        if (!this->createStaticBody())
        {
            return false;
        }

        this->physicsBody->setType(gameObjectPtr->getCategoryId());

        const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), this->ogreNewt);
        this->physicsBody->setMaterialGroupID(materialId);

        if (true == this->newleyCreated)
        {
            this->offsetHeight->setValue(this->gameObjectPtr->getPosition().y + this->gameObjectPtr->getSize().y);
            this->newleyCreated = false;
        }

        return success;
    }

    bool PhysicsBuoyancyComponent::connect(void)
    {
        // Depending on order, in postInit maybe there is no valid lua script yet, so set it here again
        if (nullptr != this->physicsBody)
        {
            auto triggerCallback = static_cast<OgreNewt::BuoyancyBody*>(this->physicsBody)->getTriggerCallback();
            auto* cb = static_cast<PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback*>(triggerCallback);

            cb->setTriggerFunctions(this->enterClosureFunction, this->insideClosureFunction, this->leaveClosureFunction);
            cb->setLuaScript(this->gameObjectPtr->getLuaScript());
            // Attention: init only set the string of 'Categories' (categories->setValue), categoriesId stayed ALL_CATEGORIES_ID. Only a change in
            // the editor went through setCategories. So after loading a scene every body got the buoyancy, whatever 'Categories' said: the
            // Brachiosaurus (Enemy) floated up in Level30's Pool_0 (Categories Player). Now built from the string here.
            this->categoriesId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->categories->getString());
            cb->setCategoryId(this->categoriesId);
        }

        return true;
    }

    Ogre::String PhysicsBuoyancyComponent::getClassName(void) const
    {
        return "PhysicsBuoyancyComponent";
    }

    Ogre::String PhysicsBuoyancyComponent::getParentClassName(void) const
    {
        return "PhysicsComponent";
    }

    void PhysicsBuoyancyComponent::showDebugData(void)
    {
        GameObjectComponent::showDebugData();
        if (nullptr != this->physicsBody)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->physicsBody->showDebugCollision(false, this->bShowDebugData);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsBuoyancyComponent::showDebugData");
        }

        if (true == this->bShowDebugData)
        {
            this->createDebugWaterPlane();
        }
        else
        {
            this->destroyDebugWaterPlane();
        }
    }

    void PhysicsBuoyancyComponent::onRemoveComponent(void)
    {
        this->destroyDebugWaterPlane();

        PhysicsComponent::onRemoveComponent();
    }

    void PhysicsBuoyancyComponent::createDebugWaterPlane(void)
    {
        this->destroyDebugWaterPlane();

        // Nothing to draw: In submerged mode the whole volume is water (the debug collision shows it), and with OffsetHeight 0 the surface is detected via raycast at runtime
        if ("Submerged" == this->buoyancyMode->getListSelectedValue())
        {
            return;
        }

        if (0.0f == this->offsetHeight->getReal())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsBuoyancyComponent] Water surface for game object: " + this->gameObjectPtr->getName() +
                                                                                    " is detected via raycast (OffsetHeight = 0), so it cannot be drawn. Set OffsetHeight to the absolute world height of the water surface.");
            return;
        }

        const Ogre::Real waterHeight = this->offsetHeight->getReal();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, waterHeight]()
        {
            Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
            if (nullptr == item)
            {
                return;
            }

            const Ogre::Aabb worldAabb = item->getWorldAabbUpdated();
            const Ogre::Vector3 minimum = worldAabb.getMinimum();
            const Ogre::Vector3 maximum = worldAabb.getMaximum();

            this->debugWaterPlaneNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();
            this->debugWaterPlaneObject = this->gameObjectPtr->getSceneManager()->createManualObject();
            this->debugWaterPlaneObject->setQueryFlags(0 << 0);
            this->debugWaterPlaneObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
            this->debugWaterPlaneObject->setCastShadows(false);
            this->debugWaterPlaneNode->attachObject(this->debugWaterPlaneObject);

            // Grid over the extent of the water volume at the height of the water surface. If the grid is outside the mesh, the OffsetHeight is wrong.
            const unsigned int gridLines = 10;
            unsigned int index = 0;

            this->debugWaterPlaneObject->begin("BlueNoLighting", Ogre::OperationType::OT_LINE_LIST);
            for (unsigned int i = 0; i <= gridLines; i++)
            {
                const Ogre::Real t = static_cast<Ogre::Real>(i) / static_cast<Ogre::Real>(gridLines);
                const Ogre::Real x = minimum.x + (maximum.x - minimum.x) * t;
                const Ogre::Real z = minimum.z + (maximum.z - minimum.z) * t;

                this->debugWaterPlaneObject->position(x, waterHeight, minimum.z);
                this->debugWaterPlaneObject->index(index++);
                this->debugWaterPlaneObject->position(x, waterHeight, maximum.z);
                this->debugWaterPlaneObject->index(index++);

                this->debugWaterPlaneObject->position(minimum.x, waterHeight, z);
                this->debugWaterPlaneObject->index(index++);
                this->debugWaterPlaneObject->position(maximum.x, waterHeight, z);
                this->debugWaterPlaneObject->index(index++);
            }
            this->debugWaterPlaneObject->end();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsBuoyancyComponent::createDebugWaterPlane");
    }

    void PhysicsBuoyancyComponent::destroyDebugWaterPlane(void)
    {
        if (nullptr == this->debugWaterPlaneNode)
        {
            return;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (nullptr != this->debugWaterPlaneObject)
            {
                this->debugWaterPlaneNode->detachAllObjects();
                this->gameObjectPtr->getSceneManager()->destroyManualObject(this->debugWaterPlaneObject);
                this->debugWaterPlaneObject = nullptr;
            }
            this->gameObjectPtr->getSceneManager()->destroySceneNode(this->debugWaterPlaneNode);
            this->debugWaterPlaneNode = nullptr;
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsBuoyancyComponent::destroyDebugWaterPlane");
    }

    bool PhysicsBuoyancyComponent::createStaticBody(void)
    {
        this->initialPosition = this->gameObjectPtr->getSceneNode()->getPosition();
        this->initialScale = this->gameObjectPtr->getSceneNode()->getScale();
        this->initialOrientation = this->gameObjectPtr->getSceneNode()->getOrientation();

        Ogre::String meshName;
        OgreNewt::CollisionPtr collision;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, &meshName, &collision]()
        {
            Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
            if (nullptr != item)
            {
                meshName = item->getMesh()->getName();
                if (Ogre::StringUtil::match(meshName, "Plane*", true))
                {
                    Ogre::Vector3 size = item->getMesh()->getAabb().getSize() * this->initialScale;
                    size.y = 0.001f;
                    collision = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::Box(this->ogreNewt, size, this->gameObjectPtr->getCategoryId(), Ogre::Quaternion::IDENTITY, Ogre::Vector3::ZERO));
                }
                else
                {
                    // Attention: the scale of the game object must be passed. Without it the hull was built from the unscaled mesh, so e.g. a Case3 box
                    // with scale 40 3 40 became a 1 x 1 x 1 m trigger and bodies above it never got buoyancy (PhysicsComponent passes the scale too).
                    collision = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::ConvexHull(this->ogreNewt, item, this->gameObjectPtr->getCategoryId(), Ogre::Quaternion::IDENTITY, Ogre::Vector3::ZERO, 0.001f, this->initialScale));
                }
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsTriggerComponent] Error cannot create static body, because the "
                                                                                    "game object has no entity/item with mesh for game object: " +
                                                                                        this->gameObjectPtr->getName());
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsBuoyancyComponent::createStaticBody");

        if (nullptr == collision)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[PhysicsTriggerComponent] Could not create collision file for game object: " + this->gameObjectPtr->getName() + " and mesh: " + meshName + ". Maybe the mesh is corrupt.");
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[PhysicsTriggerComponent] Could not create collision file for game object: " + this->gameObjectPtr->getName() + " and mesh: " + meshName + ". Maybe the mesh is corrupt.\n",
                "NOWA");
        }

        if (nullptr == this->physicsBuoyancyTriggerCallback)
        {
            this->physicsBuoyancyTriggerCallback = new PhysicsBuoyancyComponent::PhysicsBuoyancyTriggerCallback(this->gameObjectPtr.get(), this->waterToSolidVolumeRatio->getReal(), this->viscosity->getReal(), this->gameObjectPtr->getLuaScript(),
                this->enterClosureFunction, this->insideClosureFunction, this->leaveClosureFunction);
        }

        if (nullptr == this->physicsBody)
        {
            this->physicsBody = new OgreNewt::BuoyancyBody(this->ogreNewt, this->gameObjectPtr->getSceneManager(), collision, this->physicsBuoyancyTriggerCallback);
        }

        auto* body = static_cast<OgreNewt::BuoyancyBody*>(this->physicsBody);

        if (this->offsetHeight->getReal() == 0.0f)
        {
            // Use automatic plane detection via raycast
            body->setUseRaycastPlane(true);
        }
        else
        {
            body->setUseRaycastPlane(false);
            body->setFluidPlane(Ogre::Plane(Ogre::Vector3(0.0f, 1.0f, 0.0f), this->offsetHeight->getReal()));
        }

        body->setGravity(this->buoyancyGravity->getVector3());
        body->setWaterToSolidVolumeRatio(this->waterToSolidVolumeRatio->getReal());
        body->setViscosity(this->viscosity->getReal());
        body->setWaveAmplitude(this->waveAmplitude->getReal());
        body->setWaveFrequency(this->waveFrequency->getReal());
        body->setSubmerged("Submerged" == this->buoyancyMode->getListSelectedValue());

        // Set mass to 0 = infinity = static
        this->physicsBody->setMassMatrix(0.0f, Ogre::Vector3::ZERO);
        this->physicsBody->setUserData(OgreNewt::Any(dynamic_cast<PhysicsComponent*>(this)));
        this->physicsBody->attachNode(this->gameObjectPtr->getSceneNode());

        this->setPosition(this->initialPosition);
        this->setOrientation(this->initialOrientation);

        return true;
    }

    void PhysicsBuoyancyComponent::reCreateCollision(bool overwrite)
    {
        // During clone the setters (collision type) run before postInit, so there is no world and no body yet.
        // The body is created in postInit with the already set values
        if (nullptr == this->physicsBody || nullptr == this->ogreNewt)
        {
            return;
        }
        this->destroyCollision();
        this->createStaticBody();
    }

    void PhysicsBuoyancyComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (false == notSimulating)
        {
            // If needed in future: static_cast<OgreNewt::BuoyancyBody*>(this->physicsBody)->update(dt);
        }
    }

    void PhysicsBuoyancyComponent::actualizeValue(Variant* attribute)
    {
        PhysicsComponent::actualizeValue(attribute);

        if (PhysicsBuoyancyComponent::AttrWaterToSolidVolumeRatio() == attribute->getName())
        {
            this->setWaterToSolidVolumeRatio(attribute->getReal());
        }
        else if (PhysicsBuoyancyComponent::AttrViscosity() == attribute->getName())
        {
            this->setViscosity(attribute->getReal());
        }
        else if (PhysicsBuoyancyComponent::AttrBuoyancyGravity() == attribute->getName())
        {
            this->setBuoyancyGravity(attribute->getVector3());
        }
        else if (PhysicsBuoyancyComponent::AttrOffsetHeight() == attribute->getName())
        {
            this->setOffsetHeight(attribute->getReal());
        }
        else if (PhysicsBuoyancyComponent::AttrCategories() == attribute->getName())
        {
            this->setCategories(attribute->getString());
        }
        else if (PhysicsBuoyancyComponent::AttrWaveAmplitude() == attribute->getName())
        {
            this->setWaveAmplitude(attribute->getReal());
        }
        else if (PhysicsBuoyancyComponent::AttrWaveFrequency() == attribute->getName())
        {
            this->setWaveFrequency(attribute->getReal());
        }
        else if (PhysicsBuoyancyComponent::AttrBuoyancyMode() == attribute->getName())
        {
            this->setBuoyancyMode(attribute->getListSelectedValue());
        }
    }

    void PhysicsBuoyancyComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CollisionType"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->collisionType->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WaterToSolidVolumeRatio"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waterToSolidVolumeRatio->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Viscosity"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->viscosity->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BuoyancyGravity"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->buoyancyGravity->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OffsetHeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->offsetHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Categories"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->categories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WaveAmplitude"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waveAmplitude->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WaveFrequency"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waveFrequency->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BuoyancyMode"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->buoyancyMode->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);
    }

    void PhysicsBuoyancyComponent::setWaterToSolidVolumeRatio(Ogre::Real waterToSolidVolumeRatio)
    {
        this->waterToSolidVolumeRatio->setValue(waterToSolidVolumeRatio);

        if (nullptr != this->physicsBuoyancyTriggerCallback)
        {
            this->physicsBuoyancyTriggerCallback->setWaterToSolidVolumeRatio(waterToSolidVolumeRatio);
        }

        if (this->physicsBody)
        {
            if (auto* body = dynamic_cast<OgreNewt::BuoyancyBody*>(this->physicsBody))
            {
                body->setWaterToSolidVolumeRatio(waterToSolidVolumeRatio);
            }
        }
    }

    Ogre::Real PhysicsBuoyancyComponent::getWaterToSolidVolumeRatio(void) const
    {
        return this->waterToSolidVolumeRatio->getReal();
    }

    void PhysicsBuoyancyComponent::setViscosity(Ogre::Real viscosity)
    {
        this->viscosity->setValue(viscosity);

        if (nullptr != this->physicsBuoyancyTriggerCallback)
        {
            this->physicsBuoyancyTriggerCallback->setViscosity(viscosity);
        }

        if (this->physicsBody)
        {
            if (auto* body = dynamic_cast<OgreNewt::BuoyancyBody*>(this->physicsBody))
            {
                body->setViscosity(viscosity);
            }
        }
    }

    Ogre::Real PhysicsBuoyancyComponent::getViscosity(void) const
    {
        return this->viscosity->getReal();
    }

    void PhysicsBuoyancyComponent::setBuoyancyGravity(const Ogre::Vector3& buoyancyGravity)
    {
        this->buoyancyGravity->setValue(buoyancyGravity);

        if (this->physicsBody)
        {
            if (auto* body = dynamic_cast<OgreNewt::BuoyancyBody*>(this->physicsBody))
            {
                body->setGravity(buoyancyGravity);
            }
        }
    }

    const Ogre::Vector3 PhysicsBuoyancyComponent::getBuoyancyGravity(void) const
    {
        return this->buoyancyGravity->getVector3();
    }

    void PhysicsBuoyancyComponent::setOffsetHeight(Ogre::Real offsetHeight)
    {
        this->offsetHeight->setValue(offsetHeight);

        if (this->physicsBody)
        {
            if (auto* body = dynamic_cast<OgreNewt::BuoyancyBody*>(this->physicsBody))
            {
                if (offsetHeight == 0.0f)
                {
                    // Switch to auto-plane (raycast) mode
                    body->setUseRaycastPlane(true);
                }
                else
                {
                    body->setUseRaycastPlane(false);
                    body->setFluidPlane(Ogre::Plane(Ogre::Vector3(0.0f, 1.0f, 0.0f), offsetHeight));
                }
            }

            // Moves the debug grid to the new water height
            if (true == this->bShowDebugData)
            {
                this->createDebugWaterPlane();
            }
        }
    }

    Ogre::Real PhysicsBuoyancyComponent::getOffsetHeight(void) const
    {
        return this->offsetHeight->getReal();
    }

    void PhysicsBuoyancyComponent::setCategories(const Ogre::String& categories)
    {
        this->categories->setValue(categories);
        this->categoriesId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(categories);
    }

    Ogre::String PhysicsBuoyancyComponent::getCategories(void) const
    {
        return this->categories->getString();
    }

    void PhysicsBuoyancyComponent::setWaveAmplitude(Ogre::Real waveAmplitude)
    {
        this->waveAmplitude->setValue(waveAmplitude);

        if (this->physicsBody)
        {
            if (auto* body = dynamic_cast<OgreNewt::BuoyancyBody*>(this->physicsBody))
            {
                body->setWaveAmplitude(waveAmplitude);
            }
        }
    }

    Ogre::Real PhysicsBuoyancyComponent::getWaveAmplitude(void) const
    {
        return this->waveAmplitude->getReal();
    }

    void PhysicsBuoyancyComponent::setWaveFrequency(Ogre::Real waveFrequency)
    {
        this->waveFrequency->setValue(waveFrequency);

        if (this->physicsBody)
        {
            if (auto* body = dynamic_cast<OgreNewt::BuoyancyBody*>(this->physicsBody))
            {
                body->setWaveFrequency(waveFrequency);
            }
        }
    }

    Ogre::Real PhysicsBuoyancyComponent::getWaveFrequency(void) const
    {
        return this->waveFrequency->getReal();
    }

    void PhysicsBuoyancyComponent::setBuoyancyMode(const Ogre::String& buoyancyMode)
    {
        this->buoyancyMode->setListSelectedValue(buoyancyMode);

        // The OffsetHeight (water surface) is only used in surface mode
        this->offsetHeight->setVisible("Surface" == this->buoyancyMode->getListSelectedValue());

        if (this->physicsBody)
        {
            if (auto* body = dynamic_cast<OgreNewt::BuoyancyBody*>(this->physicsBody))
            {
                body->setSubmerged("Submerged" == this->buoyancyMode->getListSelectedValue());
            }

            if (true == this->bShowDebugData)
            {
                this->createDebugWaterPlane();
            }
        }
    }

    Ogre::String PhysicsBuoyancyComponent::getBuoyancyMode(void) const
    {
        return this->buoyancyMode->getListSelectedValue();
    }

    void PhysicsBuoyancyComponent::reactOnEnter(luabind::object closureFunction)
    {
        this->enterClosureFunction = closureFunction;

        if (nullptr != this->physicsBody)
        {
            if (nullptr != this->physicsBuoyancyTriggerCallback)
            {
                this->physicsBuoyancyTriggerCallback->setTriggerFunctions(this->enterClosureFunction, this->insideClosureFunction, this->leaveClosureFunction);
            }
        }
    }

    void PhysicsBuoyancyComponent::reactOnInside(luabind::object closureFunction)
    {
        this->insideClosureFunction = closureFunction;

        if (nullptr != this->physicsBody)
        {
            if (nullptr != this->physicsBuoyancyTriggerCallback)
            {
                this->physicsBuoyancyTriggerCallback->setTriggerFunctions(this->enterClosureFunction, this->insideClosureFunction, this->leaveClosureFunction);
            }
        }
    }

    void PhysicsBuoyancyComponent::reactOnLeave(luabind::object closureFunction)
    {
        this->leaveClosureFunction = closureFunction;

        if (nullptr != this->physicsBody)
        {
            if (nullptr != this->physicsBuoyancyTriggerCallback)
            {
                this->physicsBuoyancyTriggerCallback->setTriggerFunctions(this->enterClosureFunction, this->insideClosureFunction, this->leaveClosureFunction);
            }
        }
    }

}; // namespace end
