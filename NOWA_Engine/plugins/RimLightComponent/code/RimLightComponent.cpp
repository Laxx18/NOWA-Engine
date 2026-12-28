#include "NOWAPrecompiled.h"
#include "RimLightComponent.h"
#include "gameobject/GameObjectFactory.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "shader/HlmsRim.h"
#include "utilities/XMLConverter.h"

#include "OgreHlmsManager.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreItem.h"

namespace NOWA
{
    namespace
    {
        // Seconds between two checks, whether a sub item got another datablock (e.g. set in the editor or by a DatablockPbsComponent)
        const Ogre::Real CHECK_INTERVAL = 0.5f;
    }

    RimLightComponent::RimLightComponent() :
        GameObjectComponent(),
        name("RimLightComponent"),
        activated(new Variant(RimLightComponent::AttrActivated(), true, this->attributes)),
        rimColor(new Variant(RimLightComponent::AttrRimColor(), Ogre::Vector3(0.85f, 0.95f, 1.0f), this->attributes)),
        intensity(new Variant(RimLightComponent::AttrIntensity(), 1.0f, this->attributes)),
        power(new Variant(RimLightComponent::AttrPower(), 3.0f, this->attributes)),
        shadowSide(new Variant(RimLightComponent::AttrShadowSide(), 0.6f, this->attributes)),
        rimCopyCounter(0),
        pulseActive(false),
        pulseColor(Ogre::Vector3::UNIT_SCALE),
        pulseIntensity(0.0f),
        pulseDuration(0.0f),
        pulseTime(0.0f),
        checkTimer(0.0f)
    {
        this->activated->setDescription("Switches the rim light on or off. Off gives the sub items their original datablocks back.");

        this->rimColor->addUserData(GameObject::AttrActionColorDialog());
        this->rimColor->setDescription("Colour of the rim (linear RGB). A cool white or light blue stands out well against green and brown.");

        this->intensity->setConstraints(0.0f, 10.0f);
        this->intensity->setDescription("Strength of the rim. 0 shows no rim. Typical range: 0.5 - 2.");

        this->power->setConstraints(0.5f, 16.0f);
        this->power->setDescription("Width of the rim as power of the edge factor. Higher values give a thinner edge. Typical range: 2 - 5.");

        this->shadowSide->setConstraints(0.0f, 1.0f);
        this->shadowSide->setDescription("How much more rim the side away from the sun gets. 0 = same rim everywhere, 1 = rim only on the side away from the sun.");
    }

    RimLightComponent::~RimLightComponent()
    {
    }

    void RimLightComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<RimLightComponent>(RimLightComponent::getStaticClassId(), RimLightComponent::getStaticClassName());
    }

    void RimLightComponent::initialise()
    {
        // Called too early
    }

    void RimLightComponent::shutdown()
    {
        // Called too late
    }

    void RimLightComponent::uninstall()
    {
        // Called too late
    }

    void RimLightComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    const Ogre::String& RimLightComponent::getName() const
    {
        return this->name;
    }

    GameObjectCompPtr RimLightComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        RimLightCompPtr clonedCompPtr(boost::make_shared<RimLightComponent>());

        clonedCompPtr->activated->setValue(this->activated->getBool());
        clonedCompPtr->setRimColor(this->rimColor->getVector3());
        clonedCompPtr->setIntensity(this->intensity->getReal());
        clonedCompPtr->setPower(this->power->getReal());
        clonedCompPtr->setShadowSide(this->shadowSide->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        return clonedCompPtr;
    }

    bool RimLightComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == RimLightComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == RimLightComponent::AttrRimColor())
        {
            this->rimColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3(0.85f, 0.95f, 1.0f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == RimLightComponent::AttrIntensity())
        {
            this->intensity->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == RimLightComponent::AttrPower())
        {
            this->power->setValue(XMLConverter::getAttribReal(propertyElement, "data", 3.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == RimLightComponent::AttrShadowSide())
        {
            this->shadowSide->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.6f));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    bool RimLightComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[RimLightComponent] Init for game object: " + this->gameObjectPtr->getName());

        if (nullptr == this->getHlmsRim())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[RimLightComponent] HlmsRim is not registered, no rim light for game object: " + this->gameObjectPtr->getName());
            return true;
        }

        if (true == this->activated->getBool())
        {
            this->applyRim();
        }
        return true;
    }

    void RimLightComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();
        this->removeRim();
    }

    bool RimLightComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->pulseActive = false;
        this->checkTimer = 0.0f;

        if (true == this->activated->getBool())
        {
            // Fresh copies, so that datablock changes made in the editor are taken over
            this->removeRim();
            this->applyRim();
        }
        return true;
    }

    bool RimLightComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        if (true == this->pulseActive)
        {
            this->pulseActive = false;
            this->pushRimValues(this->rimColor->getVector3(), this->intensity->getReal());
        }
        return true;
    }

    void RimLightComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (false == this->activated->getBool())
        {
            return;
        }

        this->checkTimer += dt;
        if (this->checkTimer >= CHECK_INTERVAL)
        {
            this->checkTimer = 0.0f;
            // Only pointers are compared here. If a sub item got another datablock, it gets a new rim copy
            Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
            if (nullptr != item)
            {
                bool changed = item->getNumSubItems() != this->seenDatablocks.size();
                for (size_t i = 0; false == changed && i < this->seenDatablocks.size(); ++i)
                {
                    changed = item->getSubItem(i)->getDatablock() != this->seenDatablocks[i];
                }
                if (true == changed)
                {
                    this->applyRim();
                }
            }
        }

        if (true == notSimulating || false == this->pulseActive)
        {
            return;
        }

        this->pulseTime += dt;
        const Ogre::Real t = (this->pulseDuration > 0.0f) ? Ogre::Math::Clamp(this->pulseTime / this->pulseDuration, 0.0f, 1.0f) : 1.0f;
        // Smooth fade from the pulse values back to the normal rim
        const Ogre::Real fade = t * t * (3.0f - 2.0f * t);

        const Ogre::Vector3 color = this->pulseColor + (this->rimColor->getVector3() - this->pulseColor) * fade;
        const Ogre::Real currentIntensity = this->pulseIntensity + (this->intensity->getReal() - this->pulseIntensity) * fade;
        this->pushRimValues(color, currentIntensity);

        if (t >= 1.0f)
        {
            this->pulseActive = false;
        }
    }

    void RimLightComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (RimLightComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (RimLightComponent::AttrRimColor() == attribute->getName())
        {
            this->setRimColor(attribute->getVector3());
        }
        else if (RimLightComponent::AttrIntensity() == attribute->getName())
        {
            this->setIntensity(attribute->getReal());
        }
        else if (RimLightComponent::AttrPower() == attribute->getName())
        {
            this->setPower(attribute->getReal());
        }
        else if (RimLightComponent::AttrShadowSide() == attribute->getName())
        {
            this->setShadowSide(attribute->getReal());
        }
    }

    void RimLightComponent::writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        rapidxml::xml_node<>* propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Rim Color"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->rimColor->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Intensity"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->intensity->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Power"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->power->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Shadow Side"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shadowSide->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    void RimLightComponent::setActivated(bool activated)
    {
        const bool changed = (activated != this->activated->getBool());
        this->activated->setValue(activated);
        if (false == changed || nullptr == this->gameObjectPtr)
        {
            return;
        }

        if (true == activated)
        {
            this->applyRim();
        }
        else
        {
            this->pulseActive = false;
            this->removeRim();
        }
    }

    bool RimLightComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void RimLightComponent::setRimColor(const Ogre::Vector3& rimColor)
    {
        this->rimColor->setValue(rimColor);
        if (false == this->pulseActive)
        {
            this->pushRimValues(this->rimColor->getVector3(), this->intensity->getReal());
        }
    }

    Ogre::Vector3 RimLightComponent::getRimColor(void) const
    {
        return this->rimColor->getVector3();
    }

    void RimLightComponent::setIntensity(Ogre::Real intensity)
    {
        this->intensity->setValue(Ogre::Math::Clamp(intensity, 0.0f, 10.0f));
        if (false == this->pulseActive)
        {
            this->pushRimValues(this->rimColor->getVector3(), this->intensity->getReal());
        }
    }

    Ogre::Real RimLightComponent::getIntensity(void) const
    {
        return this->intensity->getReal();
    }

    void RimLightComponent::setPower(Ogre::Real power)
    {
        this->power->setValue(Ogre::Math::Clamp(power, 0.5f, 16.0f));
        if (false == this->pulseActive)
        {
            this->pushRimValues(this->rimColor->getVector3(), this->intensity->getReal());
        }
    }

    Ogre::Real RimLightComponent::getPower(void) const
    {
        return this->power->getReal();
    }

    void RimLightComponent::setShadowSide(Ogre::Real shadowSide)
    {
        this->shadowSide->setValue(Ogre::Math::Clamp(shadowSide, 0.0f, 1.0f));
        if (false == this->pulseActive)
        {
            this->pushRimValues(this->rimColor->getVector3(), this->intensity->getReal());
        }
    }

    Ogre::Real RimLightComponent::getShadowSide(void) const
    {
        return this->shadowSide->getReal();
    }

    void RimLightComponent::pulse(const Ogre::Vector3& color, Ogre::Real intensity, Ogre::Real duration)
    {
        if (false == this->activated->getBool())
        {
            return;
        }

        this->pulseColor = color;
        this->pulseIntensity = Ogre::Math::Clamp(intensity, 0.0f, 10.0f);
        this->pulseDuration = std::max(0.0f, duration);
        this->pulseTime = 0.0f;
        this->pulseActive = true;
        this->pushRimValues(this->pulseColor, this->pulseIntensity);
    }

    HlmsRim* RimLightComponent::getHlmsRim(void) const
    {
        return dynamic_cast<HlmsRim*>(Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_TOON));
    }

    void RimLightComponent::applyRim(void)
    {
        if (nullptr == this->getHlmsRim())
        {
            return;
        }

        const Ogre::Vector3 color = this->pulseActive ? this->pulseColor : this->rimColor->getVector3();
        const Ogre::Real currentIntensity = this->pulseActive ? this->pulseIntensity : this->intensity->getReal();
        const Ogre::Real currentPower = this->power->getReal();
        const Ogre::Real currentShadowSide = this->shadowSide->getReal();

        GraphicsModule::RenderCommand renderCommand = [this, color, currentIntensity, currentPower, currentShadowSide]()
        {
            this->applyRimOnRenderThread(color, currentIntensity, currentPower, currentShadowSide);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "RimLightComponent::applyRim");
    }

    void RimLightComponent::removeRim(void)
    {
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->removeRimOnRenderThread();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "RimLightComponent::removeRim");
    }

    void RimLightComponent::pushRimValues(const Ogre::Vector3& color, Ogre::Real intensity)
    {
        if (true == this->rimDatablockNames.empty())
        {
            return;
        }

        const Ogre::Real currentPower = this->power->getReal();
        const Ogre::Real currentShadowSide = this->shadowSide->getReal();
        // The names are copied, so the command does not need this component: if the copies are gone meanwhile, nothing is found
        const std::vector<Ogre::String> rimNames = this->rimDatablockNames;

        GraphicsModule::RenderCommand renderCommand = [rimNames, color, intensity, currentPower, currentShadowSide]()
        {
            HlmsRim* hlmsRim = dynamic_cast<HlmsRim*>(Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_TOON));
            if (nullptr == hlmsRim)
            {
                return;
            }
            for (const Ogre::String& rimName : rimNames)
            {
                if (false == rimName.empty())
                {
                    HlmsRim::setRimValues(static_cast<Ogre::HlmsPbsDatablock*>(hlmsRim->getDatablock(rimName)), color, intensity, currentPower, currentShadowSide);
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "RimLightComponent::pushRimValues");
    }

    void RimLightComponent::applyRimOnRenderThread(const Ogre::Vector3& color, Ogre::Real currentIntensity, Ogre::Real currentPower, Ogre::Real currentShadowSide)
    {
        HlmsRim* hlmsRim = this->getHlmsRim();
        if (nullptr == hlmsRim || nullptr == this->gameObjectPtr)
        {
            return;
        }

        Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
        if (nullptr == item)
        {
            return;
        }

        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
        const size_t numSubItems = item->getNumSubItems();
        this->originalDatablocks.resize(numSubItems, nullptr);
        this->rimDatablockNames.resize(numSubItems);
        this->seenDatablocks.resize(numSubItems, nullptr);

        for (size_t i = 0; i < numSubItems; ++i)
        {
            Ogre::SubItem* subItem = item->getSubItem(i);
            Ogre::HlmsDatablock* currentDatablock = subItem->getDatablock();

            Ogre::HlmsDatablock* rimDatablock = (false == this->rimDatablockNames[i].empty()) ? hlmsRim->getDatablock(this->rimDatablockNames[i]) : nullptr;
            this->seenDatablocks[i] = currentDatablock;
            if (nullptr != rimDatablock && currentDatablock == rimDatablock)
            {
                continue;
            }

            // The sub item got another datablock (or has none of ours yet): it becomes the new source, the old copy is not used anymore
            if (nullptr != rimDatablock)
            {
                hlmsRim->destroyDatablock(this->rimDatablockNames[i]);
            }
            this->rimDatablockNames[i].clear();
            this->originalDatablocks[i] = nullptr;

            Ogre::HlmsPbsDatablock* sourceDatablock = dynamic_cast<Ogre::HlmsPbsDatablock*>(currentDatablock);
            // Only PBS datablocks get a copy. A datablock written as "Rim" in a material.json already has the rim and is shared, so it is not touched
            if (nullptr == sourceDatablock || sourceDatablock->getCreator() == hlmsRim)
            {
                continue;
            }

            Ogre::String rimName;
            do
            {
                rimName = "RimLight_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(i) + "_" + Ogre::StringConverter::toString(this->rimCopyCounter++);
            } while (nullptr != hlmsManager->getDatablockNoDefault(rimName));

            Ogre::HlmsPbsDatablock* newRimDatablock = hlmsRim->createRimDatablock(sourceDatablock, rimName);
            if (nullptr == newRimDatablock)
            {
                continue;
            }

            HlmsRim::setRimValues(newRimDatablock, color, currentIntensity, currentPower, currentShadowSide);
            subItem->setDatablock(newRimDatablock);
            this->seenDatablocks[i] = newRimDatablock;

            this->originalDatablocks[i] = sourceDatablock;
            this->rimDatablockNames[i] = rimName;
        }
    }

    void RimLightComponent::removeRimOnRenderThread(void)
    {
        HlmsRim* hlmsRim = this->getHlmsRim();
        if (nullptr == hlmsRim)
        {
            this->originalDatablocks.clear();
            this->rimDatablockNames.clear();
            this->seenDatablocks.clear();
            return;
        }

        Ogre::Item* item = (nullptr != this->gameObjectPtr) ? this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>() : nullptr;
        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();

        for (size_t i = 0; i < this->rimDatablockNames.size(); ++i)
        {
            if (true == this->rimDatablockNames[i].empty())
            {
                continue;
            }

            Ogre::HlmsDatablock* rimDatablock = hlmsRim->getDatablock(this->rimDatablockNames[i]);
            if (nullptr != item && i < item->getNumSubItems() && nullptr != rimDatablock && item->getSubItem(i)->getDatablock() == rimDatablock)
            {
                // The original may have been destroyed meanwhile (e.g. a removed DatablockPbsComponent), then the sub item gets the default datablock
                Ogre::HlmsDatablock* original = this->originalDatablocks[i];
                bool originalAlive = false;
                if (nullptr != original)
                {
                    const Ogre::String* originalName = original->getNameStr();
                    originalAlive = (nullptr != originalName && hlmsManager->getDatablockNoDefault(*originalName) == original);
                }
                if (true == originalAlive)
                {
                    item->getSubItem(i)->setDatablock(original);
                }
                else
                {
                    item->getSubItem(i)->setDatablock(hlmsManager->getHlms(Ogre::HLMS_PBS)->getDefaultDatablock());
                }
            }

            if (nullptr != rimDatablock)
            {
                hlmsRim->destroyDatablock(this->rimDatablockNames[i]);
            }
        }

        this->originalDatablocks.clear();
        this->rimDatablockNames.clear();
        this->seenDatablocks.clear();
    }

} // namespace NOWA

// Free getter functions for Lua, outside the NOWA namespace so that luabind can resolve them as plain function pointers
NOWA::RimLightComponent* getRimLightComponent(NOWA::GameObject* gameObject)
{
    return NOWA::makeStrongPtr<NOWA::RimLightComponent>(gameObject->getComponent<NOWA::RimLightComponent>()).get();
}

NOWA::RimLightComponent* getRimLightComponentFromName(NOWA::GameObject* gameObject, const Ogre::String& name)
{
    return NOWA::makeStrongPtr<NOWA::RimLightComponent>(gameObject->getComponentFromName<NOWA::RimLightComponent>(name)).get();
}

namespace NOWA
{
    void RimLightComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        using namespace luabind;

        module(lua)[luabind::class_<RimLightComponent, GameObjectComponent>("RimLightComponent")
                .def("setActivated", &RimLightComponent::setActivated)
                .def("isActivated", &RimLightComponent::isActivated)
                .def("setRimColor", &RimLightComponent::setRimColor)
                .def("getRimColor", &RimLightComponent::getRimColor)
                .def("setIntensity", &RimLightComponent::setIntensity)
                .def("getIntensity", &RimLightComponent::getIntensity)
                .def("setPower", &RimLightComponent::setPower)
                .def("getPower", &RimLightComponent::getPower)
                .def("setShadowSide", &RimLightComponent::setShadowSide)
                .def("getShadowSide", &RimLightComponent::getShadowSide)
                .def("pulse", &RimLightComponent::pulse)];

        LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "class inherits GameObjectComponent", RimLightComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "void setActivated(bool activated)", "Switches the rim light on or off. Off gives the sub items their original datablocks back.");
        LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "bool isActivated()", "Gets whether the rim light is on.");
        LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "void setRimColor(Vector3 color)", "Sets the rim colour (linear RGB, values above 1 are allowed for HDR).");
        LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "Vector3 getRimColor()", "Gets the rim colour.");
        LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "void setIntensity(float intensity)", "Sets the strength of the rim (0 - 10). 0 shows no rim.");
        LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "float getIntensity()", "Gets the strength of the rim.");
        LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "void setPower(float power)", "Sets the width of the rim as power (0.5 - 16). Higher values give a thinner edge.");
        LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "float getPower()", "Gets the power (width) of the rim.");
        LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "void setShadowSide(float shadowSide)",
            "Sets how much more rim the side away from the sun gets (0 - 1). 0 = same rim everywhere, 1 = rim only on the side away from the sun.");
        LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "float getShadowSide()", "Gets the shadow side factor.");
        LuaScriptApi::getInstance()->addClassToCollection("RimLightComponent", "void pulse(Vector3 color, float intensity, float duration)",
            "Flashes the rim: it jumps to the given colour and intensity and fades back to the normal rim within the duration in seconds, e.g. pulse(Vector3(1, 0.2, 0.1), 4, 0.4) when hit. Only while the simulation runs.");

        gameObjectClass.def("getRimLightComponent", (RimLightComponent * (*)(GameObject*)) & getRimLightComponent);
        gameObjectClass.def("getRimLightComponentFromName", &getRimLightComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "RimLightComponent getRimLightComponent()", "Gets the RimLightComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "RimLightComponent getRimLightComponentFromName(String name)", "Gets the RimLightComponent by its component name.");

        gameObjectControllerClass.def("castRimLightComponent", &GameObjectController::cast<RimLightComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "RimLightComponent castRimLightComponent(RimLightComponent other)", "Casts an incoming type from a function for Lua auto completion.");
    }

    bool RimLightComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Once per game object, the rim copies are made for all sub items of the item
        return nullptr == NOWA::makeStrongPtr(gameObject->getComponent<RimLightComponent>()) && nullptr != gameObject->getMovableObject<Ogre::Item>();
    }

} // namespace NOWA
