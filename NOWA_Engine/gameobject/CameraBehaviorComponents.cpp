#include "NOWAPrecompiled.h"
#include "CameraBehaviorComponents.h"
#include "PhysicsActiveComponent.h"
#include "WorkspaceComponents.h"

#include <set>

#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

#include "camera/BasePhysicsCamera.h"
#include "camera/FirstPersonCamera.h"
#include "camera/FollowCamera2D.h"
#include "camera/ThirdPersonCamera.h"
#include "camera/ThirdPersonOcclusionCamera.h"
#include "camera/ZoomCamera.h"
#include "gameobject/CameraComponent.h"
#include "main/AppStateManager.h"
#include "modules/LuaScriptApi.h"

#include "main/Core.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    CameraBehaviorComponent::CameraBehaviorComponent() :
        GameObjectComponent(),
        baseCamera(nullptr),
        activeCamera(nullptr),
        oldPosition(Ogre::Vector3::ZERO),
        oldOrientation(Ogre::Quaternion::IDENTITY),
        physicsActiveComponent(nullptr),
        activated(new Variant(CameraBehaviorComponent::AttrActivated(), false, this->attributes)),
        cameraGameObjectId(new Variant(CameraBehaviorComponent::AttrCameraGameObjectId(), static_cast<unsigned long>(0), this->attributes, true))
    {
        this->activated->setVisible(false);

        this->cameraGameObjectId->setDescription("Sets the camera game object id in order if this camera behavior shall be used for an other camera, e.g. Splitscreen. "
                                                 " If 0 (not set), the currently active camera is used. Which, depending e.g. on lua script execution order may be the wrong camera. So its better to have the camera id set.");
    }

    CameraBehaviorComponent::~CameraBehaviorComponent()
    {
        if (nullptr != this->baseCamera)
        {
            // baseCamera ist nur ein Beobachter-Pointer, Owner ist CameraManager (cameraDataMap).
            // Nie direkt "delete" - sonst bleibt in CameraManager ein dangling Eintrag zurueck,
            // der bei einem spaeteren removeCameraBehavior()-Aufruf zu einem Double Free fuehrt.
            AppStateManager::getSingletonPtr()->getCameraManager()->removeCameraBehavior(this->activeCamera, this->baseCamera->getBehaviorType());
            this->baseCamera = nullptr;
            this->activeCamera = nullptr;
        }
    }

    bool CameraBehaviorComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &CameraBehaviorComponent::handleRemoveCameraBehavior), EventDataRemoveCameraBehavior::getStaticEventType());

        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CameraGameObjectId")
        {
            this->cameraGameObjectId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    bool CameraBehaviorComponent::postInit(void)
    {
        // Component must be dynamic, because it will be moved
        this->gameObjectPtr->setDynamic(true);
        this->gameObjectPtr->getAttribute(GameObject::AttrDynamic())->setVisible(false);

        const auto cameraCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponent<CameraComponent>());
        if (nullptr != cameraCompPtr)
        {
            this->cameraGameObjectId->setValue(this->gameObjectPtr->getId());
        }

        return true;
    }

    bool CameraBehaviorComponent::connect(void)
    {
        GameObjectComponent::connect();

        auto physicsActiveCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsActiveComponent>());
        if (nullptr != physicsActiveCompPtr)
        {
            this->physicsActiveComponent = physicsActiveCompPtr.get();
        }

        return true;
    }

    bool CameraBehaviorComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->physicsActiveComponent = nullptr;

        if (nullptr != this->baseCamera)
        {
            this->baseCamera->setPhysicsBody(nullptr);
            AppStateManager::getSingletonPtr()->getCameraManager()->removeCameraBehavior(this->baseCamera->getCamera(), this->baseCamera->getBehaviorType());
            this->baseCamera = nullptr;
            this->activeCamera = nullptr;
        }
        return true;
    }

    void CameraBehaviorComponent::onRemoveComponent(void)
    {
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &CameraBehaviorComponent::handleRemoveCameraBehavior), EventDataRemoveCameraBehavior::getStaticEventType());
    }

    void CameraBehaviorComponent::handleRemoveCameraBehavior(EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataRemoveCameraBehavior> castEventData = boost::static_pointer_cast<EventDataRemoveCameraBehavior>(eventData);

        // If camera has been removed by the CameraManager, then its behavior is also have been deleted, so reset the pointer
        if (nullptr != this->baseCamera && this->baseCamera->getCamera() == castEventData->getCamera())
        {
            this->baseCamera = nullptr;
        }
    }

    bool CameraBehaviorComponent::onCloned(void)
    {
        // Search for the prior id of the cloned game object and set the new id and set the new id, if not found set better 0, else the game objects may be corrupt!
        GameObjectPtr sourceGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getClonedGameObjectFromPriorId(this->cameraGameObjectId->getULong());
        if (nullptr != sourceGameObjectPtr)
        {
            this->setCameraGameObjectId(sourceGameObjectPtr->getId());
        }
        else
        {
            this->setCameraGameObjectId(0);
        }
        return true;
    }

    void CameraBehaviorComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (nullptr != this->physicsActiveComponent && false == notSimulating && nullptr != this->baseCamera)
        {
            this->baseCamera->setGravityDirection(this->physicsActiveComponent->getGravityDirection());
        }
    }

    void CameraBehaviorComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (CameraBehaviorComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (CameraBehaviorComponent::AttrCameraGameObjectId() == attribute->getName())
        {
            this->setCameraGameObjectId(attribute->getULong());
        }
    }

    void CameraBehaviorComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CameraGameObjectId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->cameraGameObjectId->getULong())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CameraBehaviorComponent::getClassName(void) const
    {
        return "CameraBehaviorComponent";
    }

    Ogre::String CameraBehaviorComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void CameraBehaviorComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        if (nullptr != this->baseCamera)
        {
            NOWA::GraphicsModule::getInstance()->removeTrackedCamera(this->baseCamera->getCamera());

            if (true == activated)
            {
                AppStateManager::getSingletonPtr()->getCameraManager()->addCameraBehavior(this->activeCamera, this->baseCamera);

                this->oldPosition = this->baseCamera->getCamera()->getParentSceneNode()->convertLocalToWorldPosition(this->baseCamera->getCamera()->getPosition());
                this->oldOrientation = this->baseCamera->getCamera()->getParentSceneNode()->convertLocalToWorldOrientation(this->baseCamera->getCamera()->getOrientation());

                AppStateManager::getSingletonPtr()->getCameraManager()->setActiveCameraBehavior(this->activeCamera, this->baseCamera->getBehaviorType());
            }
            else
            {
                if (nullptr != this->baseCamera)
                {
                    this->baseCamera->setPhysicsBody(nullptr);

                    NOWA::GraphicsModule::RenderCommand command = [this]
                    {
                        this->baseCamera->getCamera()->setPosition(this->baseCamera->getCamera()->getParentSceneNode()->convertWorldToLocalPositionUpdated(this->oldPosition));
                        this->baseCamera->getCamera()->setOrientation(this->baseCamera->getCamera()->getParentSceneNode()->convertWorldToLocalOrientationUpdated(this->oldOrientation));
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(command), "CameraBehaviorComponent::setActivated");

                    AppStateManager::getSingletonPtr()->getCameraManager()->removeCameraBehavior(this->baseCamera->getCamera(), this->baseCamera->getBehaviorType());
                    this->baseCamera = nullptr;
                }
            }
        }
    }

    void CameraBehaviorComponent::snapToTarget(void) const
    {
    }

    bool CameraBehaviorComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    BaseCamera* CameraBehaviorComponent::getBaseCamera(void) const
    {
        return this->baseCamera;
    }

    Ogre::Camera* CameraBehaviorComponent::getCamera(void) const
    {
        return this->baseCamera->getCamera();
    }

    void CameraBehaviorComponent::setCameraControlLocked(bool cameraControlLocked)
    {
        this->baseCamera->setCameraControlLocked(cameraControlLocked);
    }

    bool CameraBehaviorComponent::getCameraControlLocked(void) const
    {
        return this->baseCamera->getCameraControlLocked();
    }

    void CameraBehaviorComponent::setCameraGameObjectId(const unsigned long cameraGameObjectId)
    {
        this->cameraGameObjectId->setValue(cameraGameObjectId);
    }

    unsigned long CameraBehaviorComponent::getCameraGameObjectId(void) const
    {
        return this->cameraGameObjectId->getULong();
    }

    // Attention: internal linkage. This is now the ONLY place CameraBehaviorComponent is
    // registered with luabind at all - see createStaticApiForLua() below - so there is no
    // longer any other translation unit that could define the same symbol and collide with
    // this one at link time.
    namespace
    {
        void setCameraGameObjectIdForLua(CameraBehaviorComponent* instance, const Ogre::String& cameraId)
        {
            instance->setCameraGameObjectId(Ogre::StringConverter::parseUnsignedLong(cameraId));
        }

        Ogre::String getCameraGameObjectIdForLua(CameraBehaviorComponent* instance)
        {
            return Ogre::StringConverter::toString(instance->getCameraGameObjectId());
        }
    }

    CameraBehaviorComponent* getCameraBehaviorComponent(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<CameraBehaviorComponent>(gameObject->getComponentWithOccurrence<CameraBehaviorComponent>(occurrenceIndex)).get();
    }

    CameraBehaviorComponent* getCameraBehaviorComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CameraBehaviorComponent>(gameObject->getComponent<CameraBehaviorComponent>()).get();
    }

    CameraBehaviorComponent* getCameraBehaviorComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CameraBehaviorComponent>(gameObject->getComponentFromName<CameraBehaviorComponent>(name)).get();
    }

    namespace
    {
        // Attention: guards CameraBehaviorComponent::createStaticApiForLua() against being run
        // twice against the SAME lua_State - see the long comment inside that function for why
        // a plain process-lifetime "static bool" is wrong here (it survives a simulation
        // stop/start, which rebuilds the lua_State, and would then wrongly skip registering
        // against the new one). Keyed by the lua_State pointer instead, so a fresh state always
        // gets registered, and repeated calls against the SAME state are safely ignored.
        //
        // A plain std::set is enough here: Lua API (re-)registration only ever happens on the
        // logic/main thread during startup or a simulation stop/start, never concurrently.
        // Attention: two guards, because two classes in this hierarchy are each reached from
        // multiple independent call sites within the same lua_State - see each guard's own
        // comment below for exactly which call sites. Both are keyed by lua_State pointer, NOT
        // by a plain process-lifetime static bool, because a simulation stop/start rebuilds the
        // lua_State: a process-lifetime flag would then wrongly skip registering against the new
        // state, leaving anything deriving from it without a registered base.
        bool wasCameraBehaviorComponentRegistered(lua_State* lua)
        {
            static std::set<lua_State*> registeredStates;
            if (registeredStates.count(lua) > 0)
            {
                return true;
            }
            registeredStates.insert(lua);
            return false;
        }

        // Attention: CameraBehaviorBaseComponent, all FIVE concrete camera behavior subclasses
        // (CameraBehaviorFirstPersonComponent, CameraBehaviorThirdPersonComponent,
        // CameraBehaviorThirdPersonOcclusionComponent, CameraBehaviorFollow2DComponent,
        // CameraBehaviorZoomComponent) all inherit from CameraBehaviorComponent DIRECTLY in C++
        // (see CameraBehaviorComponents.h) - CameraBehaviorBaseComponent is their SIBLING, not
        // their shared ancestor, despite what it might look like from the "Base" name. Each of
        // those six classes' createStaticApiForLua() therefore calls
        // CameraBehaviorComponent::createStaticApiForLua() explicitly first, all against the same
        // lua_State, and this guard keeps that safe to do six times over.
        bool wasCameraBehaviorBaseComponentRegistered(lua_State* lua)
        {
            static std::set<lua_State*> registeredStates;
            if (registeredStates.count(lua) > 0)
            {
                return true;
            }
            registeredStates.insert(lua);
            return false;
        }
    }

    void CameraBehaviorComponent::createStaticApiForLua(lua_State* lua, class_<GameObject>& gameObjectClass, class_<GameObjectController>& gameObjectControllerClass)
    {
        // Attention: CameraBehaviorComponent is abstract (no canStaticAddComponent), so the
        // component registry never calls this function on its own - it only calls
        // createStaticApiForLua() on concrete, addable components. But EVERY concrete camera
        // behavior class (CameraBehaviorBaseComponent and all five siblings under it) inherits
        // from CameraBehaviorComponent DIRECTLY in C++, and each of them explicitly calls this
        // function first, guarded by wasCameraBehaviorComponentRegistered() so six call sites
        // against the same lua_State cannot double-register the class.
        if (true == wasCameraBehaviorComponentRegistered(lua))
        {
            return;
        }

        module(lua)[class_<CameraBehaviorComponent, GameObjectComponent>("CameraBehaviorComponent")
                // .def("getClassName", &CameraBehaviorComponent::getClassName)
                .def("getParentClassName", &CameraBehaviorComponent::getParentClassName)
                .def("setActivated", &CameraBehaviorComponent::setActivated)
                .def("isActivated", &CameraBehaviorComponent::isActivated)
                .def("getCamera", &CameraBehaviorComponent::getCamera)
                .def("setCameraControlLocked", &CameraBehaviorComponent::setCameraControlLocked)
                .def("getCameraControlLocked", &CameraBehaviorComponent::getCameraControlLocked)
                .def("setCameraGameObjectId", &setCameraGameObjectIdForLua)
                .def("getCameraGameObjectId", &getCameraGameObjectIdForLua)];

        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorComponent", "class inherits GameObjectComponent", CameraBehaviorComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorComponent", "void setActivated(bool activated)", "Sets the camera behavior component is activated. If true, the camera will do its work according the used behavior.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorComponent", "bool isActivated()", "Gets whether camera behavior component is activated. If true, the camera will do its work according the used behavior.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorComponent", "Camera getCamera()", "Gets the used camera pointer for direct manipulation.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorComponent", "void setCameraControlLocked(bool locked)",
            "Sets whether the camera can be moved by keys. Note: This should be locked, if a behavior is active, since the camera will be moved automatically.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorComponent", "bool getCameraControlLocked()",
            "Gets the rotation speed for the ai controller game object. Note: This should be locked, if a behavior is active, since the camera will be moved automatically.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorComponent", "void setCameraGameObjectId(String id)", "Sets the camera gameobject id. The camera will then be activated for this behavior.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorComponent", "String getCameraGameObjectId()", "Gets camera gameobject id.");

        gameObjectClass.def("getCameraBehaviorComponentFromName", &getCameraBehaviorComponentFromName);
        gameObjectClass.def("getCameraBehaviorComponent", (CameraBehaviorComponent * (*)(GameObject*)) & getCameraBehaviorComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorComponent getCameraBehaviorComponent()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorComponent getCameraBehaviorComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castCameraBehaviorComponent", &GameObjectController::cast<CameraBehaviorComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CameraBehaviorComponent castCameraBehaviorComponent(CameraBehaviorComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    void CameraBehaviorComponent::acquireActiveCamera(void)
    {
        GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->cameraGameObjectId->getULong());
        if (nullptr != gameObjectPtr)
        {
            const auto cameraCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponent<CameraComponent>());
            if (nullptr != cameraCompPtr)
            {
                this->activeCamera = cameraCompPtr->getCamera();
            }
        }
        else
        {
            this->activeCamera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        }
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    CameraBehaviorBaseComponent::CameraBehaviorBaseComponent() :
        CameraBehaviorComponent(),
        moveSpeed(new Variant(CameraBehaviorBaseComponent::AttrMoveSpeed(), 20.0f, this->attributes)),
        rotationSpeed(new Variant(CameraBehaviorBaseComponent::AttrRotationSpeed(), 20.0f, this->attributes)),
        smoothValue(new Variant(CameraBehaviorBaseComponent::AttrSmoothValue(), 0.1f, this->attributes))
    {
    }

    CameraBehaviorBaseComponent::~CameraBehaviorBaseComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CameraBehaviorBaseComponent] Destructor camera behavior base component for game object: " + this->gameObjectPtr->getName());
    }

    bool CameraBehaviorBaseComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CameraBehaviorComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MoveSpeed")
        {
            this->moveSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RotationSpeed")
        {
            this->rotationSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SmoothValue")
        {
            this->smoothValue->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.1f));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CameraBehaviorBaseComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CameraBehaviorBaseCompPtr clonedCompPtr(boost::make_shared<CameraBehaviorBaseComponent>());

        // Do not clone activated, since its no visible and switched manually in game object controller
        // clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setMoveSpeed(this->moveSpeed->getReal());
        clonedCompPtr->setRotationSpeed(this->rotationSpeed->getReal());
        clonedCompPtr->setSmoothValue(this->smoothValue->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCameraGameObjectId(this->cameraGameObjectId->getULong());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool CameraBehaviorBaseComponent::canStaticAddComponent(GameObject* gameObject)
    {
        if (gameObject->getComponentCount<CameraBehaviorBaseComponent>() < 2)
        {
            return true;
        }
        return false;
    }

    bool CameraBehaviorBaseComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[AiMoveComponent] Init camera behavior base component for game object: " + this->gameObjectPtr->getName());

        return CameraBehaviorComponent::postInit();
    }

    bool CameraBehaviorBaseComponent::connect(void)
    {
        bool success = CameraBehaviorComponent::connect();

        return success;
    }

    bool CameraBehaviorBaseComponent::disconnect(void)
    {
        return CameraBehaviorComponent::disconnect();
    }

    void CameraBehaviorBaseComponent::actualizeValue(Variant* attribute)
    {
        CameraBehaviorComponent::actualizeValue(attribute);

        if (CameraBehaviorBaseComponent::AttrMoveSpeed() == attribute->getName())
        {
            this->setMoveSpeed(attribute->getReal());
        }
        else if (CameraBehaviorBaseComponent::AttrRotationSpeed() == attribute->getName())
        {
            this->setRotationSpeed(attribute->getReal());
        }
        else if (CameraBehaviorBaseComponent::AttrSmoothValue() == attribute->getName())
        {
            this->setSmoothValue(attribute->getReal());
        }
    }

    void CameraBehaviorBaseComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CameraBehaviorComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MoveSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->moveSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RotationSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->rotationSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SmoothValue"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->smoothValue->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    void CameraBehaviorBaseComponent::setActivated(bool activated)
    {
        if (true == activated && nullptr == this->baseCamera)
        {
            this->acquireActiveCamera();
            this->baseCamera = new BaseCamera(this->moveSpeed->getReal(), this->rotationSpeed->getReal());
        }

        CameraBehaviorComponent::setActivated(activated);

        if (true == activated)
        {
            Ogre::Real smoothValue = this->smoothValue->getReal();
            if (0.0f == smoothValue)
            {
                smoothValue = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->activeCamera)->getSmoothValue();
            }
            this->baseCamera->setSmoothValue(smoothValue);
        }
    }

    Ogre::String CameraBehaviorBaseComponent::getClassName(void) const
    {
        return "CameraBehaviorBaseComponent";
    }

    Ogre::String CameraBehaviorBaseComponent::getParentClassName(void) const
    {
        return "CameraBehaviorComponent";
    }

    void CameraBehaviorBaseComponent::setMoveSpeed(Ogre::Real moveSpeed)
    {
        this->moveSpeed->setValue(moveSpeed);
    }

    Ogre::Real CameraBehaviorBaseComponent::getMoveSpeed(void) const
    {
        return moveSpeed->getReal();
    }

    void CameraBehaviorBaseComponent::setRotationSpeed(Ogre::Real rotationSpeed)
    {
        this->rotationSpeed->setValue(rotationSpeed);
    }

    Ogre::Real CameraBehaviorBaseComponent::getRotationSpeed(void) const
    {
        return rotationSpeed->getReal();
    }

    void CameraBehaviorBaseComponent::setSmoothValue(Ogre::Real smoothValue)
    {
        this->smoothValue->setValue(smoothValue);
    }

    Ogre::Real CameraBehaviorBaseComponent::getSmoothValue(void) const
    {
        return smoothValue->getReal();
    }

    // Lua registration part

    CameraBehaviorBaseComponent* getCameraBehaviorBaseComponent(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<CameraBehaviorBaseComponent>(gameObject->getComponentWithOccurrence<CameraBehaviorBaseComponent>(occurrenceIndex)).get();
    }

    CameraBehaviorBaseComponent* getCameraBehaviorBaseComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CameraBehaviorBaseComponent>(gameObject->getComponent<CameraBehaviorBaseComponent>()).get();
    }

    CameraBehaviorBaseComponent* getCameraBehaviorBaseComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CameraBehaviorBaseComponent>(gameObject->getComponentFromName<CameraBehaviorBaseComponent>(name)).get();
    }

    void CameraBehaviorBaseComponent::createStaticApiForLua(lua_State* lua, class_<GameObject>& gameObjectClass, class_<GameObjectController>& gameObjectControllerClass)
    {
        // Attention: guarded because the registry may call this directly (CameraBehaviorBaseComponent
        // is itself a concrete, addable component) AND every one of the five sibling classes below
        // also chains into CameraBehaviorComponent first, not into this function - so in practice
        // this guard mainly protects against the registry calling this class more than once, but
        // costs nothing to keep uniform with the pattern used everywhere else in this file.
        if (true == wasCameraBehaviorBaseComponentRegistered(lua))
        {
            return;
        }

        // Attention: explicit call to CameraBehaviorComponent::createStaticApiForLua() here,
        // because CameraBehaviorBaseComponent's REAL C++ parent is CameraBehaviorComponent (see
        // CameraBehaviorComponents.h) - guaranteed idempotent per lua_State by
        // wasCameraBehaviorComponentRegistered() inside it.
        CameraBehaviorComponent::createStaticApiForLua(lua, gameObjectClass, gameObjectControllerClass);

        module(lua)[class_<CameraBehaviorBaseComponent, CameraBehaviorComponent>("CameraBehaviorBaseComponent")
                .def("setMoveSpeed", &CameraBehaviorBaseComponent::setMoveSpeed)
                .def("getMoveSpeed", &CameraBehaviorBaseComponent::getMoveSpeed)
                .def("setRotationSpeed", &CameraBehaviorBaseComponent::setRotationSpeed)
                .def("getRotationSpeed", &CameraBehaviorBaseComponent::getRotationSpeed)
                .def("setSmoothValue", &CameraBehaviorBaseComponent::setSmoothValue)
                .def("getSmoothValue", &CameraBehaviorBaseComponent::getSmoothValue)];

        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorBaseComponent", "class inherits CameraBehaviorComponent", CameraBehaviorBaseComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorBaseComponent", "void setMoveSpeed(float moveSpeed)", "Sets the camera move speed.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorBaseComponent", "float getMoveSpeed()", "Gets the camera move speed.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorBaseComponent", "void setRotationSpeed(float rotationSpeed)", "Sets the camera rotation speed.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorBaseComponent", "float getRotationSpeed()", "Gets the camera rotation speed.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorBaseComponent", "void setSmoothValue(float smoothValue)",
            "Sets the camera value for more smooth transform. Note: Setting to 0, camera transform is not smooth, setting to 1 would be to smooth and lag behind, a good value is 0.1");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorBaseComponent", "float getSmoothValue()", "Gets the camera value for more smooth transform.");

        gameObjectClass.def("getCameraBehaviorBaseComponentFromName", &getCameraBehaviorBaseComponentFromName);
        gameObjectClass.def("getCameraBehaviorBaseComponent", (CameraBehaviorBaseComponent * (*)(GameObject*)) & getCameraBehaviorBaseComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorBaseComponent getCameraBehaviorBaseComponent()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorBaseComponent getCameraBehaviorBaseComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castCameraBehaviorBaseComponent", &GameObjectController::cast<CameraBehaviorBaseComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CameraBehaviorBaseComponent castCameraBehaviorBaseComponent(CameraBehaviorBaseComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    CameraBehaviorFirstPersonComponent::CameraBehaviorFirstPersonComponent() :
        CameraBehaviorComponent(),
        smoothValue(new Variant(CameraBehaviorFirstPersonComponent::AttrSmoothValue(), 0.6f, this->attributes)),
        rotationSpeed(new Variant(CameraBehaviorFirstPersonComponent::AttrRotationSpeed(), 0.5f, this->attributes)),
        offsetPosition(new Variant(CameraBehaviorFirstPersonComponent::AttrOffsetPosition(), Ogre::Vector3(0.4f, 0.8f, -0.9f), this->attributes))
    {
    }

    CameraBehaviorFirstPersonComponent::~CameraBehaviorFirstPersonComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CameraBehaviorBaseComponent] Destructor camera behavior first person component for game object: " + this->gameObjectPtr->getName());
    }

    bool CameraBehaviorFirstPersonComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CameraBehaviorComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SmoothValue")
        {
            this->smoothValue->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.3f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RotationSpeed")
        {
            this->rotationSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OffsetPosition")
        {
            this->offsetPosition->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3(0.4f, 0.8f, -0.9f)));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CameraBehaviorFirstPersonComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CameraBehaviorFirstPersonCompPtr clonedCompPtr(boost::make_shared<CameraBehaviorFirstPersonComponent>());

        // Do not clone activated, since its no visible and switched manually in game object controller
        // clonedCompPtr->setActivated(this->activated->getBool());

        clonedCompPtr->setSmoothValue(this->smoothValue->getReal());
        clonedCompPtr->setRotationSpeed(this->rotationSpeed->getReal());
        clonedCompPtr->setOffsetPosition(this->offsetPosition->getVector3());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCameraGameObjectId(this->cameraGameObjectId->getULong());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool CameraBehaviorFirstPersonComponent::canStaticAddComponent(GameObject* gameObject)
    {
        if (gameObject->getComponentCount<CameraBehaviorFirstPersonComponent>() < 2)
        {
            return true;
        }
        return false;
    }

    bool CameraBehaviorFirstPersonComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CameraBehaviorFirstPersonComponent] Init camera behavior first person component for game object: " + this->gameObjectPtr->getName());

        return CameraBehaviorComponent::postInit();
    }

    bool CameraBehaviorFirstPersonComponent::connect(void)
    {
        bool success = CameraBehaviorComponent::connect();

        return success;
    }

    bool CameraBehaviorFirstPersonComponent::disconnect(void)
    {
        return CameraBehaviorComponent::disconnect();
    }

    void CameraBehaviorFirstPersonComponent::actualizeValue(Variant* attribute)
    {
        CameraBehaviorComponent::actualizeValue(attribute);

        if (CameraBehaviorFirstPersonComponent::AttrSmoothValue() == attribute->getName())
        {
            this->setSmoothValue(attribute->getReal());
        }
        else if (CameraBehaviorFirstPersonComponent::AttrRotationSpeed() == attribute->getName())
        {
            this->setRotationSpeed(attribute->getReal());
        }
        else if (CameraBehaviorFirstPersonComponent::AttrOffsetPosition() == attribute->getName())
        {
            this->setOffsetPosition(attribute->getVector3());
        }
    }

    void CameraBehaviorFirstPersonComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CameraBehaviorComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SmoothValue"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->smoothValue->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RotationSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->rotationSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OffsetPosition"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->offsetPosition->getVector3())));
        propertiesXML->append_node(propertyXML);
    }

    void CameraBehaviorFirstPersonComponent::setActivated(bool activated)
    {
        if (true == activated && nullptr == this->baseCamera)
        {
            this->acquireActiveCamera();
            this->baseCamera = new FirstPersonCamera(AppStateManager::getSingletonPtr()->getCameraManager()->getCameraBehaviorId(), this->gameObjectPtr->getSceneNode(), this->gameObjectPtr->getDefaultDirection(), this->smoothValue->getReal(),
                this->rotationSpeed->getReal(), this->offsetPosition->getVector3());
        }

        CameraBehaviorComponent::setActivated(activated);

        if (true == activated)
        {
            if (nullptr != this->physicsActiveComponent)
            {
                this->baseCamera->setPhysicsBody(this->physicsActiveComponent->getBody());
            }

            Ogre::Real smoothValue = this->smoothValue->getReal();
            if (0.0f == smoothValue)
            {
                smoothValue = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->activeCamera)->getSmoothValue();
            }
            this->baseCamera->setSmoothValue(smoothValue);
        }
    }

    Ogre::String CameraBehaviorFirstPersonComponent::getClassName(void) const
    {
        return "CameraBehaviorFirstPersonComponent";
    }

    Ogre::String CameraBehaviorFirstPersonComponent::getParentClassName(void) const
    {
        return "CameraBehaviorComponent";
    }

    void CameraBehaviorFirstPersonComponent::setSmoothValue(Ogre::Real smoothValue)
    {
        this->smoothValue->setValue(smoothValue);
    }

    Ogre::Real CameraBehaviorFirstPersonComponent::getSmoothValue(void) const
    {
        return smoothValue->getReal();
    }

    void CameraBehaviorFirstPersonComponent::setRotationSpeed(Ogre::Real rotationSpeed)
    {
        this->rotationSpeed->setValue(rotationSpeed);
    }

    Ogre::Real CameraBehaviorFirstPersonComponent::getRotationSpeed(void) const
    {
        return rotationSpeed->getReal();
    }

    void CameraBehaviorFirstPersonComponent::setOffsetPosition(const Ogre::Vector3& offsetPosition)
    {
        this->offsetPosition->setValue(offsetPosition);
    }

    Ogre::Vector3 CameraBehaviorFirstPersonComponent::getOffsetPosition(void) const
    {
        return offsetPosition->getVector3();
    }

    // Lua registration part

    CameraBehaviorFirstPersonComponent* getCameraBehaviorFirstPersonComponent(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<CameraBehaviorFirstPersonComponent>(gameObject->getComponentWithOccurrence<CameraBehaviorFirstPersonComponent>(occurrenceIndex)).get();
    }

    CameraBehaviorFirstPersonComponent* getCameraBehaviorFirstPersonComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CameraBehaviorFirstPersonComponent>(gameObject->getComponent<CameraBehaviorFirstPersonComponent>()).get();
    }

    CameraBehaviorFirstPersonComponent* getCameraBehaviorFirstPersonComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CameraBehaviorFirstPersonComponent>(gameObject->getComponentFromName<CameraBehaviorFirstPersonComponent>(name)).get();
    }

    void CameraBehaviorFirstPersonComponent::createStaticApiForLua(lua_State* lua, class_<GameObject>& gameObjectClass, class_<GameObjectController>& gameObjectControllerClass)
    {
        // Attention: CameraBehaviorFirstPersonComponent's REAL C++ parent is CameraBehaviorComponent, NOT
        // CameraBehaviorBaseComponent (see CameraBehaviorComponents.h - CameraBehaviorBaseComponent
        // is its SIBLING, both derive from CameraBehaviorComponent directly). The luabind
        // inheritance declared here has to match that real relationship: declaring this against
        // CameraBehaviorBaseComponent would falsely claim CameraBehaviorFirstPersonComponent inherits its
        // moveSpeed/rotationSpeed/smoothValue - methods CameraBehaviorFirstPersonComponent never actually has,
        // and worse, "Rotation Speed" / "Smooth Value" collide by NAME with CameraBehaviorFirstPersonComponent's
        // own, separate XML properties, which corrupts scene loading if the two ever share an
        // init()/actualizeValue() call chain. Calling CameraBehaviorComponent::createStaticApiForLua()
        // explicitly here, instead of relying on registry order, guards against "you cannot derive
        // from an unregistered type" regardless of what order getRegisteredComponentNames() returns
        // classes in (that call is itself idempotent per lua_State, see its own guard).
        CameraBehaviorComponent::createStaticApiForLua(lua, gameObjectClass, gameObjectControllerClass);

        module(lua)[class_<CameraBehaviorFirstPersonComponent, CameraBehaviorComponent>("CameraBehaviorFirstPersonComponent")
                .def("setSmoothValue", &CameraBehaviorFirstPersonComponent::setSmoothValue)
                .def("getSmoothValue", &CameraBehaviorFirstPersonComponent::getSmoothValue)
                .def("setRotationSpeed", &CameraBehaviorFirstPersonComponent::setRotationSpeed)
                .def("getRotationSpeed", &CameraBehaviorFirstPersonComponent::getRotationSpeed)
                .def("setOffsetPosition", &CameraBehaviorFirstPersonComponent::setOffsetPosition)
                .def("getOffsetPosition", &CameraBehaviorFirstPersonComponent::getOffsetPosition)];

        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFirstPersonComponent", "class inherits CameraBehaviorComponent", CameraBehaviorFirstPersonComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFirstPersonComponent", "void setSmoothValue(float smoothValue)",
            "Sets the camera value for more smooth transform. Note: Setting to 0, camera transform is not smooth, setting to 1 would be to smooth and lag behind, a good value is 0.1");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFirstPersonComponent", "float getSmoothValue()", "Gets the camera value for more smooth transform.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFirstPersonComponent", "void setRotationSpeed(float rotationSpeed)", "Sets the camera rotation speed.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFirstPersonComponent", "float getRotationSpeed()", "Gets the camera rotation speed.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFirstPersonComponent", "void setOffsetPosition(Vector3 offsetPosition)", "Sets the camera offset position, it should be away from the game object.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFirstPersonComponent", "Vector3 getOffsetPosition()", "Gets the offset position, the camera is away from the game object.");

        gameObjectClass.def("getCameraBehaviorFirstPersonComponentFromName", &getCameraBehaviorFirstPersonComponentFromName);
        gameObjectClass.def("getCameraBehaviorFirstPersonComponent", (CameraBehaviorFirstPersonComponent * (*)(GameObject*)) & getCameraBehaviorFirstPersonComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorFirstPersonComponent getCameraBehaviorFirstPersonComponent()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorFirstPersonComponent getCameraBehaviorFirstPersonComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castCameraBehaviorFirstPersonComponent", &GameObjectController::cast<CameraBehaviorFirstPersonComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CameraBehaviorFirstPersonComponent castCameraBehaviorFirstPersonComponent(CameraBehaviorFirstPersonComponent other)",
            "Casts an incoming type from function for lua auto completion.");
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    CameraBehaviorThirdPersonComponent::CameraBehaviorThirdPersonComponent() :
        CameraBehaviorComponent(),
        offsetPosition(new Variant(CameraBehaviorThirdPersonComponent::AttrOffsetPosition(), Ogre::Vector3(0.0f, 2.0f, 5.0f), this->attributes)),
        lookAtOffset(new Variant(CameraBehaviorThirdPersonComponent::AttrLookAtOffset(), Ogre::Vector3(0.0f, 1.0f, 0.0f), this->attributes)),
        springForce(new Variant(CameraBehaviorThirdPersonComponent::AttrSpringForce(), 0.1f, this->attributes)),
        friction(new Variant(CameraBehaviorThirdPersonComponent::AttrFriction(), 0.5f, this->attributes)),
        springLength(new Variant(CameraBehaviorThirdPersonComponent::AttrSpringLength(), 6.0f, this->attributes))
    {
    }

    CameraBehaviorThirdPersonComponent::~CameraBehaviorThirdPersonComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CameraBehaviorBaseComponent] Destructor camera behavior third person component for game object: " + this->gameObjectPtr->getName());
    }

    bool CameraBehaviorThirdPersonComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CameraBehaviorComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "YOffset")
        {
            this->offsetPosition->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LookAtOffset")
        {
            this->lookAtOffset->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SpringForce")
        {
            this->springForce->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.1f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Friction")
        {
            this->friction->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SpringLength")
        {
            this->springLength->setValue(XMLConverter::getAttribReal(propertyElement, "data", 6.0f));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CameraBehaviorThirdPersonComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CameraBehaviorThirdPersonCompPtr clonedCompPtr(boost::make_shared<CameraBehaviorThirdPersonComponent>());

        // Do not clone activated, since its no visible and switched manually in game object controller
        // clonedCompPtr->setActivated(this->activated->getBool());

        clonedCompPtr->setOffsetPosition(this->offsetPosition->getVector3());
        clonedCompPtr->setLookAtOffset(this->lookAtOffset->getVector3());
        clonedCompPtr->setSpringForce(this->springForce->getReal());
        clonedCompPtr->setFriction(this->friction->getReal());
        clonedCompPtr->setSpringLength(this->springLength->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCameraGameObjectId(this->cameraGameObjectId->getULong());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool CameraBehaviorThirdPersonComponent::canStaticAddComponent(GameObject* gameObject)
    {
        if (gameObject->getComponentCount<CameraBehaviorThirdPersonComponent>() < 2)
        {
            return true;
        }
        return false;
    }

    bool CameraBehaviorThirdPersonComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CameraBehaviorThirdPersonComponent] Init camera behavior third person component for game object: " + this->gameObjectPtr->getName());

        return CameraBehaviorComponent::postInit();
    }

    bool CameraBehaviorThirdPersonComponent::connect(void)
    {
        bool success = CameraBehaviorComponent::connect();

        return success;
    }

    bool CameraBehaviorThirdPersonComponent::disconnect(void)
    {
        return CameraBehaviorComponent::disconnect();
    }

    void CameraBehaviorThirdPersonComponent::actualizeValue(Variant* attribute)
    {
        CameraBehaviorComponent::actualizeValue(attribute);

        if (CameraBehaviorThirdPersonComponent::AttrOffsetPosition() == attribute->getName())
        {
            this->setOffsetPosition(attribute->getVector3());
        }
        else if (CameraBehaviorThirdPersonComponent::AttrLookAtOffset() == attribute->getName())
        {
            this->setLookAtOffset(attribute->getVector3());
        }
        else if (CameraBehaviorThirdPersonComponent::AttrSpringForce() == attribute->getName())
        {
            this->setSpringForce(attribute->getReal());
        }
        else if (CameraBehaviorThirdPersonComponent::AttrFriction() == attribute->getName())
        {
            this->setFriction(attribute->getReal());
        }
        else if (CameraBehaviorThirdPersonComponent::AttrSpringLength() == attribute->getName())
        {
            this->setSpringLength(attribute->getReal());
        }
    }

    void CameraBehaviorThirdPersonComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CameraBehaviorComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "YOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->offsetPosition->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LookAtOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lookAtOffset->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SpringForce"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->springForce->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Friction"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->friction->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SpringLength"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->springLength->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    void CameraBehaviorThirdPersonComponent::setActivated(bool activated)
    {
        if (true == activated && nullptr == this->baseCamera)
        {
            this->acquireActiveCamera();

            this->baseCamera = new ThirdPersonCamera(AppStateManager::getSingletonPtr()->getCameraManager()->getCameraBehaviorId(), this->gameObjectPtr->getSceneNode(), this->gameObjectPtr->getDefaultDirection(), this->offsetPosition->getVector3(),
                this->lookAtOffset->getVector3(), this->springForce->getReal(), this->friction->getReal(), this->springLength->getReal());
        }
        CameraBehaviorComponent::setActivated(activated);

        if (true == activated && nullptr != this->physicsActiveComponent)
        {
            this->baseCamera->setPhysicsBody(this->physicsActiveComponent->getBody());
        }
    }

    void CameraBehaviorThirdPersonComponent::setOffsetPosition(const Ogre::Vector3& offsetPosition)
    {
        this->offsetPosition->setValue(offsetPosition);
    }

    Ogre::Vector3 CameraBehaviorThirdPersonComponent::getOffsetPosition(void) const
    {
        return this->offsetPosition->getVector3();
    }

    Ogre::String CameraBehaviorThirdPersonComponent::getClassName(void) const
    {
        return "CameraBehaviorThirdPersonComponent";
    }

    Ogre::String CameraBehaviorThirdPersonComponent::getParentClassName(void) const
    {
        return "CameraBehaviorComponent";
    }

    void CameraBehaviorThirdPersonComponent::setLookAtOffset(const Ogre::Vector3& lookAtOffset)
    {
        this->lookAtOffset->setValue(lookAtOffset);
    }

    const Ogre::Vector3 CameraBehaviorThirdPersonComponent::getLookAtOffset(void) const
    {
        return lookAtOffset->getVector3();
    }

    void CameraBehaviorThirdPersonComponent::setSpringForce(Ogre::Real springForce)
    {
        this->springForce->setValue(springForce);
    }

    Ogre::Real CameraBehaviorThirdPersonComponent::getSpringForce(void) const
    {
        return springForce->getReal();
    }

    void CameraBehaviorThirdPersonComponent::setFriction(Ogre::Real friction)
    {
        this->friction->setValue(friction);
    }

    Ogre::Real CameraBehaviorThirdPersonComponent::getFriction(void) const
    {
        return friction->getReal();
    }

    void CameraBehaviorThirdPersonComponent::setSpringLength(Ogre::Real springLength)
    {
        this->springLength->setValue(springLength);
    }

    Ogre::Real CameraBehaviorThirdPersonComponent::getSpringLength(void) const
    {
        return springLength->getReal();
    }

    // Lua registration part

    CameraBehaviorThirdPersonComponent* getCameraBehaviorThirdPersonComponent(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<CameraBehaviorThirdPersonComponent>(gameObject->getComponentWithOccurrence<CameraBehaviorThirdPersonComponent>(occurrenceIndex)).get();
    }

    CameraBehaviorThirdPersonComponent* getCameraBehaviorThirdPersonComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CameraBehaviorThirdPersonComponent>(gameObject->getComponent<CameraBehaviorThirdPersonComponent>()).get();
    }

    CameraBehaviorThirdPersonComponent* getCameraBehaviorThirdPersonComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CameraBehaviorThirdPersonComponent>(gameObject->getComponentFromName<CameraBehaviorThirdPersonComponent>(name)).get();
    }

    void CameraBehaviorThirdPersonComponent::createStaticApiForLua(lua_State* lua, class_<GameObject>& gameObjectClass, class_<GameObjectController>& gameObjectControllerClass)
    {
        // Attention: CameraBehaviorThirdPersonComponent's REAL C++ parent is CameraBehaviorComponent, NOT
        // CameraBehaviorBaseComponent (see CameraBehaviorComponents.h - CameraBehaviorBaseComponent
        // is its SIBLING, both derive from CameraBehaviorComponent directly). The luabind
        // inheritance declared here has to match that real relationship: declaring this against
        // CameraBehaviorBaseComponent would falsely claim CameraBehaviorThirdPersonComponent inherits its
        // moveSpeed/rotationSpeed/smoothValue - methods CameraBehaviorThirdPersonComponent never actually has,
        // and worse, "Rotation Speed" / "Smooth Value" collide by NAME with CameraBehaviorThirdPersonComponent's
        // own, separate XML properties, which corrupts scene loading if the two ever share an
        // init()/actualizeValue() call chain. Calling CameraBehaviorComponent::createStaticApiForLua()
        // explicitly here, instead of relying on registry order, guards against "you cannot derive
        // from an unregistered type" regardless of what order getRegisteredComponentNames() returns
        // classes in (that call is itself idempotent per lua_State, see its own guard).
        CameraBehaviorComponent::createStaticApiForLua(lua, gameObjectClass, gameObjectControllerClass);

        module(lua)[class_<CameraBehaviorThirdPersonComponent, CameraBehaviorComponent>("CameraBehaviorThirdPersonComponent")
                .def("setOffsetPosition", &CameraBehaviorThirdPersonComponent::setOffsetPosition)
                .def("getOffsetPosition", &CameraBehaviorThirdPersonComponent::getOffsetPosition)
                .def("setLookAtOffset", &CameraBehaviorThirdPersonComponent::setLookAtOffset)
                .def("getLookAtOffset", &CameraBehaviorThirdPersonComponent::getLookAtOffset)
                .def("setSpringForce", &CameraBehaviorThirdPersonComponent::setSpringForce)
                .def("getSpringForce", &CameraBehaviorThirdPersonComponent::getSpringForce)
                .def("setFriction", &CameraBehaviorThirdPersonComponent::setFriction)
                .def("getFriction", &CameraBehaviorThirdPersonComponent::getFriction)
                .def("setSpringLength", &CameraBehaviorThirdPersonComponent::setSpringLength)
                .def("getSpringLength", &CameraBehaviorThirdPersonComponent::getSpringLength)];

        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonComponent", "void setOffsetPosition(Vector3 offsetPosition)", "Sets the camera offset position, it should be away from the game object.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonComponent", "Vector3 getOffsetPosition()", "Gets the offset position, the camera is away from the game object.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonComponent", "void setLookAtOffset(Vector3 lookAtOffset)", "Sets the camera look at game object offset.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonComponent", "Vector3 getLookAtOffset()", "Gets the camera look at game object offset.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonComponent", "void setSpringForce(float springForce)",
            "Sets the camera spring force, that is, when the game object is rotated the camera is moved to the same direction but with a spring effect.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonComponent", "float getSpringForce()", "Gets the camera spring force.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonComponent", "void setFriction(float friction)", "Sets the camera friction during movement.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonComponent", "float getFriction()", "Gets the camera friction during movement.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonComponent", "void setSpringLength(float springLength)", "Sets the camera spring length during movement.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonComponent", "float getSpringLength()", "Gets the camera spring length during movement.");

        gameObjectClass.def("getCameraBehaviorThirdPersonComponentFromName", &getCameraBehaviorThirdPersonComponentFromName);
        gameObjectClass.def("getCameraBehaviorThirdPersonComponent", (CameraBehaviorThirdPersonComponent * (*)(GameObject*)) & getCameraBehaviorThirdPersonComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorThirdPersonComponent getCameraBehaviorThirdPersonComponent()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorThirdPersonComponent getCameraBehaviorThirdPersonComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castCameraBehaviorThirdPersonComponent", &GameObjectController::cast<CameraBehaviorThirdPersonComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CameraBehaviorThirdPersonComponent castCameraBehaviorThirdPersonComponent(CameraBehaviorThirdPersonComponent other)",
            "Casts an incoming type from function for lua auto completion.");
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    CameraBehaviorThirdPersonOcclusionComponent::CameraBehaviorThirdPersonOcclusionComponent() :
        CameraBehaviorComponent(),
        offsetPosition(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrOffsetPosition(), Ogre::Vector3(0.0f, 2.0f, 5.0f), this->attributes)),
        lookAtOffset(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrLookAtOffset(), Ogre::Vector3(0.0f, 1.0f, 0.0f), this->attributes)),
        springForce(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrSpringForce(), 0.8f, this->attributes)),
        friction(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrFriction(), 0.6f, this->attributes)),
        springLength(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrSpringLength(), 6.0f, this->attributes)),
        occlusionMaxSpeed(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrOcclusionMaxSpeed(), 100.0f, this->attributes)),
        probeRadius(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrProbeRadius(), 0.25f, this->attributes)),
        skinMargin(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrSkinMargin(), 0.15f, this->attributes)),
        minDistance(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrMinDistance(), 0.5f, this->attributes)),
        releaseSmoothValue(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrReleaseSmoothValue(), 1.5f, this->attributes)),
        pullInSmoothValue(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrPullInSmoothValue(), 10.0f, this->attributes)),
        probeOriginLift(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrProbeOriginLift(), 0.0f, this->attributes)),
        ignoreTagName(new Variant(CameraBehaviorThirdPersonOcclusionComponent::AttrIgnoreTagName(), Ogre::String(""), this->attributes))
    {
        this->offsetPosition->setDescription("Offset of the camera relative to the target, in the camera's local right/up/forward axes (x/y/z).");
        this->lookAtOffset->setDescription("Offset added to the target's position before the camera looks at it, e.g. to aim at head height instead of the pivot.");
        this->springForce->setDescription("Strength of the spring pulling the camera toward its ideal position. Higher values react faster but can overshoot.");
        this->friction->setDescription("Damping applied to the spring's motion. Higher values settle faster with less oscillation; too high feels sluggish.");
        this->springLength->setDescription("Desired distance between the camera and the target when nothing is occluding the view.");
        this->occlusionMaxSpeed->setDescription("Speed threshold (world units/second) above which occlusion probing is skipped for the frame. At very high speeds (e.g. hyperdrive) a single-instant sweep/raycast result has no continuity with the "
                                                "previous frame and can flip between clear and blocked every frame, causing visible camera jitter. Above this threshold the probe is bypassed and the view is treated as unoccluded. Set above normal "
                                                "flight speed and below boost/hyperdrive speed.");
        this->probeRadius->setDescription("Radius of the sphere swept from the target toward the camera to detect occlusion, and of the small ray cluster used against terrain/tree collision.");
        this->skinMargin->setDescription("Extra clearance kept between the camera and an occluding surface, preventing the camera from clipping into geometry it just detected.");
        this->minDistance->setDescription("Hard minimum distance the camera is ever allowed to be from the target, regardless of occlusion.");
        this->releaseSmoothValue->setDescription("How quickly the camera moves back out to its ideal distance once an obstruction is no longer detected. Higher values release faster.");
        this->pullInSmoothValue->setDescription("How quickly the camera pulls in toward a newly detected obstruction. Higher values react faster to prevent clipping, but can feel abrupt.");
        this->probeOriginLift->setDescription("Vertical offset raising the occlusion probe's cast origin above the target, keeping the probe sphere clear of a floor directly underfoot (e.g. inside a building, where the floor is normal "
                                              "geometry and not excluded from the sweep the way outdoor terrain is). 0.0 (default) auto-derives the lift from the target's standing height (GetSize().y * 0.281) when the camera activates; "
                                              "set explicitly to override for targets where the auto value doesn't fit.");
        this->ignoreTagName->setDescription("GameObjects with this tag name are ignored by the occlusion probe. For a big vehicle whose rooms and hull are separate game objects around the camera target "
                                            "(e.g. the walkable Minerva, tag 'Minerva'), otherwise the probe hits the hull from inside and pulls the camera into the ship. Empty = nothing ignored.");
    }

    CameraBehaviorThirdPersonOcclusionComponent::~CameraBehaviorThirdPersonOcclusionComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CameraBehaviorBaseComponent] Destructor camera behavior third person occlusion component for game object: " + this->gameObjectPtr->getName());
    }

    bool CameraBehaviorThirdPersonOcclusionComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CameraBehaviorComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "YOffset")
        {
            this->offsetPosition->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LookAtOffset")
        {
            this->lookAtOffset->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SpringForce")
        {
            this->springForce->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.1f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Friction")
        {
            this->friction->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SpringLength")
        {
            this->springLength->setValue(XMLConverter::getAttribReal(propertyElement, "data", 6.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OcclusionMaxSpeed")
        {
            this->occlusionMaxSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 100.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ProbeRadius")
        {
            this->probeRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.25f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SkinMargin")
        {
            this->skinMargin->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.15f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MinDistance")
        {
            this->minDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ReleaseSmoothValue")
        {
            this->releaseSmoothValue->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.85f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PullInSmoothValue")
        {
            this->pullInSmoothValue->setValue(XMLConverter::getAttribReal(propertyElement, "data", 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ProbeOriginLift")
        {
            this->probeOriginLift->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "IgnoreTagName")
        {
            this->ignoreTagName->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return success;
    }

    GameObjectCompPtr CameraBehaviorThirdPersonOcclusionComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CameraBehaviorThirdPersonOcclusionCompPtr clonedCompPtr(boost::make_shared<CameraBehaviorThirdPersonOcclusionComponent>());

        clonedCompPtr->setOffsetPosition(this->offsetPosition->getVector3());
        clonedCompPtr->setLookAtOffset(this->lookAtOffset->getVector3());
        clonedCompPtr->setSpringForce(this->springForce->getReal());
        clonedCompPtr->setFriction(this->friction->getReal());
        clonedCompPtr->setSpringLength(this->springLength->getReal());
        clonedCompPtr->setOcclusionMaxSpeed(this->occlusionMaxSpeed->getReal());
        clonedCompPtr->setProbeRadius(this->probeRadius->getReal());
        clonedCompPtr->setSkinMargin(this->skinMargin->getReal());
        clonedCompPtr->setMinDistance(this->minDistance->getReal());
        clonedCompPtr->setReleaseSmoothValue(this->releaseSmoothValue->getReal());
        clonedCompPtr->setPullInSmoothValue(this->pullInSmoothValue->getReal());
        clonedCompPtr->setProbeOriginLift(this->probeOriginLift->getReal());
        clonedCompPtr->setIgnoreTagName(this->ignoreTagName->getString());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCameraGameObjectId(this->cameraGameObjectId->getULong());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool CameraBehaviorThirdPersonOcclusionComponent::canStaticAddComponent(GameObject* gameObject)
    {
        if (gameObject->getComponentCount<CameraBehaviorThirdPersonOcclusionComponent>() < 2)
        {
            return true;
        }
        return false;
    }

    bool CameraBehaviorThirdPersonOcclusionComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CameraBehaviorThirdPersonOcclusionComponent] Init camera behavior third person occlusion component for game object: " + this->gameObjectPtr->getName());

        return CameraBehaviorComponent::postInit();
    }

    bool CameraBehaviorThirdPersonOcclusionComponent::connect(void)
    {
        CameraBehaviorComponent::connect();

        if (nullptr != this->baseCamera)
        {
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setShowDebugData(this->bShowDebugData);
        }

        return true;
    }

    bool CameraBehaviorThirdPersonOcclusionComponent::disconnect(void)
    {
        return CameraBehaviorComponent::disconnect();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::actualizeValue(Variant* attribute)
    {
        CameraBehaviorComponent::actualizeValue(attribute);

        if (CameraBehaviorThirdPersonOcclusionComponent::AttrOffsetPosition() == attribute->getName())
        {
            this->setOffsetPosition(attribute->getVector3());
        }
        else if (CameraBehaviorThirdPersonOcclusionComponent::AttrLookAtOffset() == attribute->getName())
        {
            this->setLookAtOffset(attribute->getVector3());
        }
        else if (CameraBehaviorThirdPersonOcclusionComponent::AttrSpringForce() == attribute->getName())
        {
            this->setSpringForce(attribute->getReal());
        }
        else if (CameraBehaviorThirdPersonOcclusionComponent::AttrFriction() == attribute->getName())
        {
            this->setFriction(attribute->getReal());
        }
        else if (CameraBehaviorThirdPersonOcclusionComponent::AttrSpringLength() == attribute->getName())
        {
            this->setSpringLength(attribute->getReal());
        }
        else if (CameraBehaviorThirdPersonOcclusionComponent::AttrOcclusionMaxSpeed() == attribute->getName())
        {
            this->setOcclusionMaxSpeed(attribute->getReal());
        }
        else if (CameraBehaviorThirdPersonOcclusionComponent::AttrProbeRadius() == attribute->getName())
        {
            this->setProbeRadius(attribute->getReal());
        }
        else if (CameraBehaviorThirdPersonOcclusionComponent::AttrSkinMargin() == attribute->getName())
        {
            this->setSkinMargin(attribute->getReal());
        }
        else if (CameraBehaviorThirdPersonOcclusionComponent::AttrMinDistance() == attribute->getName())
        {
            this->setMinDistance(attribute->getReal());
        }
        else if (CameraBehaviorThirdPersonOcclusionComponent::AttrReleaseSmoothValue() == attribute->getName())
        {
            this->setReleaseSmoothValue(attribute->getReal());
        }
        else if (CameraBehaviorThirdPersonOcclusionComponent::AttrPullInSmoothValue() == attribute->getName())
        {
            this->setPullInSmoothValue(attribute->getReal());
        }
        else if (CameraBehaviorThirdPersonOcclusionComponent::AttrProbeOriginLift() == attribute->getName())
        {
            this->setProbeOriginLift(attribute->getReal());
        }
        else if (CameraBehaviorThirdPersonOcclusionComponent::AttrIgnoreTagName() == attribute->getName())
        {
            this->setIgnoreTagName(attribute->getString());
        }
    }

    void CameraBehaviorThirdPersonOcclusionComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CameraBehaviorComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "YOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->offsetPosition->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LookAtOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lookAtOffset->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SpringForce"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->springForce->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Friction"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->friction->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SpringLength"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->springLength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OcclusionMaxSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->occlusionMaxSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ProbeRadius"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->probeRadius->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SkinMargin"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->skinMargin->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MinDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->minDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ReleaseSmoothValue"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->releaseSmoothValue->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "PullInSmoothValue"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->pullInSmoothValue->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ProbeOriginLift"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->probeOriginLift->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "IgnoreTagName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->ignoreTagName->getString())));
        propertiesXML->append_node(propertyXML);
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setActivated(bool activated)
    {
        if (true == activated && nullptr == this->baseCamera)
        {
            this->acquireActiveCamera();

            OgreNewt::World* ogreNewt = nullptr;
            if (nullptr != this->physicsActiveComponent)
            {
                ogreNewt = this->physicsActiveComponent->getOgreNewt();
            }

            this->baseCamera = new ThirdPersonOcclusionCamera(AppStateManager::getSingletonPtr()->getCameraManager()->getCameraBehaviorId(), this->gameObjectPtr->getSceneNode(), ogreNewt, this->gameObjectPtr->getDefaultDirection(),
                this->offsetPosition->getVector3(), this->lookAtOffset->getVector3(), this->springForce->getReal(), this->friction->getReal(), this->springLength->getReal());

            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setProbeRadius(this->probeRadius->getReal());
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setSkinMargin(this->skinMargin->getReal());
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setMinDistance(this->minDistance->getReal());
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setReleaseSmoothValue(this->releaseSmoothValue->getReal());
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setPullInSmoothValue(this->pullInSmoothValue->getReal());
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setIgnoreGameObjectId(this->gameObjectPtr->getId());
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setShowDebugData(this->bShowDebugData);
            // setPullInSmoothValue() and setProbeCacheEpsilon() use their built-in defaults
            // unless you want to expose them as additional Variants too, same pattern as
            // the others - say so and I'll add them.
            // probeOriginLift == 0.0f means "auto": derive from the target's standing
            // height instead of requiring per-target manual tuning. 0.281 was measured
            // empirically (0.5 world units worked well for a target with size.y = 1.78032;
            // 0.5 / 1.78032 ~= 0.281) and keeps the probe sphere clear of an interior
            // floor directly underfoot for characters of different scale.
            Ogre::Real resolvedProbeOriginLift = this->probeOriginLift->getReal();
            if (resolvedProbeOriginLift <= 0.0f)
            {
                resolvedProbeOriginLift = this->gameObjectPtr->getSize().y * 0.281f;
            }
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setProbeOriginLift(resolvedProbeOriginLift);
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setIgnoreGameObjectId(this->gameObjectPtr->getId());
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setIgnoreTagName(this->ignoreTagName->getString());
        }
        CameraBehaviorComponent::setActivated(activated);

        if (true == activated && nullptr != this->physicsActiveComponent)
        {
            this->baseCamera->setPhysicsBody(this->physicsActiveComponent->getBody());
        }
    }

    void CameraBehaviorThirdPersonOcclusionComponent::snapToTarget(void) const
    {
        if (nullptr != this->baseCamera)
        {
            this->baseCamera->snapToTarget();
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                "[CameraBehaviorThirdPersonOcclusionComponent] Cannot snap to target, because the base camera is null at that point. Maybe activatePlayerController for this for game object: " + this->gameObjectPtr->getName() +
                    " has not been called.");
        }
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setOffsetPosition(const Ogre::Vector3& offsetPosition)
    {
        this->offsetPosition->setValue(offsetPosition);
        // Also at runtime, e.g. a script that moves the camera closer while the player stands. The camera runs on the logic thread like Lua.
        if (nullptr != this->baseCamera)
        {
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setOffsetPosition(offsetPosition);
        }
    }

    Ogre::Vector3 CameraBehaviorThirdPersonOcclusionComponent::getOffsetPosition(void) const
    {
        return this->offsetPosition->getVector3();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setLookAtOffset(const Ogre::Vector3& lookAtOffset)
    {
        this->lookAtOffset->setValue(lookAtOffset);
        // Also at runtime, e.g. a script that moves the camera closer while the player stands. The camera runs on the logic thread like Lua.
        if (nullptr != this->baseCamera)
        {
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setLookAtOffset(lookAtOffset);
        }
    }

    const Ogre::Vector3 CameraBehaviorThirdPersonOcclusionComponent::getLookAtOffset(void) const
    {
        return this->lookAtOffset->getVector3();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setSpringForce(Ogre::Real springForce)
    {
        this->springForce->setValue(springForce);
        // Also at runtime, e.g. a script that moves the camera closer while the player stands. The camera runs on the logic thread like Lua.
        if (nullptr != this->baseCamera)
        {
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setCameraSpring(springForce);
        }
    }

    Ogre::Real CameraBehaviorThirdPersonOcclusionComponent::getSpringForce(void) const
    {
        return this->springForce->getReal();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setFriction(Ogre::Real friction)
    {
        this->friction->setValue(friction);
    }

    Ogre::Real CameraBehaviorThirdPersonOcclusionComponent::getFriction(void) const
    {
        return this->friction->getReal();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setSpringLength(Ogre::Real springLength)
    {
        this->springLength->setValue(springLength);
        // Also at runtime, e.g. a script that moves the camera closer while the player stands. The camera runs on the logic thread like Lua.
        if (nullptr != this->baseCamera)
        {
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setCameraSpringLength(springLength);
        }
    }

    Ogre::Real CameraBehaviorThirdPersonOcclusionComponent::getSpringLength(void) const
    {
        return this->springLength->getReal();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setOcclusionMaxSpeed(Ogre::Real occlusionMaxSpeed)
    {
        this->occlusionMaxSpeed->setValue(occlusionMaxSpeed);
    }

    Ogre::Real CameraBehaviorThirdPersonOcclusionComponent::getOcclusionMaxSpeed(void) const
    {
        return this->occlusionMaxSpeed->getReal();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setProbeRadius(Ogre::Real probeRadius)
    {
        this->probeRadius->setValue(probeRadius);
    }

    Ogre::Real CameraBehaviorThirdPersonOcclusionComponent::getProbeRadius(void) const
    {
        return this->probeRadius->getReal();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setSkinMargin(Ogre::Real skinMargin)
    {
        this->skinMargin->setValue(skinMargin);
    }

    Ogre::Real CameraBehaviorThirdPersonOcclusionComponent::getSkinMargin(void) const
    {
        return this->skinMargin->getReal();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setMinDistance(Ogre::Real minDistance)
    {
        this->minDistance->setValue(minDistance);
    }

    Ogre::Real CameraBehaviorThirdPersonOcclusionComponent::getMinDistance(void) const
    {
        return this->minDistance->getReal();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setReleaseSmoothValue(Ogre::Real releaseSmoothValue)
    {
        this->releaseSmoothValue->setValue(releaseSmoothValue);
    }

    Ogre::Real CameraBehaviorThirdPersonOcclusionComponent::getReleaseSmoothValue(void) const
    {
        return this->releaseSmoothValue->getReal();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setPullInSmoothValue(Ogre::Real pullInSmoothValue)
    {
        this->pullInSmoothValue->setValue(pullInSmoothValue);
    }

    Ogre::Real CameraBehaviorThirdPersonOcclusionComponent::getPullInSmoothValue(void) const
    {
        return this->pullInSmoothValue->getReal();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setProbeOriginLift(Ogre::Real probeOriginLift)
    {
        this->probeOriginLift->setValue(probeOriginLift);
    }

    Ogre::Real CameraBehaviorThirdPersonOcclusionComponent::getProbeOriginLift(void) const
    {
        return this->probeOriginLift->getReal();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::setIgnoreTagName(const Ogre::String& ignoreTagName)
    {
        this->ignoreTagName->setValue(ignoreTagName);
        if (nullptr != this->baseCamera)
        {
            static_cast<ThirdPersonOcclusionCamera*>(this->baseCamera)->setIgnoreTagName(ignoreTagName);
        }
    }

    Ogre::String CameraBehaviorThirdPersonOcclusionComponent::getIgnoreTagName(void) const
    {
        return this->ignoreTagName->getString();
    }

    Ogre::String CameraBehaviorThirdPersonOcclusionComponent::getClassName(void) const
    {
        return "CameraBehaviorThirdPersonOcclusionComponent";
    }

    Ogre::String CameraBehaviorThirdPersonOcclusionComponent::getParentClassName(void) const
    {
        return "CameraBehaviorComponent";
    }

    // Lua registration part

    CameraBehaviorThirdPersonOcclusionComponent* getCameraBehaviorThirdPersonOcclusionComponent(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<CameraBehaviorThirdPersonOcclusionComponent>(gameObject->getComponentWithOccurrence<CameraBehaviorThirdPersonOcclusionComponent>(occurrenceIndex)).get();
    }

    CameraBehaviorThirdPersonOcclusionComponent* getCameraBehaviorThirdPersonOcclusionComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CameraBehaviorThirdPersonOcclusionComponent>(gameObject->getComponent<CameraBehaviorThirdPersonOcclusionComponent>()).get();
    }

    CameraBehaviorThirdPersonOcclusionComponent* getCameraBehaviorThirdPersonOcclusionComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CameraBehaviorThirdPersonOcclusionComponent>(gameObject->getComponentFromName<CameraBehaviorThirdPersonOcclusionComponent>(name)).get();
    }

    void CameraBehaviorThirdPersonOcclusionComponent::createStaticApiForLua(lua_State* lua, class_<GameObject>& gameObjectClass, class_<GameObjectController>& gameObjectControllerClass)
    {
        // Attention: CameraBehaviorThirdPersonOcclusionComponent's REAL C++ parent is CameraBehaviorComponent, NOT
        // CameraBehaviorBaseComponent (see CameraBehaviorComponents.h - CameraBehaviorBaseComponent
        // is its SIBLING, both derive from CameraBehaviorComponent directly). The luabind
        // inheritance declared here has to match that real relationship: declaring this against
        // CameraBehaviorBaseComponent would falsely claim CameraBehaviorThirdPersonOcclusionComponent inherits its
        // moveSpeed/rotationSpeed/smoothValue - methods CameraBehaviorThirdPersonOcclusionComponent never actually has,
        // and worse, "Rotation Speed" / "Smooth Value" collide by NAME with CameraBehaviorThirdPersonOcclusionComponent's
        // own, separate XML properties, which corrupts scene loading if the two ever share an
        // init()/actualizeValue() call chain. Calling CameraBehaviorComponent::createStaticApiForLua()
        // explicitly here, instead of relying on registry order, guards against "you cannot derive
        // from an unregistered type" regardless of what order getRegisteredComponentNames() returns
        // classes in (that call is itself idempotent per lua_State, see its own guard).
        CameraBehaviorComponent::createStaticApiForLua(lua, gameObjectClass, gameObjectControllerClass);

        module(lua)[class_<CameraBehaviorThirdPersonOcclusionComponent, CameraBehaviorComponent>("CameraBehaviorThirdPersonOcclusionComponent")
                .def("setOffsetPosition", &CameraBehaviorThirdPersonOcclusionComponent::setOffsetPosition)
                .def("getOffsetPosition", &CameraBehaviorThirdPersonOcclusionComponent::getOffsetPosition)
                .def("setLookAtOffset", &CameraBehaviorThirdPersonOcclusionComponent::setLookAtOffset)
                .def("getLookAtOffset", &CameraBehaviorThirdPersonOcclusionComponent::getLookAtOffset)
                .def("setSpringForce", &CameraBehaviorThirdPersonOcclusionComponent::setSpringForce)
                .def("getSpringForce", &CameraBehaviorThirdPersonOcclusionComponent::getSpringForce)
                .def("setFriction", &CameraBehaviorThirdPersonOcclusionComponent::setFriction)
                .def("getFriction", &CameraBehaviorThirdPersonOcclusionComponent::getFriction)
                .def("setSpringLength", &CameraBehaviorThirdPersonOcclusionComponent::setSpringLength)
                .def("getSpringLength", &CameraBehaviorThirdPersonOcclusionComponent::getSpringLength)
                .def("setOcclusionMaxSpeed", &CameraBehaviorThirdPersonOcclusionComponent::setOcclusionMaxSpeed)
                .def("getOcclusionMaxSpeed", &CameraBehaviorThirdPersonOcclusionComponent::getOcclusionMaxSpeed)
                .def("setProbeOriginLift", &CameraBehaviorThirdPersonOcclusionComponent::setProbeOriginLift)
                .def("getProbeOriginLift", &CameraBehaviorThirdPersonOcclusionComponent::getProbeOriginLift)
                .def("setIgnoreTagName", &CameraBehaviorThirdPersonOcclusionComponent::setIgnoreTagName)
                .def("getIgnoreTagName", &CameraBehaviorThirdPersonOcclusionComponent::getIgnoreTagName)];

        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "void setOffsetPosition(Vector3 offsetPosition)",
            "Sets the offset of the camera relative to the target, in the camera's local right/up/forward axes (x/y/z).");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "Vector3 getOffsetPosition()", "Gets the offset of the camera relative to the target.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "void setLookAtOffset(Vector3 lookAtOffset)",
            "Sets the offset added to the target's position before the camera looks at it, e.g. to aim at head height instead of the pivot.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "Vector3 getLookAtOffset()", "Gets the look-at offset applied to the target's position.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "void setSpringForce(float springForce)",
            "Sets the strength of the spring pulling the camera toward its ideal position. Higher values react faster but can overshoot.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "float getSpringForce()", "Gets the spring force pulling the camera toward its ideal position.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "void setFriction(float friction)",
            "Sets the damping applied to the spring's motion. Higher values settle faster with less oscillation; too high feels sluggish.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "float getFriction()", "Gets the damping applied to the spring's motion.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "void setSpringLength(float springLength)", "Sets the desired distance between the camera and the target when nothing is occluding the view.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "float getSpringLength()", "Gets the desired distance between the camera and the target.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "void setOcclusionMaxSpeed(float occlusionMaxSpeed)",
            "Sets the speed threshold (world units/second) above which occlusion probing is skipped for the frame. At very high speeds (e.g. hyperdrive) a single-instant probe result has no continuity with the previous frame and can cause visible "
            "camera jitter; above this threshold the view is treated as unoccluded. Set above normal flight speed and below boost/hyperdrive speed.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "float getOcclusionMaxSpeed()", "Gets the speed threshold above which occlusion probing is skipped.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "void setProbeOriginLift(float probeOriginLift)",
            "Sets the vertical lift added to the occlusion probe's cast origin, keeping the probe clear of a floor directly underfoot (e.g. inside a building). "
            "0.0 (default) auto-derives the lift from the target's standing height instead of requiring manual tuning per target.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "float getProbeOriginLift()", "Gets the configured probe origin lift. 0.0 means auto-derive from target size, not that no lift is applied.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "void setIgnoreTagName(string ignoreTagName)",
            "Sets the tag name of game objects the occlusion probe looks through, e.g. the rooms and hull of a big ship around the camera target. Empty = nothing ignored.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorThirdPersonOcclusionComponent", "string getIgnoreTagName()", "Gets the tag name of game objects the occlusion probe looks through.");

        gameObjectClass.def("getCameraBehaviorThirdPersonOcclusionComponentFromName", &getCameraBehaviorThirdPersonOcclusionComponentFromName);
        gameObjectClass.def("getCameraBehaviorThirdPersonOcclusionComponent", (CameraBehaviorThirdPersonOcclusionComponent * (*)(GameObject*)) & getCameraBehaviorThirdPersonOcclusionComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorThirdPersonOcclusionComponent getCameraBehaviorThirdPersonOcclusionComponent()",
            "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorThirdPersonOcclusionComponent getCameraBehaviorThirdPersonOcclusionComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castCameraBehaviorThirdPersonOcclusionComponent", &GameObjectController::cast<CameraBehaviorThirdPersonOcclusionComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CameraBehaviorThirdPersonOcclusionComponent castCameraBehaviorThirdPersonOcclusionComponent(CameraBehaviorThirdPersonOcclusionComponent other)",
            "Casts an incoming type from function for lua auto completion.");
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    CameraBehaviorFollow2DComponent::CameraBehaviorFollow2DComponent() :
        CameraBehaviorComponent(),
        smoothValue(new Variant(CameraBehaviorFollow2DComponent::AttrSmoothValue(), 0.6f, this->attributes)),
        offsetPosition(new Variant(CameraBehaviorFollow2DComponent::AttrOffsetPosition(), Ogre::Vector3(0.0f, 1.0f, 5.0f), this->attributes)),
        borderOffset(new Variant(CameraBehaviorFollow2DComponent::AttrBorderOffset(), Ogre::Vector3(0.0f, 0.0f, 0.0f), this->attributes)),
        lookaheadFactor(new Variant(CameraBehaviorFollow2DComponent::AttrLookaheadFactor(), Ogre::Vector2::ZERO, this->attributes)),
        lookaheadMax(new Variant(CameraBehaviorFollow2DComponent::AttrLookaheadMax(), Ogre::Vector2(2.0f, 1.0f), this->attributes)),
        lookaheadSmooth(new Variant(CameraBehaviorFollow2DComponent::AttrLookaheadSmooth(), 0.6f, this->attributes)),
        zoomBlendTime(new Variant(CameraBehaviorFollow2DComponent::AttrZoomBlendTime(), 0.5f, this->attributes)),
        shakeMaxOffset(new Variant(CameraBehaviorFollow2DComponent::AttrShakeMaxOffset(), Ogre::Vector2(0.6f, 0.45f), this->attributes)),
        shakeFrequency(new Variant(CameraBehaviorFollow2DComponent::AttrShakeFrequency(), 22.0f, this->attributes)),
        shakeDecay(new Variant(CameraBehaviorFollow2DComponent::AttrShakeDecay(), 1.6f, this->attributes)),
        edgeOrthographic(new Variant(CameraBehaviorFollow2DComponent::AttrEdgeOrthographic(), false, this->attributes)),
        edgeOrthoBlendTime(new Variant(CameraBehaviorFollow2DComponent::AttrEdgeOrthoBlendTime(), 0.35f, this->attributes)),
        bottomHudMargin(new Variant(CameraBehaviorFollow2DComponent::AttrBottomHudMargin(), 0.0f, this->attributes)),
        forcedOrthographic(false)
    {
        this->lookaheadFactor->setDescription("Seconds of the player's current velocity the camera leads by: x across, y vertically. ZERO BY DEFAULT - at 0 "
                                              "this camera behaves exactly as it did before the lookahead existed.\n"
                                              "Judge the value against the VIEW WIDTH, not in meters: at an offset of 5 along z and 65 degrees field of view "
                                              "the half width is under 6 meters, so a lead of 2 meters is already a third of the screen and reads as a lurch "
                                              "on every start and stop. Start at 0.1 on x and work up. Keep y at 0 unless you want the screen to pump on "
                                              "every jump - vertical lead is what makes a platformer camera feel seasick.");

        this->lookaheadMax->setDescription("Hard cap on the lead distance in meters, per axis. Without it the lead grows with the velocity and has no "
                                           "upper bound at all, so a dash throws the camera off the player entirely.");

        this->lookaheadSmooth->setDescription("Settle time of the lead in SECONDS - not a per-frame weight. Deliberately separate from Smooth Value: a lead "
                                              "that arrives as fast as the camera moves reads as a twitch on every direction tap. 0.5 to 0.8 turns the lead "
                                              "into a drift. Frame rate independent, so it feels the same at 60 and at 180 fps.");
        this->lookaheadSmooth->setConstraints(0.0f, 3.0f);

        this->zoomBlendTime->setDescription("Seconds a zoom change takes to settle, used by setZoom and by the camera zones. 0 snaps. The blend is frame "
                                            "rate independent, so it takes the same wall clock time at 60 and at 180 fps.");
        this->zoomBlendTime->setConstraints(0.0f, 10.0f);

        this->shakeMaxOffset->setDescription("Maximum shake displacement in meters at full trauma, x across and y vertically. Slightly less on y than on "
                                             "x keeps a hit from reading as a jump.");

        this->shakeFrequency->setDescription("Shake oscillation rate. Around 20 to 25 reads as an impact; below 10 it reads as an earthquake and above 40 "
                                             "it disappears into the pixel grid.");
        this->shakeFrequency->setConstraints(0.1f, 200.0f);

        this->shakeDecay->setDescription("Trauma lost per second. 1.6 means a full strength shake is gone in roughly 0.6 seconds. Trauma ACCUMULATES per "
                                         "hit and is applied squared, which is what lets a single addShake call carry impact strength.");
        this->shakeDecay->setConstraints(0.01f, 20.0f);

        this->edgeOrthographic->setDescription("Morphs towards an orthographic projection while the camera is clamped against a horizontal bound and the "
                                               "player walks further out to the side, so a tall wall in front of the play plane can no longer swallow him.\n"
                                               "OFF by default on purpose. The morph itself is continuous - nothing pops any more - but going orthographic "
                                               "collapses the parallax between depth layers, so decor bands in front of and behind the play plane visibly "
                                               "slide for the duration of the blend. Fading the occluder out instead (alwaysShowGameObject) costs nothing "
                                               "visually; this is the fallback for when that is not an option.");

        this->edgeOrthoBlendTime->setDescription("Seconds the orthographic morph takes each way. 0 restores the old hard switch, which is what the pop came "
                                                 "from. 0.3 to 0.5 hides the transition; longer makes the parallax slide easier to notice, not harder.");
        this->edgeOrthoBlendTime->setConstraints(0.0f, 5.0f);

        this->bottomHudMargin->setDescription("Meters the camera may go below the lower scene bound. A HUD at the bottom of the screen (e.g. the statusbar) "
                                              "covers the lowest part of the view; with the HUD's height in meters here, the floor behind it can be scrolled into "
                                              "the visible area. Only the lower clamp moves, so unlike a y border offset nothing above the level shows when the "
                                              "player is at the top. Set the y of 'Border Offset' back to 0 when using this. 0 = off.");
        this->bottomHudMargin->setConstraints(0.0f, 10.0f);
    }

    CameraBehaviorFollow2DComponent::~CameraBehaviorFollow2DComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CameraBehaviorFollow2DComponent] Destructor camera behavior follow 2D component for game object: " + this->gameObjectPtr->getName());
    }

    bool CameraBehaviorFollow2DComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CameraBehaviorComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SmoothValue")
        {
            this->smoothValue->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.1f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OffsetPosition")
        {
            this->offsetPosition->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3(0.0f, 1.0f, -5.0f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BorderOffset")
        {
            this->borderOffset->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LookaheadFactor")
        {
            this->lookaheadFactor->setValue(XMLConverter::getAttribVector2(propertyElement, "data", Ogre::Vector2::ZERO));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LookaheadMax")
        {
            this->lookaheadMax->setValue(XMLConverter::getAttribVector2(propertyElement, "data", Ogre::Vector2(2.0f, 1.0f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LookaheadSmooth")
        {
            this->lookaheadSmooth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.6f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ZoomBlendTime")
        {
            this->zoomBlendTime->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShakeMaxOffset")
        {
            this->shakeMaxOffset->setValue(XMLConverter::getAttribVector2(propertyElement, "data", Ogre::Vector2(0.6f, 0.45f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShakeFrequency")
        {
            this->shakeFrequency->setValue(XMLConverter::getAttribReal(propertyElement, "data", 22.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShakeDecay")
        {
            this->shakeDecay->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.6f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "EdgeOrthographic")
        {
            this->edgeOrthographic->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "EdgeOrthoBlendTime")
        {
            this->edgeOrthoBlendTime->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.35f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BottomHudMargin")
        {
            this->bottomHudMargin->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CameraBehaviorFollow2DComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CameraBehaviorFollow2DCompPtr clonedCompPtr(boost::make_shared<CameraBehaviorFollow2DComponent>());

        // Do not clone activated, since its no visible and switched manually in game object controller
        // clonedCompPtr->setActivated(this->activated->getBool());

        clonedCompPtr->setSmoothValue(this->smoothValue->getReal());
        clonedCompPtr->setOffsetPosition(this->offsetPosition->getVector3());
        clonedCompPtr->setBorderOffset(this->borderOffset->getVector3());

        clonedCompPtr->setLookaheadFactor(this->lookaheadFactor->getVector2());
        clonedCompPtr->setLookaheadMax(this->lookaheadMax->getVector2());
        clonedCompPtr->setLookaheadSmooth(this->lookaheadSmooth->getReal());
        clonedCompPtr->setZoomBlendTime(this->zoomBlendTime->getReal());
        clonedCompPtr->setShakeMaxOffset(this->shakeMaxOffset->getVector2());
        clonedCompPtr->setShakeFrequency(this->shakeFrequency->getReal());
        clonedCompPtr->setShakeDecay(this->shakeDecay->getReal());
        clonedCompPtr->setEdgeOrthographic(this->edgeOrthographic->getBool());
        clonedCompPtr->setEdgeOrthoBlendTime(this->edgeOrthoBlendTime->getReal());
        clonedCompPtr->setBottomHudMargin(this->bottomHudMargin->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCameraGameObjectId(this->cameraGameObjectId->getULong());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool CameraBehaviorFollow2DComponent::canStaticAddComponent(GameObject* gameObject)
    {
        if (gameObject->getComponentCount<CameraBehaviorFollow2DComponent>() < 2)
        {
            return true;
        }
        return false;
    }

    bool CameraBehaviorFollow2DComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CameraBehaviorFollow2DComponent] Init camera behavior follow 2D component for game object: " + this->gameObjectPtr->getName());

        return CameraBehaviorComponent::postInit();
    }

    bool CameraBehaviorFollow2DComponent::connect(void)
    {
        bool success = CameraBehaviorComponent::connect();

        return success;
    }

    bool CameraBehaviorFollow2DComponent::disconnect(void)
    {
        return CameraBehaviorComponent::disconnect();
    }

    void CameraBehaviorFollow2DComponent::actualizeValue(Variant* attribute)
    {
        CameraBehaviorComponent::actualizeValue(attribute);

        if (CameraBehaviorFollow2DComponent::AttrSmoothValue() == attribute->getName())
        {
            this->setSmoothValue(attribute->getReal());
        }
        else if (CameraBehaviorFollow2DComponent::AttrOffsetPosition() == attribute->getName())
        {
            this->setOffsetPosition(attribute->getVector3());
        }
        else if (CameraBehaviorFollow2DComponent::AttrBorderOffset() == attribute->getName())
        {
            this->setBorderOffset(attribute->getVector3());
        }
        else if (CameraBehaviorFollow2DComponent::AttrLookaheadFactor() == attribute->getName())
        {
            this->setLookaheadFactor(attribute->getVector2());
        }
        else if (CameraBehaviorFollow2DComponent::AttrLookaheadMax() == attribute->getName())
        {
            this->setLookaheadMax(attribute->getVector2());
        }
        else if (CameraBehaviorFollow2DComponent::AttrLookaheadSmooth() == attribute->getName())
        {
            this->setLookaheadSmooth(attribute->getReal());
        }
        else if (CameraBehaviorFollow2DComponent::AttrZoomBlendTime() == attribute->getName())
        {
            this->setZoomBlendTime(attribute->getReal());
        }
        else if (CameraBehaviorFollow2DComponent::AttrShakeMaxOffset() == attribute->getName())
        {
            this->setShakeMaxOffset(attribute->getVector2());
        }
        else if (CameraBehaviorFollow2DComponent::AttrShakeFrequency() == attribute->getName())
        {
            this->setShakeFrequency(attribute->getReal());
        }
        else if (CameraBehaviorFollow2DComponent::AttrShakeDecay() == attribute->getName())
        {
            this->setShakeDecay(attribute->getReal());
        }
        else if (CameraBehaviorFollow2DComponent::AttrEdgeOrthographic() == attribute->getName())
        {
            this->setEdgeOrthographic(attribute->getBool());
        }
        else if (CameraBehaviorFollow2DComponent::AttrEdgeOrthoBlendTime() == attribute->getName())
        {
            this->setEdgeOrthoBlendTime(attribute->getReal());
        }
        else if (CameraBehaviorFollow2DComponent::AttrBottomHudMargin() == attribute->getName())
        {
            this->setBottomHudMargin(attribute->getReal());
        }
    }

    void CameraBehaviorFollow2DComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CameraBehaviorComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SmoothValue"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->smoothValue->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OffsetPosition"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->offsetPosition->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BorderOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->borderOffset->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LookaheadFactor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lookaheadFactor->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LookaheadMax"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lookaheadMax->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LookaheadSmooth"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lookaheadSmooth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ZoomBlendTime"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->zoomBlendTime->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShakeMaxOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shakeMaxOffset->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShakeFrequency"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shakeFrequency->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShakeDecay"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shakeDecay->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "EdgeOrthographic"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->edgeOrthographic->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "EdgeOrthoBlendTime"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->edgeOrthoBlendTime->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BottomHudMargin"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->bottomHudMargin->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    void CameraBehaviorFollow2DComponent::setActivated(bool activated)
    {
        if (true == activated && nullptr == this->baseCamera)
        {
            this->acquireActiveCamera();

            this->baseCamera = new FollowCamera2D(AppStateManager::getSingletonPtr()->getCameraManager()->getCameraBehaviorId(), this->gameObjectPtr->getSceneNode(), this->offsetPosition->getVector3(), this->smoothValue->getReal());
        }

        CameraBehaviorComponent::setActivated(activated);

        // Narrower screen than the design screen (e.g. Steam Deck 16:10, scenes designed for 16:9): The CameraComponent would widen the vertical FOV to keep
        // the horizontal view, but for a 2.5D side view that looks down into the depth far too much (60 degrees became 81 on the Steam Deck).
        // Instead the designed FOV is kept and the camera moves back along its view axis, which shows the same width at the play plane with the flat 2.5D perspective.
        // Attention: Before setBounds, because setBounds captures the FOV.
        {
            CameraComponent* cameraComponent = nullptr;
            GameObjectPtr cameraGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->cameraGameObjectId->getULong());
            if (nullptr != cameraGameObjectPtr)
            {
                const auto cameraCompPtr = NOWA::makeStrongPtr(cameraGameObjectPtr->getComponent<CameraComponent>());
                if (nullptr != cameraCompPtr)
                {
                    cameraComponent = cameraCompPtr.get();
                }
            }

            if (nullptr != cameraComponent)
            {
                cameraComponent->setAspectFovyAdjustment(false == activated);
            }

            if (true == activated && nullptr != this->baseCamera && nullptr != this->baseCamera->getCamera())
            {
                const Ogre::Real aspectRatio = this->baseCamera->getCamera()->getAspectRatio();
                const Ogre::Real designAspectRatio = CameraComponent::getDesignAspectRatio();
                Ogre::Real aspectDistanceFactor = 1.0f;
                if (aspectRatio > 0.0f && aspectRatio < designAspectRatio)
                {
                    // The offset z (e.g. 11) is meant for 16:9. Narrower screens keep the width at the play plane: Steam Deck 1280 x 800 (aspect 1.6): 1.78 / 1.6 = 1.11,
                    // so 11 becomes 12.2 (was 16.3 with 21:9 as reference). 16:9 and wider screens (21:9) use the offset as is.
                    aspectDistanceFactor = designAspectRatio / aspectRatio;
                }
                static_cast<FollowCamera2D*>(this->baseCamera)->setAspectDistanceFactor(aspectDistanceFactor);
            }
        }

        if (nullptr != this->baseCamera)
        {
            static_cast<FollowCamera2D*>(this->baseCamera)->setBorderOffset(this->borderOffset->getVector3());
            static_cast<FollowCamera2D*>(this->baseCamera)->setBounds(Core::getSingletonPtr()->getCurrentSceneBoundLeftNear(), Core::getSingletonPtr()->getCurrentSceneBoundRightFar());

            // After setBounds, because setBounds is what first computes the view extents - and
            // the tuning values below are what the extents are computed FROM once a zoom is in
            // play. Pushed here rather than in the setters alone, so a scene that was loaded
            // before the camera existed still arrives at the same state.
            this->applyTuning();
        }

        if (true == activated)
        {
            if (nullptr != this->physicsActiveComponent)
            {
                this->baseCamera->setPhysicsBody(this->physicsActiveComponent->getBody());
            }

            Ogre::Real smoothValue = this->smoothValue->getReal();
            if (0.0f == smoothValue)
            {
                smoothValue = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->activeCamera)->getSmoothValue();
            }
            this->baseCamera->setSmoothValue(smoothValue);
        }
    }

    Ogre::String CameraBehaviorFollow2DComponent::getClassName(void) const
    {
        return "CameraBehaviorFollow2DComponent";
    }

    Ogre::String CameraBehaviorFollow2DComponent::getParentClassName(void) const
    {
        return "CameraBehaviorComponent";
    }

    FollowCamera2D* CameraBehaviorFollow2DComponent::getFollowCamera2D(void) const
    {
        // The behavior is created lazily in setActivated, so everything that reaches through to
        // it has to cope with it not existing yet. That is a C++ lifetime fact, not a defensive
        // existence check: the editor calls the setters while the scene is still being built.
        return static_cast<FollowCamera2D*>(this->baseCamera);
    }

    void CameraBehaviorFollow2DComponent::applyTuning(void)
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return;
        }

        followCamera->setLookahead(this->lookaheadFactor->getVector2(), this->lookaheadMax->getVector2(), this->lookaheadSmooth->getReal());
        followCamera->setZoomBlendTime(this->zoomBlendTime->getReal());
        followCamera->setShakeParameters(this->shakeMaxOffset->getVector2(), this->shakeFrequency->getReal(), this->shakeDecay->getReal());
        followCamera->setEdgeOrthographicEnabled(this->edgeOrthographic->getBool(), this->edgeOrthoBlendTime->getReal());
        followCamera->setForcedOrthographic(this->forcedOrthographic);
        followCamera->setBottomHudMargin(this->bottomHudMargin->getReal());
    }

    void CameraBehaviorFollow2DComponent::setSmoothValue(Ogre::Real smoothValue)
    {
        this->smoothValue->setValue(smoothValue);
    }

    Ogre::Real CameraBehaviorFollow2DComponent::getSmoothValue(void) const
    {
        return smoothValue->getReal();
    }

    void CameraBehaviorFollow2DComponent::setOffsetPosition(const Ogre::Vector3& offsetPosition)
    {
        this->offsetPosition->setValue(offsetPosition);

        // Formerly only the attribute: the running camera got the offset only on its next activation, so Lua could not pan with it.
        FollowCamera2D* followCamera = this->getFollowCamera2D();
        if (nullptr != followCamera)
        {
            followCamera->setOffset(offsetPosition);
        }
    }

    Ogre::Vector3 CameraBehaviorFollow2DComponent::getOffsetPosition(void) const
    {
        return offsetPosition->getVector3();
    }

    void CameraBehaviorFollow2DComponent::setBorderOffset(const Ogre::Vector3& borderOffset)
    {
        Ogre::Vector3 tempBorderOffset = Ogre::Vector3(Ogre::Math::Abs(borderOffset.x), Ogre::Math::Abs(borderOffset.y), Ogre::Math::Abs(borderOffset.z));

        Ogre::Vector3 leftNearBound = Core::getSingletonPtr()->getCurrentSceneBoundLeftNear();
        Ogre::Vector3 rightFarBound = Core::getSingletonPtr()->getCurrentSceneBoundRightFar();

        Ogre::Vector3 border = (leftNearBound + rightFarBound) / 4.0f;

        if (tempBorderOffset.x != 0.0f && tempBorderOffset.x > border.x)
        {
            tempBorderOffset.x = border.x;
        }
        if (tempBorderOffset.z != 0.0f && tempBorderOffset.y > border.y)
        {
            tempBorderOffset.y = border.y;
        }
        if (tempBorderOffset.z != 0.0f && tempBorderOffset.z > border.z)
        {
            tempBorderOffset.z = border.z;
        }

        this->borderOffset->setValue(tempBorderOffset);
    }

    Ogre::Vector3 CameraBehaviorFollow2DComponent::getBorderOffset(void) const
    {
        return this->borderOffset->getVector3();
    }

    // ── Lookahead configuration ──────────────────────────────────────────────────────

    void CameraBehaviorFollow2DComponent::setLookaheadFactor(const Ogre::Vector2& factor)
    {
        this->lookaheadFactor->setValue(factor);
        this->applyTuning();
    }

    Ogre::Vector2 CameraBehaviorFollow2DComponent::getLookaheadFactor(void) const
    {
        return this->lookaheadFactor->getVector2();
    }

    void CameraBehaviorFollow2DComponent::setLookaheadMax(const Ogre::Vector2& maximum)
    {
        this->lookaheadMax->setValue(maximum);
        this->applyTuning();
    }

    Ogre::Vector2 CameraBehaviorFollow2DComponent::getLookaheadMax(void) const
    {
        return this->lookaheadMax->getVector2();
    }

    void CameraBehaviorFollow2DComponent::setLookaheadSmooth(Ogre::Real smooth)
    {
        this->lookaheadSmooth->setValue(Ogre::Math::Clamp(smooth, 0.0f, 3.0f));
        this->applyTuning();
    }

    Ogre::Real CameraBehaviorFollow2DComponent::getLookaheadSmooth(void) const
    {
        return this->lookaheadSmooth->getReal();
    }

    // ── Zoom configuration ───────────────────────────────────────────────────────────

    void CameraBehaviorFollow2DComponent::setZoomBlendTime(Ogre::Real blendTime)
    {
        this->zoomBlendTime->setValue(std::max(0.0f, blendTime));
        this->applyTuning();
    }

    Ogre::Real CameraBehaviorFollow2DComponent::getZoomBlendTime(void) const
    {
        return this->zoomBlendTime->getReal();
    }

    // ── Shake configuration ──────────────────────────────────────────────────────────

    void CameraBehaviorFollow2DComponent::setShakeMaxOffset(const Ogre::Vector2& maxOffset)
    {
        this->shakeMaxOffset->setValue(maxOffset);
        this->applyTuning();
    }

    Ogre::Vector2 CameraBehaviorFollow2DComponent::getShakeMaxOffset(void) const
    {
        return this->shakeMaxOffset->getVector2();
    }

    void CameraBehaviorFollow2DComponent::setShakeFrequency(Ogre::Real frequency)
    {
        this->shakeFrequency->setValue(std::max(0.1f, frequency));
        this->applyTuning();
    }

    Ogre::Real CameraBehaviorFollow2DComponent::getShakeFrequency(void) const
    {
        return this->shakeFrequency->getReal();
    }

    void CameraBehaviorFollow2DComponent::setShakeDecay(Ogre::Real decay)
    {
        this->shakeDecay->setValue(std::max(0.01f, decay));
        this->applyTuning();
    }

    Ogre::Real CameraBehaviorFollow2DComponent::getShakeDecay(void) const
    {
        return this->shakeDecay->getReal();
    }

    // ── Edge orthographic configuration ──────────────────────────────────────────────

    void CameraBehaviorFollow2DComponent::setEdgeOrthographic(bool enabled)
    {
        this->edgeOrthographic->setValue(enabled);
        this->applyTuning();
    }

    bool CameraBehaviorFollow2DComponent::getEdgeOrthographic(void) const
    {
        return this->edgeOrthographic->getBool();
    }

    void CameraBehaviorFollow2DComponent::setEdgeOrthoBlendTime(Ogre::Real blendTime)
    {
        this->edgeOrthoBlendTime->setValue(std::max(0.0f, blendTime));
        this->applyTuning();
    }

    Ogre::Real CameraBehaviorFollow2DComponent::getEdgeOrthoBlendTime(void) const
    {
        return this->edgeOrthoBlendTime->getReal();
    }

    void CameraBehaviorFollow2DComponent::setForcedOrthographic(bool forced)
    {
        this->forcedOrthographic = forced;
        this->applyTuning();
    }

    bool CameraBehaviorFollow2DComponent::getForcedOrthographic(void) const
    {
        return this->forcedOrthographic;
    }

    void CameraBehaviorFollow2DComponent::setBottomHudMargin(Ogre::Real bottomHudMargin)
    {
        this->bottomHudMargin->setValue(std::max(0.0f, bottomHudMargin));
        this->applyTuning();
    }

    Ogre::Real CameraBehaviorFollow2DComponent::getBottomHudMargin(void) const
    {
        return this->bottomHudMargin->getReal();
    }

    // ── Runtime actions, the part game mechanics drive from Lua ──────────────────────

    void CameraBehaviorFollow2DComponent::setZoom(Ogre::Real zoom, Ogre::Real blendTime)
    {
        this->zoomBlendTime->setValue(std::max(0.0f, blendTime));

        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return;
        }

        followCamera->setZoom(zoom, blendTime);
    }

    Ogre::Real CameraBehaviorFollow2DComponent::getZoom(void) const
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return 1.0f;
        }

        return followCamera->getZoom();
    }

    Ogre::Real CameraBehaviorFollow2DComponent::getAppliedZoom(void) const
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return 1.0f;
        }

        return followCamera->getAppliedZoom();
    }

    void CameraBehaviorFollow2DComponent::punchZoom(Ogre::Real amount, Ogre::Real duration)
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return;
        }

        followCamera->punchZoom(amount, duration);
    }

    void CameraBehaviorFollow2DComponent::addShake(Ogre::Real strength)
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return;
        }

        followCamera->addShake(strength);
    }

    Ogre::Real CameraBehaviorFollow2DComponent::getShakeTrauma(void) const
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return 0.0f;
        }

        return followCamera->getShakeTrauma();
    }

    void CameraBehaviorFollow2DComponent::startHitstop(Ogre::Real duration)
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return;
        }

        followCamera->startHitstop(duration);
    }

    void CameraBehaviorFollow2DComponent::setFollowHeld(bool held)
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return;
        }

        followCamera->setFollowHeld(held);
    }

    bool CameraBehaviorFollow2DComponent::isFollowHeld(void) const
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return false;
        }

        return followCamera->isFollowHeld();
    }

    void CameraBehaviorFollow2DComponent::setPlayPlaneZ(Ogre::Real playPlaneZ)
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return;
        }

        followCamera->setPlayPlaneZ(playPlaneZ);
    }

    void CameraBehaviorFollow2DComponent::impact(Ogre::Real strength)
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return;
        }

        const Ogre::Real clampedStrength = Ogre::Math::Clamp(strength, 0.0f, 1.0f);

        // The three effects scaled off ONE number, because that is how they are meant to be
        // used: a hit is a single event, and hand tuning shake, punch and hitstop separately at
        // every call site is how they drift apart until a light hit shakes harder than a heavy
        // one. Call the three individually only when a specific hit needs to break the pattern.
        followCamera->addShake(0.15f + 0.55f * clampedStrength);
        followCamera->punchZoom(-0.04f - 0.06f * clampedStrength, 0.12f + 0.08f * clampedStrength);
        followCamera->startHitstop(0.04f + 0.08f * clampedStrength);
    }

    void CameraBehaviorFollow2DComponent::addCameraZone(const Ogre::String& zoneId, Ogre::Real minimumX, Ogre::Real minimumY, Ogre::Real maximumX, Ogre::Real maximumY, Ogre::Real zoom)
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return;
        }

        followCamera->addCameraZone(zoneId, Ogre::Vector2(minimumX, minimumY), Ogre::Vector2(maximumX, maximumY), zoom);
    }

    void CameraBehaviorFollow2DComponent::removeCameraZone(const Ogre::String& zoneId)
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return;
        }

        followCamera->removeCameraZone(zoneId);
    }

    void CameraBehaviorFollow2DComponent::clearCameraZones(void)
    {
        FollowCamera2D* followCamera = this->getFollowCamera2D();

        if (nullptr == followCamera)
        {
            return;
        }

        followCamera->clearCameraZones();
    }

    // Lua registration part

    CameraBehaviorFollow2DComponent* getCameraBehaviorFollow2DComponent(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<CameraBehaviorFollow2DComponent>(gameObject->getComponentWithOccurrence<CameraBehaviorFollow2DComponent>(occurrenceIndex)).get();
    }

    CameraBehaviorFollow2DComponent* getCameraBehaviorFollow2DComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CameraBehaviorFollow2DComponent>(gameObject->getComponent<CameraBehaviorFollow2DComponent>()).get();
    }

    CameraBehaviorFollow2DComponent* getCameraBehaviorFollow2DComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CameraBehaviorFollow2DComponent>(gameObject->getComponentFromName<CameraBehaviorFollow2DComponent>(name)).get();
    }

    void CameraBehaviorFollow2DComponent::createStaticApiForLua(lua_State* lua, class_<GameObject>& gameObjectClass, class_<GameObjectController>& gameObjectControllerClass)
    {
        // Attention: CameraBehaviorFollow2DComponent's REAL C++ parent is CameraBehaviorComponent, NOT
        // CameraBehaviorBaseComponent (see CameraBehaviorComponents.h - CameraBehaviorBaseComponent
        // is its SIBLING, both derive from CameraBehaviorComponent directly). The luabind
        // inheritance declared here has to match that real relationship: declaring this against
        // CameraBehaviorBaseComponent would falsely claim CameraBehaviorFollow2DComponent inherits its
        // moveSpeed/rotationSpeed/smoothValue - methods CameraBehaviorFollow2DComponent never actually has,
        // and worse, "Rotation Speed" / "Smooth Value" collide by NAME with CameraBehaviorFollow2DComponent's
        // own, separate XML properties, which corrupts scene loading if the two ever share an
        // init()/actualizeValue() call chain. Calling CameraBehaviorComponent::createStaticApiForLua()
        // explicitly here, instead of relying on registry order, guards against "you cannot derive
        // from an unregistered type" regardless of what order getRegisteredComponentNames() returns
        // classes in (that call is itself idempotent per lua_State, see its own guard).
        CameraBehaviorComponent::createStaticApiForLua(lua, gameObjectClass, gameObjectControllerClass);

        // Every runtime entry point below takes plain numbers and strings, never a Vector2. The
        // zone bounds and the shake amplitudes are the only vector-shaped values here, and
        // passing them as four and two scalars keeps this whole API usable from Lua without
        // depending on which Ogre math types happen to be registered in a given build.
        module(lua)[class_<CameraBehaviorFollow2DComponent, CameraBehaviorComponent>("CameraBehaviorFollow2DComponent")
                .def("setSmoothValue", &CameraBehaviorFollow2DComponent::setSmoothValue)
                .def("getSmoothValue", &CameraBehaviorFollow2DComponent::getSmoothValue)
                .def("setOffsetPosition", &CameraBehaviorFollow2DComponent::setOffsetPosition)
                .def("getOffsetPosition", &CameraBehaviorFollow2DComponent::getOffsetPosition)

                // ── Zoom and camera zones ─────────────────────────────────────
                .def("setZoom", &CameraBehaviorFollow2DComponent::setZoom)
                .def("getZoom", &CameraBehaviorFollow2DComponent::getZoom)
                .def("getAppliedZoom", &CameraBehaviorFollow2DComponent::getAppliedZoom)
                .def("addCameraZone", &CameraBehaviorFollow2DComponent::addCameraZone)
                .def("removeCameraZone", &CameraBehaviorFollow2DComponent::removeCameraZone)
                .def("clearCameraZones", &CameraBehaviorFollow2DComponent::clearCameraZones)

                // ── Impact ────────────────────────────────────────────────────
                .def("impact", &CameraBehaviorFollow2DComponent::impact)
                .def("punchZoom", &CameraBehaviorFollow2DComponent::punchZoom)
                .def("addShake", &CameraBehaviorFollow2DComponent::addShake)
                .def("getShakeTrauma", &CameraBehaviorFollow2DComponent::getShakeTrauma)
                .def("startHitstop", &CameraBehaviorFollow2DComponent::startHitstop)
                .def("setFollowHeld", &CameraBehaviorFollow2DComponent::setFollowHeld)
                .def("isFollowHeld", &CameraBehaviorFollow2DComponent::isFollowHeld)
                .def("setPlayPlaneZ", &CameraBehaviorFollow2DComponent::setPlayPlaneZ)

                // ── Lookahead ─────────────────────────────────────────────────
                .def("setLookaheadSmooth", &CameraBehaviorFollow2DComponent::setLookaheadSmooth)
                .def("getLookaheadSmooth", &CameraBehaviorFollow2DComponent::getLookaheadSmooth)

                // ── Edge orthographic ─────────────────────────────────────────
                .def("setEdgeOrthographic", &CameraBehaviorFollow2DComponent::setEdgeOrthographic)
                .def("getEdgeOrthographic", &CameraBehaviorFollow2DComponent::getEdgeOrthographic)
                .def("setEdgeOrthoBlendTime", &CameraBehaviorFollow2DComponent::setEdgeOrthoBlendTime)
                .def("getEdgeOrthoBlendTime", &CameraBehaviorFollow2DComponent::getEdgeOrthoBlendTime)
                .def("setForcedOrthographic", &CameraBehaviorFollow2DComponent::setForcedOrthographic)
                .def("getForcedOrthographic", &CameraBehaviorFollow2DComponent::getForcedOrthographic)
                .def("setBottomHudMargin", &CameraBehaviorFollow2DComponent::setBottomHudMargin)
                .def("getBottomHudMargin", &CameraBehaviorFollow2DComponent::getBottomHudMargin)];

        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "class inherits CameraBehaviorComponent", CameraBehaviorFollow2DComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void setSmoothValue(float smoothValue)",
            "Sets the camera value for more smooth transform. Note: Setting to 0, camera transform is not smooth, setting to 1 would be to smooth and lag behind, a good value is 0.1");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "float getSmoothValue()", "Gets the camera value for more smooth transform.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void setOffsetPosition(Vector3 offsetPosition)", "Sets the camera offset position, it should be away from the game object.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "Vector3 getOffsetPosition()", "Gets the offset position, the camera is away from the game object.");

        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void setZoom(float zoom, float blendTime)",
            "Sets the framing. 1.0 is the authored one, below 1 moves closer, above 1 pulls back. Implemented by scaling the distance to the play plane, not the field of view, so the perspective never breathes. blendTime in seconds, 0 snaps.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "float getZoom()", "Gets the scripted zoom, without the camera zone and the punch folded in.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "float getAppliedZoom()", "Gets the zoom actually in effect this frame: scripted zoom times the zone the player stands in times the current punch.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void addCameraZone(String zoneId, float minimumX, float minimumY, float maximumX, float maximumY, float zoom)",
            "Adds or retunes a rectangular zone in the play plane that imposes its own zoom while the player is inside it: narrow corridors below 1, halls above 1. The zone zoom multiplies the scripted zoom. Adding the same id again replaces that "
            "zone.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void removeCameraZone(String zoneId)", "Removes one camera zone by id.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void clearCameraZones()", "Removes every camera zone, e.g. when unloading a room set.");

        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void impact(float strength)",
            "One call for a hit, strength 0 to 1: scales shake, punch zoom and hitstop together off that single number. Prefer this over the three separate calls - tuning them per call site is how a light hit ends up shaking harder than a heavy "
            "one.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void addShake(float strength)",
            "Adds shake trauma, which decays on its own. Accumulates and is applied squared, so several hits in a row build into a real jolt. 0.15 light, 0.35 solid, 0.7 explosion.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "float getShakeTrauma()", "Current shake trauma, 0 to 1. Useful to avoid stacking a second effect on top of a shake that is already at full strength.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void punchZoom(float amount, float duration)",
            "A short self-decaying zoom kick. amount is relative: -0.08 snaps 8 percent closer, which is the usual direction for a hit. duration 0.12 to 0.2 reads as an impact, longer reads as a zoom.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void startHitstop(float duration)",
            "Freezes the camera follow for a moment while the shake and the punch keep running - the world stops, the lens does not. 0.05 to 0.12 seconds. This freezes the camera only; freezing the simulation is the game logic's job.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void setFollowHeld(bool held)",
            "Holds the camera where it is until released (no follow), shake and zoom keep running. Released, it glides to the player. E.g. while a scripted walk leaves the play plane. A new scene releases it.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "bool isFollowHeld()", "Whether the camera is held by setFollowHeld.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void setPlayPlaneZ(float z)",
            "Sets the z of the play plane (walking line), the camera keeps its distance to it. Normally captured from the player in the first frame - set it when the player is elsewhere in z at that moment.");

        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void setLookaheadSmooth(float smooth)",
            "Low pass factor for the lookahead, 0 to 1. Separate from the camera's own smooth value on purpose: a lead that snaps reads as a twitch on every direction tap.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "float getLookaheadSmooth()", "Gets the lookahead low pass factor.");

        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void setEdgeOrthographic(bool enabled)",
            "Morphs towards an orthographic projection while the camera is clamped at a horizontal bound and the player walks further out, so a wall in front of the play plane cannot swallow him. Off by default: going orthographic collapses the "
            "parallax between depth layers, so background and foreground bands visibly slide during the blend.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "bool getEdgeOrthographic()", "Whether the orthographic edge morph is enabled.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void setEdgeOrthoBlendTime(float blendTime)",
            "Seconds the orthographic morph takes each way. 0 restores the old hard switch, which is where the pop came from.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "float getEdgeOrthoBlendTime()", "Gets the orthographic morph blend time.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void setForcedOrthographic(bool forced)",
            "Orthographic everywhere, not only at the edges (e.g. the player switches to 2D for precise jumps). Blends in and out over the edge blend time. Works also when the edge morph is off. Runtime only, not saved.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "bool getForcedOrthographic()", "Whether the orthographic projection is forced everywhere.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "void setBottomHudMargin(float bottomHudMargin)",
            "Sets the meters the camera may go below the lower scene bound, so the floor hidden behind a HUD at the bottom of the screen becomes visible. Only the lower clamp moves. 0 = off.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorFollow2DComponent", "float getBottomHudMargin()", "Gets the bottom HUD margin in meters.");

        gameObjectClass.def("getCameraBehaviorFollow2DComponentFromName", &getCameraBehaviorFollow2DComponentFromName);
        gameObjectClass.def("getCameraBehaviorFollow2DComponent", (CameraBehaviorFollow2DComponent * (*)(GameObject*)) & getCameraBehaviorFollow2DComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorFollow2DComponent getCameraBehaviorFollow2DComponent()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorFollow2DComponent getCameraBehaviorFollow2DComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castCameraBehaviorFollow2DComponent", &GameObjectController::cast<CameraBehaviorFollow2DComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CameraBehaviorFollow2DComponent castCameraBehaviorFollow2DComponent(CameraBehaviorFollow2DComponent other)",
            "Casts an incoming type from function for lua auto completion.");
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    CameraBehaviorZoomComponent::CameraBehaviorZoomComponent() :
        CameraBehaviorComponent(),
        category(new Variant(CameraBehaviorZoomComponent::AttrCategory(), Ogre::String("All"), this->attributes)),
        smoothValue(new Variant(CameraBehaviorZoomComponent::AttrSmoothValue(), 0.6f, this->attributes)),
        growMultiplicator(new Variant(CameraBehaviorZoomComponent::AttrGrowMultiplicator(), 2.0f, this->attributes))
    {
        this->growMultiplicator->setDescription("Sets a grow multiplicator how fast the orthogonal camera window size will increase, so that the game objects remain in view."
                                                "Play with this value, because it also depends e.g. how fast your game objects are moving.");
    }

    CameraBehaviorZoomComponent::~CameraBehaviorZoomComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CameraBehaviorZoomComponent] Destructor camera behavior zoom component for game object: " + this->gameObjectPtr->getName());
    }

    bool CameraBehaviorZoomComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CameraBehaviorComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Category")
        {
            this->category->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SmoothValue")
        {
            this->smoothValue->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.1f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "GrowMultiplicator")
        {
            this->growMultiplicator->setValue(XMLConverter::getAttribReal(propertyElement, "data", 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        return success;
    }

    GameObjectCompPtr CameraBehaviorZoomComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CameraBehaviorZoomCompPtr clonedCompPtr(boost::make_shared<CameraBehaviorZoomComponent>());

        // Do not clone activated, since its no visible and switched manually in game object controller
        // clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setCategory(this->category->getString());
        clonedCompPtr->setSmoothValue(this->smoothValue->getReal());
        clonedCompPtr->setGrowMultiplicator(this->growMultiplicator->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCameraGameObjectId(this->cameraGameObjectId->getULong());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool CameraBehaviorZoomComponent::canStaticAddComponent(GameObject* gameObject)
    {
        if (gameObject->getComponentCount<CameraBehaviorZoomComponent>() < 2)
        {
            return true;
        }
        return false;
    }

    bool CameraBehaviorZoomComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CameraBehaviorZoomComponent] Init camera behavior zoom component for game object: " + this->gameObjectPtr->getName());

        return CameraBehaviorComponent::postInit();
    }

    bool CameraBehaviorZoomComponent::connect(void)
    {
        bool success = CameraBehaviorComponent::connect();

        return success;
    }

    bool CameraBehaviorZoomComponent::disconnect(void)
    {
        return CameraBehaviorComponent::disconnect();
    }

    void CameraBehaviorZoomComponent::actualizeValue(Variant* attribute)
    {
        CameraBehaviorComponent::actualizeValue(attribute);

        if (CameraBehaviorZoomComponent::AttrCategory() == attribute->getName())
        {
            this->setCategory(attribute->getString());
        }
        else if (CameraBehaviorZoomComponent::AttrSmoothValue() == attribute->getName())
        {
            this->setSmoothValue(attribute->getReal());
        }
        else if (CameraBehaviorZoomComponent::AttrGrowMultiplicator() == attribute->getName())
        {
            this->setGrowMultiplicator(attribute->getReal());
        }
    }

    void CameraBehaviorZoomComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CameraBehaviorComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Category"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->category->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SmoothValue"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->smoothValue->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "GrowMultiplicator"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->growMultiplicator->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    void CameraBehaviorZoomComponent::setActivated(bool activated)
    {
        if (true == activated && nullptr == this->baseCamera)
        {
            this->acquireActiveCamera();

            this->baseCamera = new ZoomCamera(AppStateManager::getSingletonPtr()->getCameraManager()->getCameraBehaviorId(), Ogre::Vector3::ZERO, this->smoothValue->getReal());
        }
        CameraBehaviorComponent::setActivated(activated);

        if (nullptr != this->baseCamera)
        {
            static_cast<ZoomCamera*>(this->baseCamera)->setCategory(this->category->getString());
            static_cast<ZoomCamera*>(this->baseCamera)->setGrowMultiplicator(this->growMultiplicator->getReal());
        }

        if (true == activated)
        {
            if (nullptr != this->physicsActiveComponent)
            {
                this->baseCamera->setPhysicsBody(this->physicsActiveComponent->getBody());
            }

            Ogre::Real smoothValue = this->smoothValue->getReal();
            if (0.0f == smoothValue)
            {
                smoothValue = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->activeCamera)->getSmoothValue();
            }
            this->baseCamera->setSmoothValue(smoothValue);
        }
    }

    Ogre::String CameraBehaviorZoomComponent::getClassName(void) const
    {
        return "CameraBehaviorZoomComponent";
    }

    Ogre::String CameraBehaviorZoomComponent::getParentClassName(void) const
    {
        return "CameraBehaviorComponent";
    }

    void CameraBehaviorZoomComponent::setCategory(const Ogre::String& category)
    {
        this->category->setValue(category);

        if (nullptr != this->baseCamera)
        {
            static_cast<ZoomCamera*>(this->baseCamera)->setGrowMultiplicator(this->growMultiplicator->getReal());
        }
    }

    Ogre::String CameraBehaviorZoomComponent::getCategory(void) const
    {
        return this->category->getString();
    }

    void CameraBehaviorZoomComponent::setSmoothValue(Ogre::Real smoothValue)
    {
        this->smoothValue->setValue(smoothValue);
    }

    Ogre::Real CameraBehaviorZoomComponent::getSmoothValue(void) const
    {
        return smoothValue->getReal();
    }

    void CameraBehaviorZoomComponent::setGrowMultiplicator(Ogre::Real growMultiplicator)
    {
        if (growMultiplicator < 0.0f)
        {
            growMultiplicator = 1.0f;
        }
        else if (growMultiplicator > 5.0f)
        {
            growMultiplicator = 5.0f;
        }

        this->growMultiplicator->setValue(growMultiplicator);

        if (nullptr != this->baseCamera)
        {
            static_cast<ZoomCamera*>(this->baseCamera)->setGrowMultiplicator(this->growMultiplicator->getReal());
        }
    }

    Ogre::Real CameraBehaviorZoomComponent::getGrowMultiplicator(void) const
    {
        return this->growMultiplicator->getReal();
    }

    // Lua registration part

    CameraBehaviorZoomComponent* getCameraBehaviorZoomComponent(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<CameraBehaviorZoomComponent>(gameObject->getComponentWithOccurrence<CameraBehaviorZoomComponent>(occurrenceIndex)).get();
    }

    CameraBehaviorZoomComponent* getCameraBehaviorZoomComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CameraBehaviorZoomComponent>(gameObject->getComponent<CameraBehaviorZoomComponent>()).get();
    }

    CameraBehaviorZoomComponent* getCameraBehaviorZoomComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CameraBehaviorZoomComponent>(gameObject->getComponentFromName<CameraBehaviorZoomComponent>(name)).get();
    }

    void CameraBehaviorZoomComponent::createStaticApiForLua(lua_State* lua, class_<GameObject>& gameObjectClass, class_<GameObjectController>& gameObjectControllerClass)
    {
        // Attention: CameraBehaviorZoomComponent's REAL C++ parent is CameraBehaviorComponent, NOT
        // CameraBehaviorBaseComponent (see CameraBehaviorComponents.h - CameraBehaviorBaseComponent
        // is its SIBLING, both derive from CameraBehaviorComponent directly). The luabind
        // inheritance declared here has to match that real relationship: declaring this against
        // CameraBehaviorBaseComponent would falsely claim CameraBehaviorZoomComponent inherits its
        // moveSpeed/rotationSpeed/smoothValue - methods CameraBehaviorZoomComponent never actually has,
        // and worse, "Rotation Speed" / "Smooth Value" collide by NAME with CameraBehaviorZoomComponent's
        // own, separate XML properties, which corrupts scene loading if the two ever share an
        // init()/actualizeValue() call chain. Calling CameraBehaviorComponent::createStaticApiForLua()
        // explicitly here, instead of relying on registry order, guards against "you cannot derive
        // from an unregistered type" regardless of what order getRegisteredComponentNames() returns
        // classes in (that call is itself idempotent per lua_State, see its own guard).
        CameraBehaviorComponent::createStaticApiForLua(lua, gameObjectClass, gameObjectControllerClass);

        module(lua)[class_<CameraBehaviorZoomComponent, CameraBehaviorComponent>("CameraBehaviorZoomComponent")
                .def("setCategory", &CameraBehaviorZoomComponent::setCategory)
                .def("getCategory", &CameraBehaviorZoomComponent::getCategory)
                .def("setSmoothValue", &CameraBehaviorZoomComponent::setSmoothValue)
                .def("getSmoothValue", &CameraBehaviorZoomComponent::getSmoothValue)
                .def("setGrowMultiplicator", &CameraBehaviorZoomComponent::setGrowMultiplicator)
                .def("getGrowMultiplicator", &CameraBehaviorZoomComponent::getGrowMultiplicator)];

        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorZoomComponent", "class inherits CameraBehaviorComponent", CameraBehaviorZoomComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorZoomComponent", "void setCategory(string category)",
            "Sets the category, for which the bounds are calculated and the zoom adapted, so that all GameObjects of this category are visible.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorZoomComponent", "string getCategory()", "Gets the category, for which the bounds are calculated and the zoom adapted, so that all GameObjects of this category are visible.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorZoomComponent", "void setSmoothValue(float smoothValue)",
            "Sets the camera value for more smooth transform. Note: Setting to 0, camera transform is not smooth, setting to 1 would be to smooth and lag behind, a good value is 0.1");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorZoomComponent", "float getSmoothValue()", "Gets the camera value for more smooth transform.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorZoomComponent", "void setGrowMultiplicator(float growMultiplicator)",
            "Sets a grow multiplicator how fast the orthogonal camera window size will increase, so that the game objects remain in view."
            "Play with this value, because it also depends e.g. how fast your game objects are moving.");
        LuaScriptApi::getInstance()->addClassToCollection("CameraBehaviorZoomComponent", "float getGrowMultiplicator()",
            "Gets a grow multiplicator how fast the orthogonal camera window size will increase, so that the game objects remain in view."
            "Play with this value, because it also depends e.g. how fast your game objects are moving.");

        gameObjectClass.def("getCameraBehaviorZoomComponentFromName", &getCameraBehaviorZoomComponentFromName);
        gameObjectClass.def("getCameraBehaviorZoomComponent", (CameraBehaviorZoomComponent * (*)(GameObject*)) & getCameraBehaviorZoomComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorZoomComponent getCameraBehaviorZoomComponent()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CameraBehaviorZoomComponent getCameraBehaviorZoomComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castCameraBehaviorZoomComponent", &GameObjectController::cast<CameraBehaviorZoomComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CameraBehaviorZoomComponent castCameraBehaviorZoomComponent(CameraBehaviorZoomComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

}; // namespace end