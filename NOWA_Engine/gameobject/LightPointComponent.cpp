#include "NOWAPrecompiled.h"
#include "NOWAPrecompiled.h"
#include "LightPointComponent.h"
#include "GameObjectController.h"
#include "utilities/XMLConverter.h"

namespace NOWA
{
	using namespace rapidxml;
	using namespace luabind;

	LightPointComponent::LightPointComponent()
		: GameObjectComponent(),
		light(nullptr),
		dummyItem(nullptr),
		diffuseColor(new Variant(LightPointComponent::AttrDiffuseColor(), Ogre::Vector3::UNIT_SCALE, this->attributes)),
		specularColor(new Variant(LightPointComponent::AttrSpecularColor(), Ogre::Vector3::UNIT_SCALE, this->attributes)),
		powerScale(new Variant(LightPointComponent::AttrPowerScale(), 3.14159f, this->attributes)),
		attenuationMode(new Variant(LightPointComponent::AttrAttenuationMode(), { Ogre::String("Radius"), Ogre::String("Range") }, this->attributes)),
		attenuationRange(new Variant(LightPointComponent::AttrAttenuationRange(), 23.0f, this->attributes)),
		attenuationConstant(new Variant(LightPointComponent::AttrAttenuationConstant(), 0.5f, this->attributes)),
		attenuationLinear(new Variant(LightPointComponent::AttrAttenuationLinear(), 0.0f, this->attributes)),
		attenuationQuadratic(new Variant(LightPointComponent::AttrAttenuationQuadratic(), 0.5f, this->attributes)),
		attenuationRadius(new Variant(LightPointComponent::AttrAttenuationRadius(), 10.0f, this->attributes)),
		attenuationLumThreshold(new Variant(LightPointComponent::AttrAttenuationLumThreshold(), 0.00192f, this->attributes)),
		castShadows(new Variant(LightPointComponent::AttrCastShadows(), true, this->attributes)),
		showDummyEntity(new Variant(LightPointComponent::AttrShowDummyItem(), false, this->attributes)),
		flickerStrength(new Variant(LightPointComponent::AttrFlickerStrength(), 0.0f, this->attributes)),
		flickerSpeed(new Variant(LightPointComponent::AttrFlickerSpeed(), 10.0f, this->attributes)),
		flickerTime(0.0f),
		flickerPhase(0.0f),
		currentPowerScale(3.14159f),
		flickerRunning(false)
	{
		this->diffuseColor->addUserData(GameObject::AttrActionColorDialog());
		this->specularColor->addUserData(GameObject::AttrActionColorDialog());
		this->attenuationMode->addUserData(GameObject::AttrActionNeedRefresh());
		this->attenuationRadius->setVisible(false);
		this->attenuationLumThreshold->setVisible(false);

		this->flickerStrength->setConstraints(0.0f, 1.0f);
		this->flickerSpeed->setConstraints(0.1f, 50.0f);
		this->flickerStrength->setDescription("How strong the light flickers like a torch or a fire. 0 = no flicker, 0.3 = torch, 1 = wild fire. Only while simulating.");
		this->flickerSpeed->setDescription("How fast the light flickers. E.g. 6 calm candle, 10 torch, 16 nervous fire.");
	}

	LightPointComponent::~LightPointComponent()
	{
		Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[LightPointComponent] Destructor light point component for game object: " + this->gameObjectPtr->getName());

		// The flicker closure holds the light pointer: removed before the light is destroyed. The removal is processed on the render
		// thread before the closures run, so the closure never sees the destroyed light.
		if (true == this->flickerRunning)
		{
			NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->getFlickerClosureId());
			this->flickerRunning = false;
		}

		if (nullptr != this->light)
		{
			NOWA::GraphicsModule::RenderCommand renderCommand = [this]
            {
                this->gameObjectPtr->getSceneNode()->detachObject(this->light);
                this->gameObjectPtr->getSceneManager()->destroyMovableObject(this->light);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::~LightPointComponent");

			this->light = nullptr;
			this->dummyItem = nullptr;
		}
	}

	bool LightPointComponent::init(rapidxml::xml_node<>*& propertyElement)
	{
		GameObjectComponent::init(propertyElement);

		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Diffuse")
		{
			this->diffuseColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3::UNIT_SCALE));
			propertyElement = propertyElement->next_sibling("property");
		}
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Specular")
		{
			this->specularColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3::UNIT_SCALE));
			propertyElement = propertyElement->next_sibling("property");
		}
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PowerScale")
		{
			this->powerScale->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
			propertyElement = propertyElement->next_sibling("property");
		}
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AttenuationMode")
		{
			this->attenuationMode->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
			propertyElement = propertyElement->next_sibling("property");
		}
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AttenuationRange")
		{
			this->attenuationRange->setValue(XMLConverter::getAttribReal(propertyElement, "data", 23.0f));
			propertyElement = propertyElement->next_sibling("property");
		}
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AttenuationConstant")
		{
			this->attenuationConstant->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
			propertyElement = propertyElement->next_sibling("property");
		}
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AttenuationLinear")
		{
			this->attenuationLinear->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
			propertyElement = propertyElement->next_sibling("property");
		}
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AttenuationQuadratic")
		{
			this->attenuationQuadratic->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
			propertyElement = propertyElement->next_sibling("property");
		}
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AttenuationRadius")
		{
			this->attenuationRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
			propertyElement = propertyElement->next_sibling("property");
		}
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AttenuationLumThreshold")
		{
			this->attenuationLumThreshold->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
			propertyElement = propertyElement->next_sibling("property");
		}
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CastShadows")
		{
			this->castShadows->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
			propertyElement = propertyElement->next_sibling("property");
		}
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShowDummyEntity")
		{
			this->showDummyEntity->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
			propertyElement = propertyElement->next_sibling("property");
		}
		// Optional, older scenes do not have them.
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FlickerStrength")
		{
			this->flickerStrength->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
			propertyElement = propertyElement->next_sibling("property");
		}
		if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FlickerSpeed")
		{
			this->flickerSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 10.0f));
			propertyElement = propertyElement->next_sibling("property");
		}
		this->currentPowerScale = this->powerScale->getReal();
		return true;
	}

	GameObjectCompPtr LightPointComponent::clone(GameObjectPtr clonedGameObjectPtr)
	{
		LightPointCompPtr clonedCompPtr(boost::make_shared<LightPointComponent>());

		
		clonedCompPtr->setDiffuseColor(this->diffuseColor->getVector3());
		clonedCompPtr->setSpecularColor(this->specularColor->getVector3());
		clonedCompPtr->setPowerScale(this->powerScale->getReal());
		clonedCompPtr->setAttenuationRange(this->attenuationRange->getReal());
		clonedCompPtr->setAttenuationConstant(this->attenuationConstant->getReal());
		clonedCompPtr->setAttenuationLinear(this->attenuationLinear->getReal());
		clonedCompPtr->setAttenuationQuadratic(this->attenuationQuadratic->getReal());
		clonedCompPtr->setAttenuationRadius(this->attenuationRadius->getReal());
		clonedCompPtr->setAttenuationLumThreshold(this->attenuationLumThreshold->getReal());
		clonedCompPtr->setCastShadows(this->castShadows->getBool());
		clonedCompPtr->setShowDummyEntity(this->showDummyEntity->getBool());
		clonedCompPtr->setFlickerStrength(this->flickerStrength->getReal());
		clonedCompPtr->setFlickerSpeed(this->flickerSpeed->getReal());

		clonedGameObjectPtr->addComponent(clonedCompPtr);
		clonedCompPtr->setOwner(clonedGameObjectPtr);

		GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
		return clonedCompPtr;
	}

	bool LightPointComponent::postInit(void)
	{
		Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[LightPointComponent] Init light point component for game object: " + this->gameObjectPtr->getName());

		this->gameObjectPtr->setDynamic(true);
		this->gameObjectPtr->getAttribute(GameObject::AttrDynamic())->setVisible(false);

		this->createLight();

		// Every light gets its own flicker rhythm, derived from the game object id, so torches next to each other do not flicker in sync.
		this->flickerPhase = static_cast<Ogre::Real>(this->gameObjectPtr->getId() % 1000u) * 0.0371f;
		this->currentPowerScale = this->powerScale->getReal();
		return true;
	}

	bool LightPointComponent::connect(void)
	{
		if (nullptr != this->dummyItem)
		{
			bool visible = this->showDummyEntity->getBool() && this->gameObjectPtr->isVisible();
			NOWA::GraphicsModule::RenderCommand renderCommand = [this, visible]
            {
                this->dummyItem->setVisible(visible);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::connect setVisible");
		}

		return true;
	}

	bool LightPointComponent::disconnect(void)
	{
		this->stopFlicker();

		if (nullptr != this->dummyItem)
		{
			bool visible = this->gameObjectPtr->isVisible();
			NOWA::GraphicsModule::RenderCommand renderCommand = [this, visible]
            {
                this->dummyItem->setVisible(visible);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::disconnect setVisible");
		}

		return true;
	}

	void LightPointComponent::update(Ogre::Real dt, bool notSimulating)
	{
		const Ogre::Real strength = this->flickerStrength->getReal();
		if (true == notSimulating || strength <= 0.0f || nullptr == this->light)
		{
			if (true == this->flickerRunning)
			{
				this->stopFlicker();
			}
			this->currentPowerScale = this->powerScale->getReal();
			return;
		}
		
		this->flickerTime += dt;
		// Keeps the sine arguments precise, the wrap is not visible.
		if (this->flickerTime > 3600.0f)
		{
			this->flickerTime -= 3600.0f;
		}

		// Three sines with odd frequency ratios never repeat visibly: a slow breathing, a medium flicker and a fast crackle.
		const Ogre::Real t = this->flickerTime * this->flickerSpeed->getReal() + this->flickerPhase;
		const Ogre::Real wave = 0.55f * Ogre::Math::Sin(t) + 0.30f * Ogre::Math::Sin(t * 2.37f + this->flickerPhase * 1.7f) + 0.15f * Ogre::Math::Sin(t * 5.13f + this->flickerPhase * 2.9f);
		this->currentPowerScale = std::max(0.0f, this->powerScale->getReal() * (1.0f + strength * wave));

		// Non blocking: a tracked closure sets the power on the render thread (setPowerScale would wait for the render thread every frame).
		Ogre::Light* ogreLight = this->light;
		const Ogre::Real power = this->currentPowerScale;
		auto closureFunction = [ogreLight, power](Ogre::Real /*renderDt*/)
		{
			ogreLight->setPowerScale(power);
		};
		NOWA::GraphicsModule::getInstance()->updateTrackedClosure(this->getFlickerClosureId(), closureFunction, false);
		this->flickerRunning = true;
	}

	void LightPointComponent::stopFlicker(void)
	{
		this->currentPowerScale = this->powerScale->getReal();
		if (false == this->flickerRunning)
		{
			return;
		}

		this->flickerRunning = false;
		NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->getFlickerClosureId());

		if (nullptr != this->light)
		{
			const Ogre::Real power = this->powerScale->getReal();
			NOWA::GraphicsModule::RenderCommand renderCommand = [this, power]
			{
				this->light->setPowerScale(power);
			};
			NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::stopFlicker");
		}
	}

	Ogre::String LightPointComponent::getFlickerClosureId(void) const
	{
		return "LightPointComponent::flicker_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
	}

	void LightPointComponent::createLight(void)
	{
		if (nullptr == this->light)
		{
			NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->light = this->gameObjectPtr->getSceneManager()->createLight();

                this->light->setType(Ogre::Light::LightTypes::LT_POINT);
                this->light->setCastShadows(true);
                this->light->setDiffuseColour(this->diffuseColor->getVector3().x, this->diffuseColor->getVector3().y, this->diffuseColor->getVector3().z);
                this->light->setSpecularColour(this->specularColor->getVector3().x, this->specularColor->getVector3().y, this->specularColor->getVector3().z);
                this->light->setPowerScale(this->powerScale->getReal());
                if ("Range" == this->attenuationMode->getListSelectedValue())
                {
                    this->light->setAttenuation(this->attenuationRange->getReal(), this->attenuationConstant->getReal(), this->attenuationLinear->getReal(), this->attenuationQuadratic->getReal());
                }
                else
                {
                    this->light->setAttenuationBasedOnRadius(this->attenuationRadius->getReal(), this->attenuationLumThreshold->getReal());
                }
                this->light->setCastShadows(this->castShadows->getBool());

                this->gameObjectPtr->getSceneNode()->attachObject(light);

                this->dummyItem = this->gameObjectPtr->getMovableObject<Ogre::Item>();
                if (this->dummyItem != nullptr)
                {
                    this->dummyItem->setName("DummyItem");
                    this->dummyItem->setCastShadows(false);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::createLight");
		}
	}

	void LightPointComponent::actualizeValue(Variant* attribute)
	{
		GameObjectComponent::actualizeValue(attribute);

		if (LightPointComponent::AttrDiffuseColor() == attribute->getName())
		{
			this->setDiffuseColor(attribute->getVector3());
		}
		else if (LightPointComponent::AttrSpecularColor() == attribute->getName())
		{
			this->setSpecularColor(attribute->getVector3());
		}
		else if (LightPointComponent::AttrPowerScale() == attribute->getName())
		{
			this->setPowerScale(attribute->getReal());
		}
		else if (LightPointComponent::AttrAttenuationMode() == attribute->getName())
		{
			this->setAttenuationMode(attribute->getListSelectedValue());
		}
		else if (LightPointComponent::AttrAttenuationRange() == attribute->getName())
		{
			this->setAttenuationRange(attribute->getReal());
		}
		else if (LightPointComponent::AttrAttenuationConstant() == attribute->getName())
		{
			this->setAttenuationConstant(attribute->getReal());
		}
		else if (LightPointComponent::AttrAttenuationLinear() == attribute->getName())
		{
			this->setAttenuationLinear(attribute->getReal());
		}
		else if (LightPointComponent::AttrAttenuationQuadratic() == attribute->getName())
		{
			this->setAttenuationQuadratic(attribute->getReal());
		}
		else if (LightPointComponent::AttrAttenuationRadius() == attribute->getName())
		{
			this->setAttenuationRadius(attribute->getReal());
		}
		else if (LightPointComponent::AttrAttenuationLumThreshold() == attribute->getName())
		{
			this->setAttenuationLumThreshold(attribute->getReal());
		}
		else if (LightPointComponent::AttrCastShadows() == attribute->getName())
		{
			this->setCastShadows(attribute->getBool());
		}
		else if (LightPointComponent::AttrFlickerStrength() == attribute->getName())
		{
			this->setFlickerStrength(attribute->getReal());
		}
		else if (LightPointComponent::AttrFlickerSpeed() == attribute->getName())
		{
			this->setFlickerSpeed(attribute->getReal());
		}
	}

	void LightPointComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
		propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "Diffuse"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->diffuseColor->getVector3())));
		propertiesXML->append_node(propertyXML);

		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "Specular"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->specularColor->getVector3())));
		propertiesXML->append_node(propertyXML);

		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "PowerScale"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->powerScale->getReal())));
		propertiesXML->append_node(propertyXML);
		
		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "AttenuationMode"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->attenuationMode->getListSelectedValue())));
		propertiesXML->append_node(propertyXML);

		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "AttenuationRange"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->attenuationRange->getReal())));
		propertiesXML->append_node(propertyXML);

		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "AttenuationConstant"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->attenuationConstant->getReal())));
		propertiesXML->append_node(propertyXML);

		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "AttenuationLinear"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->attenuationLinear->getReal())));
		propertiesXML->append_node(propertyXML);

		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "AttenuationQuadratic"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->attenuationQuadratic->getReal())));
		propertiesXML->append_node(propertyXML);
		
		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "AttenuationRadius"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->attenuationRadius->getReal())));
		propertiesXML->append_node(propertyXML);
		
		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "AttenuationLumThreshold"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->attenuationLumThreshold->getReal())));
		propertiesXML->append_node(propertyXML);
		
		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "CastShadows"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->castShadows->getBool())));
		propertiesXML->append_node(propertyXML);

		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "ShowDummyEntity"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->showDummyEntity->getBool())));
		propertiesXML->append_node(propertyXML);

		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "FlickerStrength"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->flickerStrength->getReal())));
		propertiesXML->append_node(propertyXML);

		propertyXML = doc.allocate_node(node_element, "property");
		propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
		propertyXML->append_attribute(doc.allocate_attribute("name", "FlickerSpeed"));
		propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->flickerSpeed->getReal())));
		propertiesXML->append_node(propertyXML);
	}

	void LightPointComponent::setActivated(bool activated)
	{
		if (nullptr != this->light)
		{
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, activated]
            {
                this->gameObjectPtr->setVisible(activated);
                this->light->setVisible(activated);
                this->dummyItem = this->gameObjectPtr->getMovableObject<Ogre::Item>();
                if (this->dummyItem != nullptr)
                {
                    bool dummyVisible = this->showDummyEntity->getBool() && this->gameObjectPtr->isVisible();
                    this->dummyItem->setVisible(dummyVisible);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightSpotComponent::setActivated");
		}
	}

	bool LightPointComponent::isActivated(void) const
	{
		if (nullptr != this->light)
		{
			return this->light->isVisible();
		}
		return false;
	}

	Ogre::String LightPointComponent::getClassName(void) const
	{
		return "LightPointComponent";
	}

	Ogre::String LightPointComponent::getParentClassName(void) const
	{
		return "GameObjectComponent";
	}

	void LightPointComponent::setDiffuseColor(const Ogre::Vector3& diffuseColor)
	{
		this->diffuseColor->setValue(diffuseColor);
		if (nullptr != this->light)
		{
			NOWA::GraphicsModule::RenderCommand renderCommand = [this, diffuseColor]
            {
                this->light->setDiffuseColour(diffuseColor.x, diffuseColor.y, diffuseColor.z);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::setDiffuseColor");
		}
	}

	Ogre::Vector3 LightPointComponent::getDiffuseColor(void) const
	{
		return this->diffuseColor->getVector3();
	}

	void LightPointComponent::setSpecularColor(const Ogre::Vector3& specularColor)
	{
		this->specularColor->setValue(specularColor);
		if (nullptr != this->light)
		{
			NOWA::GraphicsModule::RenderCommand renderCommand = [this, specularColor]
            {
                this->light->setSpecularColour(specularColor.x, specularColor.y, specularColor.z);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::setSpecularColor");
		}
	}

	Ogre::Vector3 LightPointComponent::getSpecularColor(void) const
	{
		return this->specularColor->getVector3();
	}

	void LightPointComponent::setPowerScale(Ogre::Real powerScale)
	{
		this->powerScale->setValue(powerScale);
		this->currentPowerScale = powerScale;
		if (nullptr != this->light)
		{
			NOWA::GraphicsModule::RenderCommand renderCommand = [this, powerScale]
            {
                this->light->setPowerScale(powerScale);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::setPowerScale");
		}
	}

	Ogre::Real LightPointComponent::getPowerScale(void) const
	{
		return this->powerScale->getReal();
	}

	Ogre::Real LightPointComponent::getCurrentPowerScale(void) const
	{
		return this->currentPowerScale;
	}

	void LightPointComponent::setFlickerStrength(Ogre::Real flickerStrength)
	{
		this->flickerStrength->setValue(std::max(0.0f, std::min(1.0f, flickerStrength)));
	}

	Ogre::Real LightPointComponent::getFlickerStrength(void) const
	{
		return this->flickerStrength->getReal();
	}

	void LightPointComponent::setFlickerSpeed(Ogre::Real flickerSpeed)
	{
		this->flickerSpeed->setValue(std::max(0.1f, flickerSpeed));
	}

	Ogre::Real LightPointComponent::getFlickerSpeed(void) const
	{
		return this->flickerSpeed->getReal();
	}
	
	void LightPointComponent::setAttenuationMode(const Ogre::String& attenuationMode)
	{
		this->attenuationMode->setListSelectedValue(attenuationMode);
		
		if ("Range" == attenuationMode)
		{
			this->attenuationRange->setVisible(true);
			this->attenuationConstant->setVisible(true);
			this->attenuationLinear->setVisible(true);
			this->attenuationQuadratic->setVisible(true);
			this->attenuationRadius->setVisible(false);
			this->attenuationLumThreshold->setVisible(false);
			if (nullptr != this->light)
			{
				NOWA::GraphicsModule::RenderCommand renderCommand = [this]
                {
                    this->light->setAttenuation(this->attenuationRange->getReal(), this->attenuationConstant->getReal(), this->attenuationLinear->getReal(), this->attenuationQuadratic->getReal());
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::setAttenuationMode1");
			}
		}
		else
		{
			this->attenuationRange->setVisible(false);
			this->attenuationConstant->setVisible(false);
			this->attenuationLinear->setVisible(false);
			this->attenuationQuadratic->setVisible(false);
			this->attenuationRadius->setVisible(true);
			this->attenuationLumThreshold->setVisible(true);
			if (nullptr != this->light)
			{
				NOWA::GraphicsModule::RenderCommand renderCommand = [this]
                {
                    this->light->setAttenuationBasedOnRadius(this->attenuationRadius->getReal(), this->attenuationLumThreshold->getReal());
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::setAttenuationMode2");
			}
		}
	}

	Ogre::String LightPointComponent::getAttenuationMode(void) const
	{
		return this->attenuationMode->getListSelectedValue();
	}

	void LightPointComponent::setAttenuationRange(Ogre::Real attenuationRange)
	{
		this->attenuationRange->setValue(attenuationRange);
		if (nullptr != this->light)
		{
			NOWA::GraphicsModule::RenderCommand renderCommand = [this]
            {
                this->light->setAttenuation(this->attenuationRange->getReal(), this->attenuationConstant->getReal(), this->attenuationLinear->getReal(), this->attenuationQuadratic->getReal());
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::setAttenuationRange");
		}
	}

	Ogre::Real LightPointComponent::getAttenuationRange(void) const
	{
		return this->attenuationRange->getReal();
	}

	void LightPointComponent::setAttenuationConstant(Ogre::Real attenuationConstant)
	{
		this->attenuationConstant->setValue(attenuationConstant);
		if (nullptr != this->light)
		{
			NOWA::GraphicsModule::RenderCommand renderCommand = [this]
            {
                this->light->setAttenuation(this->attenuationRange->getReal(), this->attenuationConstant->getReal(), this->attenuationLinear->getReal(), this->attenuationQuadratic->getReal());
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::setAttenuationConstant");
		}
	}

	Ogre::Real LightPointComponent::getAttenuationConstant(void) const
	{
		return this->attenuationConstant->getReal();
	}

	void LightPointComponent::setAttenuationLinear(Ogre::Real attenuationLinear)
	{
		this->attenuationLinear->setValue(attenuationLinear);
		if (nullptr != this->light)
		{
			NOWA::GraphicsModule::RenderCommand renderCommand = [this]
            {
                this->light->setAttenuation(this->attenuationRange->getReal(), this->attenuationConstant->getReal(), this->attenuationLinear->getReal(), this->attenuationQuadratic->getReal());
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::setAttenuationLinear");
		}
	}

	Ogre::Real LightPointComponent::getAttenuationLinear(void) const
	{
		return this->attenuationLinear->getReal();
	}

	void LightPointComponent::setAttenuationQuadratic(Ogre::Real attenuationQuadratic)
	{
		this->attenuationQuadratic->setValue(attenuationQuadratic);
		if (nullptr != this->light)
		{
			NOWA::GraphicsModule::RenderCommand renderCommand = [this]
            {
                this->light->setAttenuation(this->attenuationRange->getReal(), this->attenuationConstant->getReal(), this->attenuationLinear->getReal(), this->attenuationQuadratic->getReal());
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::setAttenuationQuadratic");
		}
	}

	Ogre::Real LightPointComponent::getAttenuationQuadratic(void) const
	{
		return this->attenuationQuadratic->getReal();
	}
	
	void LightPointComponent::setAttenuationRadius(Ogre::Real attenuationRadius)
	{
		this->attenuationRadius->setValue(attenuationRadius);
		if (nullptr != this->light)
		{
			NOWA::GraphicsModule::RenderCommand renderCommand = [this]
            {
                this->light->setAttenuationBasedOnRadius(this->attenuationRadius->getReal(), this->attenuationLumThreshold->getReal());
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::setAttenuationRadius");
		}
	}

	Ogre::Real LightPointComponent::getAttenuationRadius(void) const
	{
		return this->attenuationRadius->getReal();
	}
	
	void LightPointComponent::setAttenuationLumThreshold(Ogre::Real attenuationLumThreshold)
	{
		this->attenuationLumThreshold->setValue(attenuationLumThreshold);
		if (nullptr != this->light)
		{
			NOWA::GraphicsModule::RenderCommand renderCommand = [this]
            {
                this->light->setAttenuationBasedOnRadius(this->attenuationRadius->getReal(), this->attenuationLumThreshold->getReal());
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::setAttenuationLumThreshold");
		}
	}

	Ogre::Real LightPointComponent::getAttenuationLumThreshold(void) const
	{
		return this->attenuationRadius->getReal();
	}

	void LightPointComponent::setCastShadows(bool castShadows)
	{
		this->castShadows->setValue(castShadows);
		if (nullptr != this->light)
		{
			NOWA::GraphicsModule::RenderCommand renderCommand = [this]
            {
                this->light->setCastShadows(this->castShadows->getBool());
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "LightPointComponent::setCastShadows");
		}
	}

	bool LightPointComponent::getCastShadows(void) const
	{
		return this->castShadows->getBool();
	}

	void LightPointComponent::setShowDummyEntity(bool showDummyEntity)
	{
		this->showDummyEntity->setValue(showDummyEntity);
	}

	bool LightPointComponent::getShowDummyEntity(void) const
	{
		return 	this->showDummyEntity->getBool();
	}

	Ogre::Light* LightPointComponent::getOgreLight(void) const
	{
		return this->light;
	}

}; // namespace end