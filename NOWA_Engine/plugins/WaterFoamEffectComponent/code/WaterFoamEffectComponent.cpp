#include "NOWAPrecompiled.h"
#include "WaterFoamEffectComponent.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/OceanComponent.h"
#include "main/AppStateManager.h"
#include "main/EventManager.h"
#include "modules/LuaScriptApi.h"
#include "modules/ParticleFxModule.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    WaterFoamEffectComponent::WaterFoamEffectComponent() :
        GameObjectComponent(),
        name("WaterFoamEffectComponent"),
        oceanComponent(nullptr),
        postInitDone(false),
        effectActive(false),
        oceanId(new Variant(WaterFoamEffectComponent::AttrOceanId(), static_cast<unsigned long>(0), this->attributes, true)),
        particleTemplateName(new Variant(WaterFoamEffectComponent::AttrParticleTemplateName(), Ogre::String("wake"), this->attributes)),
        particleScale(new Variant(WaterFoamEffectComponent::AttrParticleScale(), 0.05f, this->attributes)),
        playTimeMs(new Variant(WaterFoamEffectComponent::AttrPlayTimeMs(), 0.0f, this->attributes)),
        waterContactHeight(new Variant(WaterFoamEffectComponent::AttrWaterContactHeight(), 1.5f, this->attributes)),
        surfaceOffset(new Variant(WaterFoamEffectComponent::AttrSurfaceOffset(), 0.02f, this->attributes)),
        particleOffset(new Variant(WaterFoamEffectComponent::AttrParticleOffset(), Ogre::Vector3(0.0f, 0.0f, 0.0f), this->attributes)),
        waterCategory(new Variant(WaterFoamEffectComponent::AttrWaterCategory(), Ogre::String("WaterSurface"), this->attributes)),
        onlyWhenMoving(new Variant(WaterFoamEffectComponent::AttrOnlyWhenMoving(), true, this->attributes)),
        minMoveSpeed(new Variant(WaterFoamEffectComponent::AttrMinMoveSpeed(), 0.5f, this->attributes)),
        lingerTime(new Variant(WaterFoamEffectComponent::AttrLingerTime(), 0.3f, this->attributes)),
        inWater(false),
        currentWaterY(0.0f),
        lastPosition(Ogre::Vector3::ZERO),
        hasLastPosition(false),
        lingerTimer(0.0f)
    {
        this->oceanId->setDescription("Id of the GameObject that owns the OceanComponent. What it does: links this effect to a specific ocean. Why: lets the player component query ocean level and decide when to play foam.");
        this->particleTemplateName->setDescription("ParticleUniverse system template name (e.g. 'wake'). What it does: selects which ParticleUniverse script is instantiated. Why: keeps the component reusable for different wake/foam styles.");

        this->particleScale->setConstraints(0.001f, 5.0f);
        this->particleScale->setDescription("Uniform particle system scale. What it does: scales the full wake/foam effect. Why: lets you match effect size to your character/world scale.");

        this->playTimeMs->setConstraints(0.0f, 600000.0f);
        this->playTimeMs->setDescription("How long the particle plays after start(milliseconds). 0 = continuous. What it does: defines whether the system auto-stops or runs until you leave the water. Why: wake/foam usually should run continuously "
                                         "while swimming.");

        this->waterContactHeight->setConstraints(0.0f, 10.0f);
        this->waterContactHeight->setDescription("Activation height above the ocean surface. What it does: effect is active when playerY <= waterY + this value. Why: player origin is often above feet; this makes the wake trigger feel correct.");

        this->surfaceOffset->setConstraints(-1.0f, 1.0f);
        this->surfaceOffset->setDescription("Vertical offset applied to place the effect on the surface. What it does: effectY = waterY + surfaceOffset. Why: small positive offset avoids z-fighting and makes foam sit on top of water.");

        this->particleOffset
            ->setDescription("Local/world offset added to the owner position before snapping to the water surface. What it does: shifts the wake forward/back or to the feet. Why: lets you place the foam exactly where the body meets the water.");

        this->waterCategory->setDescription("Category of the game objects that are water (e.g. a plane or a water volume box). The top of their bounding box is the water surface, "
                                            "their x/z extent the water area. Works together with or without an ocean. Empty = only the ocean.");

        this->onlyWhenMoving->setDescription("If set, the foam is only there while the owner moves through the water (splashing). Else as long as the owner touches the water.");

        this->minMoveSpeed->setConstraints(0.0f, 100.0f);
        this->minMoveSpeed->setDescription("Horizontal speed (units per second) from which on the owner counts as moving. Only used with 'Only When Moving'.");

        this->lingerTime->setConstraints(0.0f, 10.0f);
        this->lingerTime->setDescription("Seconds the foam stays after the owner stopped moving. Avoids flickering when walking slowly or turning. Only used with 'Only When Moving'.");
    }

    WaterFoamEffectComponent::~WaterFoamEffectComponent()
    {
    }

    void WaterFoamEffectComponent::initialise()
    {
    }

    const Ogre::String& WaterFoamEffectComponent::getName() const
    {
        return this->name;
    }

    void WaterFoamEffectComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<WaterFoamEffectComponent>(WaterFoamEffectComponent::getStaticClassId(), WaterFoamEffectComponent::getStaticClassName());
    }

    void WaterFoamEffectComponent::shutdown()
    {
        // Do nothing here
    }

    void WaterFoamEffectComponent::uninstall()
    {
        // Do nothing here
    }

    void WaterFoamEffectComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool WaterFoamEffectComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OceanId")
        {
            this->oceanId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ParticleTemplateName")
        {
            this->particleTemplateName->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ParticleScale")
        {
            this->particleScale->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.05f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PlayTimeMs")
        {
            this->playTimeMs->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WaterContactHeight")
        {
            this->waterContactHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SurfaceOffset")
        {
            this->surfaceOffset->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.02f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ParticleOffset")
        {
            this->particleOffset->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3::ZERO));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WaterCategory")
        {
            this->waterCategory->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OnlyWhenMoving")
        {
            this->onlyWhenMoving->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MinMoveSpeed")
        {
            this->minMoveSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LingerTime")
        {
            this->lingerTime->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.3f));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr WaterFoamEffectComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        WaterFoamEffectCompPtr clonedCompPtr(boost::make_shared<WaterFoamEffectComponent>());

        clonedCompPtr->setOceanId(this->oceanId->getULong());
        clonedCompPtr->setParticleTemplateName(this->particleTemplateName->getString());
        clonedCompPtr->setParticleScale(this->particleScale->getReal());
        clonedCompPtr->setPlayTimeMs(this->playTimeMs->getReal());
        clonedCompPtr->setWaterContactHeight(this->waterContactHeight->getReal());
        clonedCompPtr->setSurfaceOffset(this->surfaceOffset->getReal());
        clonedCompPtr->setParticleOffset(this->particleOffset->getVector3());
        clonedCompPtr->setWaterCategory(this->waterCategory->getString());
        clonedCompPtr->setOnlyWhenMoving(this->onlyWhenMoving->getBool());
        clonedCompPtr->setMinMoveSpeed(this->minMoveSpeed->getReal());
        clonedCompPtr->setLingerTime(this->lingerTime->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool WaterFoamEffectComponent::onCloned(void)
    {
        // Remap ocean id if the ocean got cloned too (same pattern as TagChildNodeComponent)
        GameObjectPtr oceanGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getClonedGameObjectFromPriorId(this->oceanId->getULong());
        if (nullptr != oceanGo)
        {
            this->setOceanId(oceanGo->getId());
        }
        else
        {
            this->setOceanId(0);
        }

        return true;
    }

    bool WaterFoamEffectComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WaterFoamEffectComponent] Init for game object: " + this->gameObjectPtr->getName());

        this->postInitDone = true;
        this->resolveOceanComponent();
        return true;
    }

    bool WaterFoamEffectComponent::connect(void)
    {
        // All game objects exist now, the water ones are collected once.
        this->resolveWaterGameObjects();
        this->inWater = false;
        this->hasLastPosition = false;
        this->lingerTimer = 0.0f;
        return true;
    }

    bool WaterFoamEffectComponent::disconnect(void)
    {
        this->stopEffect();
        this->waterGameObjectIds.clear();
        this->inWater = false;
        this->hasLastPosition = false;
        this->lingerTimer = 0.0f;
        return true;
    }

    void WaterFoamEffectComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WaterFoamEffectComponent] Destructor for game object: " + this->gameObjectPtr->getName());

        this->stopEffect();
        this->oceanComponent = nullptr;
    }

    void WaterFoamEffectComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (false == this->postInitDone)
        {
            return;
        }

        if (0 != this->oceanId->getULong() && nullptr == this->oceanComponent)
        {
            this->resolveOceanComponent();
        }

        const Ogre::Vector3 playerPos = this->gameObjectPtr->getPosition();

        Ogre::Real waterY = 0.0f;
        this->inWater = this->findWaterSurface(playerPos, waterY);
        if (true == this->inWater)
        {
            this->currentWaterY = waterY;
        }

        // Splashing: only while the owner moves through the water. The linger time keeps the foam a little after stopping,
        // so walking slowly or turning around does not switch it on and off every frame.
        bool wantsEffect = this->inWater;
        if (true == this->inWater && true == this->onlyWhenMoving->getBool())
        {
            bool isMoving = false;
            if (true == this->hasLastPosition && dt > 0.0f)
            {
                Ogre::Vector3 delta = playerPos - this->lastPosition;
                delta.y = 0.0f;
                isMoving = (delta.length() / dt) >= this->minMoveSpeed->getReal();
            }

            if (true == isMoving)
            {
                this->lingerTimer = this->lingerTime->getReal();
            }
            else if (this->lingerTimer > 0.0f)
            {
                this->lingerTimer -= dt;
            }

            wantsEffect = (true == isMoving || this->lingerTimer > 0.0f);
        }
        else if (false == this->inWater)
        {
            this->lingerTimer = 0.0f;
        }

        this->lastPosition = playerPos;
        this->hasLastPosition = true;

        if (true == wantsEffect && false == this->effectActive)
        {
            this->startEffect();
        }
        else if (false == wantsEffect && true == this->effectActive)
        {
            this->stopEffect();
        }

        if (true == this->effectActive)
        {
            this->updateEffectTransform();
        }
    }

    void WaterFoamEffectComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (WaterFoamEffectComponent::AttrOceanId() == attribute->getName())
        {
            this->setOceanId(attribute->getULong());
        }
        else if (WaterFoamEffectComponent::AttrParticleTemplateName() == attribute->getName())
        {
            this->setParticleTemplateName(attribute->getString());
        }
        else if (WaterFoamEffectComponent::AttrParticleScale() == attribute->getName())
        {
            this->setParticleScale(attribute->getReal());
        }
        else if (WaterFoamEffectComponent::AttrPlayTimeMs() == attribute->getName())
        {
            this->setPlayTimeMs(attribute->getReal());
        }
        else if (WaterFoamEffectComponent::AttrWaterContactHeight() == attribute->getName())
        {
            this->setWaterContactHeight(attribute->getReal());
        }
        else if (WaterFoamEffectComponent::AttrSurfaceOffset() == attribute->getName())
        {
            this->setSurfaceOffset(attribute->getReal());
        }
        else if (WaterFoamEffectComponent::AttrParticleOffset() == attribute->getName())
        {
            this->setParticleOffset(attribute->getVector3());
        }
        else if (WaterFoamEffectComponent::AttrWaterCategory() == attribute->getName())
        {
            this->setWaterCategory(attribute->getString());
        }
        else if (WaterFoamEffectComponent::AttrOnlyWhenMoving() == attribute->getName())
        {
            this->setOnlyWhenMoving(attribute->getBool());
        }
        else if (WaterFoamEffectComponent::AttrMinMoveSpeed() == attribute->getName())
        {
            this->setMinMoveSpeed(attribute->getReal());
        }
        else if (WaterFoamEffectComponent::AttrLingerTime() == attribute->getName())
        {
            this->setLingerTime(attribute->getReal());
        }
    }

    void WaterFoamEffectComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OceanId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->oceanId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ParticleTemplateName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->particleTemplateName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ParticleScale"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->particleScale->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "PlayTimeMs"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->playTimeMs->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WaterContactHeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waterContactHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SurfaceOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfaceOffset->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ParticleOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->particleOffset->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WaterCategory"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waterCategory->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OnlyWhenMoving"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->onlyWhenMoving->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MinMoveSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->minMoveSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LingerTime"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lingerTime->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String WaterFoamEffectComponent::getClassName(void) const
    {
        return "WaterFoamEffectComponent";
    }

    Ogre::String WaterFoamEffectComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void WaterFoamEffectComponent::setOceanId(unsigned long oceanId)
    {
        this->oceanId->setValue(oceanId);
        this->oceanComponent = nullptr;

        if (true == this->effectActive)
        {
            this->stopEffect();
        }

        this->resolveOceanComponent();
    }

    unsigned long WaterFoamEffectComponent::getOceanId(void) const
    {
        return this->oceanId->getULong();
    }

    void WaterFoamEffectComponent::setParticleTemplateName(const Ogre::String& templateName)
    {
        this->particleTemplateName->setValue(templateName);

        if (true == this->effectActive)
        {
            this->stopEffect();
            this->startEffect();
        }
    }

    Ogre::String WaterFoamEffectComponent::getParticleTemplateName(void) const
    {
        return this->particleTemplateName->getString();
    }

    void WaterFoamEffectComponent::setParticleScale(Ogre::Real scale)
    {
        if (scale < Ogre::Real(0.0f))
        {
            scale = Ogre::Real(0.0f);
        }

        this->particleScale->setValue(scale);
    }

    Ogre::Real WaterFoamEffectComponent::getParticleScale(void) const
    {
        return this->particleScale->getReal();
    }

    void WaterFoamEffectComponent::setPlayTimeMs(Ogre::Real playTimeMs)
    {
        if (playTimeMs < Ogre::Real(0.0f))
        {
            playTimeMs = Ogre::Real(0.0f);
        }

        this->playTimeMs->setValue(playTimeMs);

        // Only affects newly created systems
    }

    Ogre::Real WaterFoamEffectComponent::getPlayTimeMs(void) const
    {
        return this->playTimeMs->getReal();
    }

    void WaterFoamEffectComponent::setWaterContactHeight(Ogre::Real waterContactHeight)
    {
        if (waterContactHeight < Ogre::Real(0.0f))
        {
            waterContactHeight = Ogre::Real(0.0f);
        }

        this->waterContactHeight->setValue(waterContactHeight);
    }

    Ogre::Real WaterFoamEffectComponent::getWaterContactHeight(void) const
    {
        return this->waterContactHeight->getReal();
    }

    void WaterFoamEffectComponent::setSurfaceOffset(Ogre::Real surfaceOffset)
    {
        this->surfaceOffset->setValue(surfaceOffset);
    }

    Ogre::Real WaterFoamEffectComponent::getSurfaceOffset(void) const
    {
        return this->surfaceOffset->getReal();
    }

    void WaterFoamEffectComponent::setParticleOffset(const Ogre::Vector3& offset)
    {
        this->particleOffset->setValue(offset);
    }

    Ogre::Vector3 WaterFoamEffectComponent::getParticleOffset(void) const
    {
        return this->particleOffset->getVector3();
    }

    void WaterFoamEffectComponent::setWaterCategory(const Ogre::String& waterCategory)
    {
        this->waterCategory->setValue(waterCategory);
        if (true == this->bConnected)
        {
            this->resolveWaterGameObjects();
        }
    }

    Ogre::String WaterFoamEffectComponent::getWaterCategory(void) const
    {
        return this->waterCategory->getString();
    }

    void WaterFoamEffectComponent::setOnlyWhenMoving(bool onlyWhenMoving)
    {
        this->onlyWhenMoving->setValue(onlyWhenMoving);
    }

    bool WaterFoamEffectComponent::getOnlyWhenMoving(void) const
    {
        return this->onlyWhenMoving->getBool();
    }

    void WaterFoamEffectComponent::setMinMoveSpeed(Ogre::Real minMoveSpeed)
    {
        if (minMoveSpeed < 0.0f)
        {
            minMoveSpeed = 0.0f;
        }
        this->minMoveSpeed->setValue(minMoveSpeed);
    }

    Ogre::Real WaterFoamEffectComponent::getMinMoveSpeed(void) const
    {
        return this->minMoveSpeed->getReal();
    }

    void WaterFoamEffectComponent::setLingerTime(Ogre::Real lingerTime)
    {
        if (lingerTime < 0.0f)
        {
            lingerTime = 0.0f;
        }
        this->lingerTime->setValue(lingerTime);
    }

    Ogre::Real WaterFoamEffectComponent::getLingerTime(void) const
    {
        return this->lingerTime->getReal();
    }

    bool WaterFoamEffectComponent::isInWater(void) const
    {
        return this->inWater;
    }

    void WaterFoamEffectComponent::resolveWaterGameObjects(void)
    {
        this->waterGameObjectIds.clear();

        const Ogre::String category = this->waterCategory->getString();
        if (true == category.empty())
        {
            return;
        }

        const std::vector<GameObjectPtr> waterGameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromCategory(category);
        for (const GameObjectPtr& waterGameObject : waterGameObjects)
        {
            // The owner itself is never water, even if it has that category by accident.
            if (nullptr != waterGameObject && waterGameObject.get() != this->gameObjectPtr.get())
            {
                this->waterGameObjectIds.emplace_back(waterGameObject->getId());
            }
        }
    }

    bool WaterFoamEffectComponent::findWaterSurface(const Ogre::Vector3& position, Ogre::Real& waterY) const
    {
        const Ogre::Real contactHeight = this->waterContactHeight->getReal();

        // The ocean: an endless surface at the height of its center.
        if (nullptr != this->oceanComponent)
        {
            const Ogre::Real oceanY = this->oceanComponent->getOceanCenter().y;
            if (position.y <= oceanY + contactHeight)
            {
                waterY = oceanY;
                return true;
            }
        }

        // Game objects of the water category: the bounding box in world space. Its top is the surface, its x/z extent the water area.
        for (unsigned long waterGameObjectId : this->waterGameObjectIds)
        {
            GameObjectPtr waterGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(waterGameObjectId);
            if (nullptr == waterGameObject)
            {
                continue;
            }

            // getSize() is already scaled, the center offset is the center of the mesh bounding box relative to the node.
            const Ogre::Quaternion orientation = waterGameObject->getOrientation();
            const Ogre::Vector3 center = waterGameObject->getPosition() + orientation * waterGameObject->getCenterOffset();
            const Ogre::Vector3 halfSize = waterGameObject->getSize() * 0.5f;

            // The box may be rotated: the extent along each world axis is the sum of the rotated half axes.
            Ogre::Matrix3 rotation;
            orientation.ToRotationMatrix(rotation);
            Ogre::Vector3 halfExtent;
            for (int row = 0; row < 3; row++)
            {
                halfExtent[row] = Ogre::Math::Abs(rotation[row][0]) * halfSize.x + Ogre::Math::Abs(rotation[row][1]) * halfSize.y + Ogre::Math::Abs(rotation[row][2]) * halfSize.z;
            }

            if (Ogre::Math::Abs(position.x - center.x) > halfExtent.x || Ogre::Math::Abs(position.z - center.z) > halfExtent.z)
            {
                continue;
            }

            const Ogre::Real top = center.y + halfExtent.y;
            const Ogre::Real bottom = center.y - halfExtent.y;

            // Above the surface by at most the contact height, and not below the water (e.g. on the floor of a level below a plane).
            if (position.y <= top + contactHeight && position.y >= bottom - contactHeight)
            {
                waterY = top;
                return true;
            }
        }

        return false;
    }

    void WaterFoamEffectComponent::resolveOceanComponent(void)
    {
        this->oceanComponent = nullptr;

        GameObjectPtr oceanGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->oceanId->getULong());
        if (nullptr == oceanGo)
        {
            return;
        }

        auto oceanCompPtr = NOWA::makeStrongPtr(oceanGo->getComponent<OceanComponent>());
        if (nullptr != oceanCompPtr)
        {
            this->oceanComponent = oceanCompPtr.get();
        }
    }

    Ogre::String WaterFoamEffectComponent::getParticleSystemInstanceName(void) const
    {
        return "WaterFoamEffect_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(this->index);
    }

    Ogre::String WaterFoamEffectComponent::getTrackedClosureId(void) const
    {
        return this->gameObjectPtr->getName() + this->getClassName() + "::updateParticle" + Ogre::StringConverter::toString(this->index);
    }

    void WaterFoamEffectComponent::startEffect(void)
    {
        if (true == this->effectActive)
        {
            return;
        }

        ParticleFxModule* particleFxModule = AppStateManager::getSingletonPtr()->getParticleFxModule();
        if (nullptr == particleFxModule)
        {
            return;
        }

        // The surface found in update(): ocean or a water game object.
        const Ogre::Real waterY = this->currentWaterY;
        Ogre::Vector3 pos = this->gameObjectPtr->getPosition() + this->particleOffset->getVector3();
        pos.y = waterY + this->surfaceOffset->getReal();

        const Ogre::String instanceName = this->getParticleSystemInstanceName();
        const Ogre::String templateName = this->particleTemplateName->getString();
        const Ogre::Quaternion q = Ogre::Quaternion::IDENTITY;
        const Ogre::Real scale = this->particleScale->getReal();
        const Ogre::Real tMs = this->playTimeMs->getReal();

        particleFxModule->createParticleSystem(instanceName, templateName, tMs, q, pos, Ogre::Vector2(scale, scale), true, 1.0f, NOWA::ParticleBlendingMethod::AlphaBlending, true, 1000.0f, true, 1000.0f);
        particleFxModule->playParticleSystem(instanceName);

        this->effectActive = true;
    }

    void WaterFoamEffectComponent::stopEffect(void)
    {
        if (false == this->effectActive)
        {
            return;
        }

        Ogre::String id = this->getTrackedClosureId();
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);

        ParticleFxModule* particleFxModule = AppStateManager::getSingletonPtr()->getParticleFxModule();
        if (nullptr != particleFxModule)
        {
            const Ogre::String instanceName = this->getParticleSystemInstanceName();
            particleFxModule->stopParticleSystem(instanceName);
            particleFxModule->removeParticle(instanceName);
        }

        this->effectActive = false;
    }

    void WaterFoamEffectComponent::updateEffectTransform(void)
    {
        ParticleFxModule* particleFxModule = AppStateManager::getSingletonPtr()->getParticleFxModule();
        if (nullptr == particleFxModule)
        {
            return;
        }

        // The surface found in update(): ocean or a water game object.
        const Ogre::Real waterY = this->currentWaterY;
        Ogre::Vector3 pos = this->gameObjectPtr->getPosition() + this->particleOffset->getVector3();
        pos.y = waterY + this->surfaceOffset->getReal();

        const Ogre::String instanceName = this->getParticleSystemInstanceName();
        const Ogre::Real scale = this->particleScale->getReal();
        const Ogre::String closureId = this->getTrackedClosureId();

        auto closureFunction = [instanceName, pos, scale, particleFxModule](Ogre::Real renderDt)
        {
            auto particleFxData = particleFxModule->getParticle(instanceName);
            if (nullptr != particleFxData && nullptr != particleFxData->particleNode)
            {
                particleFxData->particleNode->setPosition(pos);
                particleFxData->particleScale = Ogre::Vector2(scale, scale);
            }
        };
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(closureId, closureFunction, false);
    }

    // Lua registration part

    WaterFoamEffectComponent* getWaterFoamEffectComponentFromIndex(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<WaterFoamEffectComponent>(gameObject->getComponentWithOccurrence<WaterFoamEffectComponent>(occurrenceIndex)).get();
    }

    WaterFoamEffectComponent* getWaterFoamEffectComponent(GameObject* gameObject)
    {
        return makeStrongPtr<WaterFoamEffectComponent>(gameObject->getComponent<WaterFoamEffectComponent>()).get();
    }

    WaterFoamEffectComponent* getWaterFoamEffectComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<WaterFoamEffectComponent>(gameObject->getComponentFromName<WaterFoamEffectComponent>(name)).get();
    }

    void WaterFoamEffectComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<WaterFoamEffectComponent, GameObjectComponent>("WaterFoamEffectComponent")
                .def("setActivated", &WaterFoamEffectComponent::setActivated)
                .def("isActivated", &WaterFoamEffectComponent::isActivated)
                .def("isInWater", &WaterFoamEffectComponent::isInWater)
                .def("setWaterCategory", &WaterFoamEffectComponent::setWaterCategory)
                .def("getWaterCategory", &WaterFoamEffectComponent::getWaterCategory)];

        LuaScriptApi::getInstance()->addClassToCollection("WaterFoamEffectComponent", "class inherits GameObjectComponent", WaterFoamEffectComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("WaterFoamEffectComponent", "void setActivated(bool activated)", "Sets whether this component should be activated or not.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterFoamEffectComponent", "bool isActivated()", "Gets whether this component is activated.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterFoamEffectComponent", "GameObject getOwner()", "Gets the owner game object.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterFoamEffectComponent", "bool isInWater()", "Gets whether the owner currently touches water (ocean or a game object of the water category).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterFoamEffectComponent", "void setWaterCategory(String category)", "Sets the category of the game objects that are water. The top of their bounding box is the surface.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterFoamEffectComponent", "String getWaterCategory()", "Gets the category of the game objects that are water.");

        gameObjectClass.def("getWaterFoamEffectComponentFromName", &getWaterFoamEffectComponentFromName);
        gameObjectClass.def("getWaterFoamEffectComponent", (WaterFoamEffectComponent * (*)(GameObject*)) & getWaterFoamEffectComponent);
        // If its desired to create several of this components for one game object
        gameObjectClass.def("getWaterFoamEffectComponentFromIndex", (WaterFoamEffectComponent * (*)(GameObject*, unsigned int)) & getWaterFoamEffectComponentFromIndex);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "WaterFoamEffectComponent getWaterFoamEffectComponentFromIndex(unsigned int occurrenceIndex)",
            "Gets the component by the given occurence index, since a game object may this component maybe several times.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "WaterFoamEffectComponent getWaterFoamEffectComponent()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "WaterFoamEffectComponent getWaterFoamEffectComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castWaterFoamEffectComponent", &GameObjectController::cast<WaterFoamEffectComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "WaterFoamEffectComponent castWaterFoamEffectComponent(WaterFoamEffectComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool WaterFoamEffectComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Can only be added once
        if (gameObject->getComponentCount<WaterFoamEffectComponent>() < 2)
        {
            return true;
        }
        return false;
    }

}; // namespace end