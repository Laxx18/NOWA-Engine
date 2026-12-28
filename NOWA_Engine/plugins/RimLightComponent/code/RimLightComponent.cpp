#include "NOWAPrecompiled.h"
#include "RimLightComponent.h"
#include "utilities/XMLConverter.h"
#include "modules/LuaScriptApi.h"
#include "main/EventManager.h"
#include "main/AppStateManager.h"
#include "gameobject/GameObjectFactory.h"

#include "OgreAbiUtils.h"

namespace NOWA
{
	using namespace rapidxml;
	using namespace luabind;

	RimLightComponent::RimLightComponent()
		: GameObjectComponent(),
		name("RimLightComponent"),
		activated(new Variant(RimLightComponent::AttrActivated(), true, this->attributes)),

	{
		this->activated->setDescription("Description.");
	}

	RimLightComponent::~RimLightComponent(void)
	{
		
	}

	const Ogre::String& RimLightComponent::getName() const
	{
		return this->name;
	}

	void RimLightComponent::install(const Ogre::NameValuePairList* options)
	{
		GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<RimLightComponent>(RimLightComponent::getStaticClassId(), RimLightComponent::getStaticClassName());
	}
	
	void RimLightComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
	{
		outAbiCookie = Ogre::generateAbiCookie();
	}

	bool RimLightComponent::init(rapidxml::xml_node<>*& propertyElement)
	{
		GameObjectComponent::init(propertyElement);

		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
		{
			this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
			propertyElement = propertyElement->next_sibling("property");
		}
		/*if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShortTimeActivation")
		{
			this->shortTimeActivation->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
			propertyElement = propertyElement->next_sibling("property");
		}*/
		
		return true;
	}

	GameObjectCompPtr RimLightComponent::clone(GameObjectPtr clonedGameObjectPtr)
	{
		RimLightComponentPtr clonedCompPtr(boost::make_shared<RimLightComponent>());

		clonedCompPtr->setActivated(this->activated->getBool());
		

		clonedGameObjectPtr->addComponent(clonedCompPtr);
		clonedCompPtr->setOwner(clonedGameObjectPtr);

		GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
		return clonedCompPtr;
	}

	bool RimLightComponent::postInit(void)
	{
		Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[RimLightComponent] Init component for game object: " + this->gameObjectPtr->getName());

		return true;
	}

	bool RimLightComponent::connect(void)
	{
		GameObjectComponent::connect();
		
		// Hello World test :)
		auto physicsActiveCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsActiveComponent>());
		if (nullptr != physicsActiveCompPtr)
		{
			physicsActiveCompPtr->applyRequiredForceForVelocity(Ogre::Vector3(0.0f, 10.0f, 0.0f));
		}
		else
		{
			this->gameObjectPtr->getSceneNode()->translate(Ogre::Vector3(0.0f, 10.0f, 0.0f));
		}
		
		
		return true;
	}

	bool RimLightComponent::disconnect(void)
	{
		GameObjectComponent::disconnect();
		return true;
	}

	bool RimLightComponent::onCloned(void)
	{
		
		return true;
	}

	void RimLightComponent::onRemoveComponent(void)
	{
		GameObjectComponent::onRemoveComponent();
	}
	
	void RimLightComponent::onOtherComponentRemoved(unsigned int index)
	{
		
	}
	
	void RimLightComponent::onOtherComponentAdded(unsigned int index)
	{
		
	}
	
	void RimLightComponent::update(Ogre::Real dt, bool notSimulating)
	{
		if (false == notSimulating)
		{
			// Do something
		}
	}

	void RimLightComponent::actualizeValue(Variant* attribute)
	{
		GameObjectComponent::actualizeValue(attribute);

		if (RimLightComponent::AttrActivated() == attribute->getName())
		{
			this->setActivated(attribute->getBool());
		}
		/*else if(RimLightComponent::AttrShortTimeActivation() == attribute->getName())
		{
			this->setShortTimeActivation(attribute->getBool());
		}*/
	}

	void RimLightComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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

		/*propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "ShortTimeActivation"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shortTimeActivation->getBool())));
		propertiesXML->append_node(propertyXML);*/
	}

	Ogre::String RimLightComponent::getClassName(void) const
	{
		return "RimLightComponent";
	}

	Ogre::String RimLightComponent::getParentClassName(void) const
	{
		return "GameObjectComponent";
	}

	void RimLightComponent::setActivated(bool activated)
	{
		this->activated->setValue(activated);
	}

	bool RimLightComponent::isActivated(void) const
	{
		return this->activated->getBool();
	}

	// Lua registration part

	RimLightComponent* getRimLightComponent(GameObject* gameObject, unsigned int occurrenceIndex)
	{
		return makeStrongPtr<RimLightComponent>(gameObject->getComponentWithOccurrence<RimLightComponent>(occurrenceIndex)).get();
	}

	RimLightComponent* getRimLightComponent(GameObject* gameObject)
	{
		return makeStrongPtr<RimLightComponent>(gameObject->getComponent<RimLightComponent>()).get();
	}

	RimLightComponent* getRimLightComponentFromName(GameObject* gameObject, const Ogre::String& name)
	{
		return makeStrongPtr<RimLightComponent>(gameObject->getComponentFromName<RimLightComponent>(name)).get();
	}

	void RimLightComponent::createStaticApiForLua(lua_State* lua, class_<GameObject>& gameObjectClass, class_<GameObjectController>& gameObjectControllerClass)
	{
		module(lua)
		[
			class_<RimLightComponent, GameObjectComponent>("RimLightComponent")
			.def("setActivated", &RimLightComponent::setActivated)
			.def("isActivated", &RimLightComponent::isActivated)
		];

		LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "class inherits GameObjectComponent", RimLightComponent::getStaticInfoText());
		LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "void setActivated(bool activated)", "Sets whether this component should be activated or not.");
		LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "bool isActivated()", "Gets whether this component is activated.");
		LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "GameObject getOwner()", "Gets the owner game object.");

		gameObjectClass.def("getRimLightComponentFromName", &getRimLightComponentFromName);
		gameObjectClass.def("getRimLightComponent", (RimLightComponent * (*)(GameObject*)) & getRimLightComponent);
		// If its desired to create several of this components for one game object
		gameObjectClass.def("getRimLightComponentFromIndex", (RimLightComponent * (*)(GameObject*, unsigned int)) & getRimLightComponent);

		LuaScriptApi::getInstance()->addClassToCollection("GameObject", "RimLightComponent getRimLightComponentFromIndex(unsigned int occurrenceIndex)", "Gets the component by the given occurence index, since a game object may this component maybe several times.");
		LuaScriptApi::getInstance()->addClassToCollection("GameObject", "RimLightComponent getRimLightComponent()", "Gets the component. This can be used if the game object this component just once.");
		LuaScriptApi::getInstance()->addClassToCollection("GameObject", "RimLightComponent getRimLightComponentFromName(String name)", "Gets the component from name.");

		gameObjectControllerClass.def("castRimLightComponent", &GameObjectController::cast<RimLightComponent>);
		LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "RimLightComponent castRimLightComponent(RimLightComponent other)", "Casts an incoming type from function for lua auto completion.");
	}

	bool RimLightComponent::canStaticAddComponent(GameObject* gameObject)
	{
		// Can only be added once
		if (gameObject->getComponentCount<RimLightComponent>() < 2)
		{
			return true;
		}
	}

}; //namespace end