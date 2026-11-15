#include "NOWAPrecompiled.h"
#include "RideSliderComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/JointComponents.h"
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
        // Max. height of the feet above the slider, that counts as standing on it.
        const Ogre::Real STAND_HEIGHT = 0.3f;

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
        rideState(RideState::HOME),
        armed(true),
        offTimer(0.0f),
        farEnd(0.0f),
        outboundRate(1.0f),
        homePosition(Ogre::Vector3::ZERO),
        pinDirection(Ogre::Vector3::UNIT_X)
    {
        this->activated->setDescription("Whether the slider reacts on the player. Deactivated, it stays where it is.");
        this->playerId->setDescription("Id of the player game object (needs a PlayerControllerJumpNRunComponent). The slider starts, when he stands on it.");
        this->returnDelay->setDescription("Seconds the player must be off the slider at its far end, until it drives back home.");
        this->returnRate->setDescription("Speed (m/s) of the way back home without the player. The way out uses the 'Linear Rate' of the JointSliderActuatorComponent.");
        this->group->setDescription("Sliders with the same group (e.g. 'Level20') never start, while another one of the group carries the player or waits at its far end. "
                                    "Empty = no group, the slider always starts.");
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
        this->offTimer = 0.0f;

        // The scene is loaded with the slider at home, so this is the actuator position 0
        this->homePosition = this->gameObjectPtr->getPosition();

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

        std::vector<RideSliderComponent*>& connectedSliders = getConnectedSliders();
        if (connectedSliders.end() == std::find(connectedSliders.begin(), connectedSliders.end(), this))
        {
            connectedSliders.push_back(this);
        }
        return true;
    }

    bool RideSliderComponent::disconnect(void)
    {
        removeConnectedSlider(this);

        // The joint is created again on the next connect, but the attributes of the joint must be left as they were in the scene
        JointSliderActuatorComponent* sliderJoint = this->getSliderJoint();
        if (nullptr != sliderJoint && RideState::HOME != this->rideState)
        {
            sliderJoint->setLinearRate(this->outboundRate);
            sliderJoint->setTargetPosition(0.0f);
        }

        this->rideState = RideState::HOME;
        this->armed = true;
        this->offTimer = 0.0f;
        return true;
    }

    bool RideSliderComponent::onCloned(void)
    {
        // The player is usually not cloned with the slider, so its id stays.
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
        return heightAboveGround <= STAND_HEIGHT;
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
        sliderJoint->setLinearRate(this->outboundRate);
        sliderJoint->setTargetPosition(this->farEnd);
    }

    void RideSliderComponent::startReturn(JointSliderActuatorComponent* sliderJoint)
    {
        this->rideState = RideState::RETURN;
        sliderJoint->setLinearRate(this->returnRate->getReal());
        sliderJoint->setTargetPosition(0.0f);
    }

    void RideSliderComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || false == this->activated->getBool())
        {
            return;
        }

        JointSliderActuatorComponent* sliderJoint = this->getSliderJoint();
        if (nullptr == sliderJoint)
        {
            return;
        }

        const bool playerOn = this->isPlayerOn();

        switch (this->rideState)
        {
        case RideState::HOME:
        {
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
            if (Ogre::Math::Abs(this->getActuatorPosition() - this->farEnd) <= ARRIVE_TOLERANCE)
            {
                this->rideState = RideState::AWAY;
                this->offTimer = 0.0f;
            }
            break;
        }
        case RideState::AWAY:
        {
            if (true == playerOn)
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
            if (Ogre::Math::Abs(this->getActuatorPosition()) <= ARRIVE_TOLERANCE)
            {
                this->rideState = RideState::HOME;
                // The player jumped on it during the way back: he must step off once, before it starts again
                this->armed = false == playerOn;
                sliderJoint->setLinearRate(this->outboundRate);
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
        auto sliderJointCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<JointSliderActuatorComponent>());
        return nullptr != sliderJointCompPtr;
    }

}; // namespace end
