#include "NOWAPrecompiled.h"
#include "HitFlashComponent.h"
#include "gameobject/GameObjectFactory.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"
#include "OgreHlms.h"
#include "OgreHlmsManager.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreItem.h"
#include "OgreRoot.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    HitFlashComponent::HitFlashComponent() :
        GameObjectComponent(),
        name("HitFlashComponent"),
        activated(new Variant(HitFlashComponent::AttrActivated(), true, this->attributes)),
        flashColour(new Variant(HitFlashComponent::AttrFlashColour(), Ogre::Vector3::UNIT_SCALE, this->attributes)),
        flashIntensity(new Variant(HitFlashComponent::AttrFlashIntensity(), 1.5f, this->attributes)),
        flashDuration(new Variant(HitFlashComponent::AttrFlashDuration(), 0.12f, this->attributes)),
        simulating(false),
        renderMap(std::make_shared<FlashRenderMap>())
    {
        this->activated->setDescription("Allows flashing (only while simulating).");
        this->flashColour->addUserData(GameObject::AttrActionColorDialog());
        this->flashColour->setDescription("Colour of the flash (emissive), white is the classic hit flash.");
        this->flashIntensity->setConstraints(0.0f, 20.0f);
        this->flashIntensity->setDescription("Emissive strength at the start of the flash. With HDR values above 1 shine brighter.");
        this->flashDuration->setConstraints(0.01f, 2.0f);
        this->flashDuration->setDescription("Seconds until the flash has faded out.");
    }

    HitFlashComponent::~HitFlashComponent()
    {
        // Clean up in onRemoveComponent / disconnect
    }

    void HitFlashComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<HitFlashComponent>(HitFlashComponent::getStaticClassId(), HitFlashComponent::getStaticClassName());
    }

    void HitFlashComponent::initialise()
    {
    }

    void HitFlashComponent::shutdown()
    {
    }

    void HitFlashComponent::uninstall()
    {
    }

    const Ogre::String& HitFlashComponent::getName() const
    {
        return this->name;
    }

    void HitFlashComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    GameObjectCompPtr HitFlashComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        // Once per game: not cloneable
        return nullptr;
    }

    bool HitFlashComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == HitFlashComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == HitFlashComponent::AttrFlashColour())
        {
            this->flashColour->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3::UNIT_SCALE));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == HitFlashComponent::AttrFlashIntensity())
        {
            this->flashIntensity->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == HitFlashComponent::AttrFlashDuration())
        {
            this->flashDuration->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.12f));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    bool HitFlashComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[HitFlashComponent] Init component for game object: " + this->gameObjectPtr->getName());
        return true;
    }

    void HitFlashComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();
        this->endAllFlashes(true);
    }

    bool HitFlashComponent::connect(void)
    {
        GameObjectComponent::connect();
        this->simulating = true;
        return true;
    }

    bool HitFlashComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();
        this->simulating = false;
        this->endAllFlashes(true);
        return true;
    }

    void HitFlashComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || true == this->flashes.empty())
        {
            return;
        }

        // Emissive of every running flash: strong at the start, fading out quickly (ease out)
        std::vector<std::pair<unsigned long, Ogre::Vector3>> emissives;
        emissives.reserve(this->flashes.size());

        for (auto it = this->flashes.begin(); it != this->flashes.end();)
        {
            const unsigned long gameObjectId = it->first;
            Flash& flash = it->second;

            // The object is gone (killed and deleted, scene change): its item is destroyed, only the clones go
            if (nullptr == AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(gameObjectId))
            {
                this->endFlash(gameObjectId, false);
                it = this->flashes.erase(it);
                continue;
            }

            flash.timer += dt;
            if (flash.timer >= flash.duration)
            {
                this->endFlash(gameObjectId, true);
                it = this->flashes.erase(it);
                continue;
            }

            const Ogre::Real remaining = 1.0f - flash.timer / flash.duration;
            emissives.emplace_back(gameObjectId, flash.colour * (flash.intensity * remaining * remaining));
            ++it;
        }

        if (true == emissives.empty())
        {
            return;
        }

        std::shared_ptr<FlashRenderMap> renderMapPtr = this->renderMap;
        NOWA::GraphicsModule::RenderCommand renderCommand = [renderMapPtr, emissives = std::move(emissives)]()
        {
            for (const auto& entry : emissives)
            {
                auto found = renderMapPtr->find(entry.first);
                if (found == renderMapPtr->end())
                {
                    continue;
                }
                for (const FlashSubItem& subItem : found->second.subItems)
                {
                    subItem.clone->setEmissive(subItem.baseEmissive + entry.second);
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "HitFlashComponent::update");
    }

    void HitFlashComponent::flash(GameObject* targetGameObject)
    {
        this->flashWithColour(targetGameObject, this->flashColour->getVector3(), this->flashIntensity->getReal(), this->flashDuration->getReal());
    }

    void HitFlashComponent::flashWithColour(GameObject* targetGameObject, const Ogre::Vector3& colour, Ogre::Real intensity, Ogre::Real duration)
    {
        if (false == this->activated->getBool() || false == this->simulating || nullptr == targetGameObject)
        {
            return;
        }

        Flash flash;
        flash.colour = colour;
        flash.intensity = std::max(0.0f, intensity);
        flash.duration = std::max(0.01f, duration);

        const unsigned long gameObjectId = targetGameObject->getId();
        auto existing = this->flashes.find(gameObjectId);
        if (existing != this->flashes.end())
        {
            // Still flashing: starts again with the clones it already has
            existing->second = flash;
            return;
        }

        Ogre::Item* item = targetGameObject->getMovableObject<Ogre::Item>();
        if (nullptr == item)
        {
            return;
        }
        this->flashes[gameObjectId] = flash;

        std::shared_ptr<FlashRenderMap> renderMapPtr = this->renderMap;
        NOWA::GraphicsModule::RenderCommand renderCommand = [renderMapPtr, item, gameObjectId]()
        {
            FlashRender flashRender;
            flashRender.item = item;
            Ogre::Hlms* hlmsPbs = Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_PBS);
            for (size_t i = 0; i < item->getNumSubItems(); ++i)
            {
                Ogre::HlmsDatablock* original = item->getSubItem(i)->getDatablock();
                // Only datablocks of the plain PBS Hlms. A datablock of another Hlms derived from PBS (e.g. the rim copy of the RimLightComponent)
                // belongs to a component that replaces and destroys it by itself: restoring it after the flash would hand the sub item a destroyed
                // datablock (crash in the render queue). Such objects flash with their own component (RimLightComponent::pulse).
                if (nullptr == dynamic_cast<Ogre::HlmsPbsDatablock*>(original) || original->getCreator() != hlmsPbs)
                {
                    continue;
                }

                Ogre::String originalName = nullptr != original->getNameStr() ? *original->getNameStr() : Ogre::String("HitFlash");
                // An already cloned datablock ("NOWA_RuntimeClone__" + base name + "__go_" + id ...): the clone is named after the base name
                const Ogre::String clonePrefix = "NOWA_RuntimeClone__";
                if (0 == originalName.compare(0, clonePrefix.size(), clonePrefix))
                {
                    originalName = originalName.substr(clonePrefix.size());
                }
                const size_t found = originalName.find("__");
                if (found != Ogre::String::npos && found > 0)
                {
                    originalName = originalName.substr(0, found);
                }
                Ogre::HlmsDatablock* cloned = AppStateManager::getSingletonPtr()->getGameObjectController()->cloneDatablockUnique(original, originalName + "_HitFlash", gameObjectId, i);
                Ogre::HlmsPbsDatablock* clonedPbs = dynamic_cast<Ogre::HlmsPbsDatablock*>(cloned);
                if (nullptr == clonedPbs)
                {
                    if (nullptr != cloned)
                    {
                        cloned->getCreator()->destroyDatablock(cloned->getName());
                    }
                    continue;
                }

                FlashSubItem subItem;
                subItem.subIndex = i;
                subItem.original = original;
                subItem.originalName = nullptr != original->getNameStr() ? *original->getNameStr() : Ogre::String();
                subItem.clone = clonedPbs;
                subItem.baseEmissive = clonedPbs->getEmissive();
                item->getSubItem(i)->setDatablock(clonedPbs);
                flashRender.subItems.push_back(subItem);
            }
            (*renderMapPtr)[gameObjectId] = std::move(flashRender);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "HitFlashComponent::flash");
    }

    bool HitFlashComponent::isFlashing(GameObject* targetGameObject) const
    {
        return nullptr != targetGameObject && this->flashes.find(targetGameObject->getId()) != this->flashes.end();
    }

    void HitFlashComponent::endFlash(unsigned long gameObjectId, bool restore)
    {
        std::shared_ptr<FlashRenderMap> renderMapPtr = this->renderMap;
        NOWA::GraphicsModule::RenderCommand renderCommand = [renderMapPtr, gameObjectId, restore]()
        {
            auto found = renderMapPtr->find(gameObjectId);
            if (found == renderMapPtr->end())
            {
                return;
            }
            FlashRender& flashRender = found->second;
            Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
            for (const FlashSubItem& subItem : flashRender.subItems)
            {
                if (true == restore && nullptr != flashRender.item && subItem.subIndex < flashRender.item->getNumSubItems())
                {
                    Ogre::SubItem* ogreSubItem = flashRender.item->getSubItem(subItem.subIndex);
                    if (ogreSubItem->getDatablock() != subItem.clone)
                    {
                        // Someone else gave the sub item another datablock meanwhile: the clone is not shown anymore, but it may still be
                        // referenced, so it stays
                        continue;
                    }
                    // The original may have been destroyed during the flash: then the sub item keeps the clone, without the flash
                    const bool originalAlive = false == subItem.originalName.empty() && hlmsManager->getDatablockNoDefault(subItem.originalName) == subItem.original;
                    if (false == originalAlive)
                    {
                        subItem.clone->setEmissive(subItem.baseEmissive);
                        continue;
                    }
                    ogreSubItem->setDatablock(subItem.original);
                }
                subItem.clone->getCreator()->destroyDatablock(subItem.clone->getName());
            }
            renderMapPtr->erase(found);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "HitFlashComponent::endFlash");
    }

    void HitFlashComponent::endAllFlashes(bool wait)
    {
        for (const auto& entry : this->flashes)
        {
            const bool exists = nullptr != AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(entry.first);
            this->endFlash(entry.first, exists);
        }
        this->flashes.clear();

        if (true == wait)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = []()
            {
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "HitFlashComponent::endAllFlashes");
        }
    }

    void HitFlashComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (HitFlashComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (HitFlashComponent::AttrFlashColour() == attribute->getName())
        {
            this->setFlashColour(attribute->getVector3());
        }
        else if (HitFlashComponent::AttrFlashIntensity() == attribute->getName())
        {
            this->setFlashIntensity(attribute->getReal());
        }
        else if (HitFlashComponent::AttrFlashDuration() == attribute->getName())
        {
            this->setFlashDuration(attribute->getReal());
        }
    }

    void HitFlashComponent::writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        auto writeProperty = [&doc, propertiesXML](const char* type, const Ogre::String& attributeName, const Ogre::String& data)
        {
            xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", type));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, attributeName)));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, data)));
            propertiesXML->append_node(propertyXML);
        };

        writeProperty("12", HitFlashComponent::AttrActivated(), Ogre::StringConverter::toString(this->activated->getBool()));
        writeProperty("9", HitFlashComponent::AttrFlashColour(), Ogre::StringConverter::toString(this->flashColour->getVector3()));
        writeProperty("6", HitFlashComponent::AttrFlashIntensity(), Ogre::StringConverter::toString(this->flashIntensity->getReal()));
        writeProperty("6", HitFlashComponent::AttrFlashDuration(), Ogre::StringConverter::toString(this->flashDuration->getReal()));
    }

    void HitFlashComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        if (false == activated)
        {
            this->endAllFlashes(false);
        }
    }

    bool HitFlashComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void HitFlashComponent::setFlashColour(const Ogre::Vector3& flashColour)
    {
        this->flashColour->setValue(flashColour);
    }

    Ogre::Vector3 HitFlashComponent::getFlashColour(void) const
    {
        return this->flashColour->getVector3();
    }

    void HitFlashComponent::setFlashIntensity(Ogre::Real flashIntensity)
    {
        this->flashIntensity->setValue(Ogre::Math::Clamp(flashIntensity, 0.0f, 20.0f));
    }

    Ogre::Real HitFlashComponent::getFlashIntensity(void) const
    {
        return this->flashIntensity->getReal();
    }

    void HitFlashComponent::setFlashDuration(Ogre::Real flashDuration)
    {
        this->flashDuration->setValue(Ogre::Math::Clamp(flashDuration, 0.01f, 2.0f));
    }

    Ogre::Real HitFlashComponent::getFlashDuration(void) const
    {
        return this->flashDuration->getReal();
    }

    // Lua registration part

    HitFlashComponent* getHitFlashComponent(GameObject* gameObject)
    {
        return makeStrongPtr<HitFlashComponent>(gameObject->getComponent<HitFlashComponent>()).get();
    }

    HitFlashComponent* getHitFlashComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<HitFlashComponent>(gameObject->getComponentFromName<HitFlashComponent>(name)).get();
    }

    void HitFlashComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<HitFlashComponent, GameObjectComponent>("HitFlashComponent")
                .def("setActivated", &HitFlashComponent::setActivated)
                .def("isActivated", &HitFlashComponent::isActivated)
                .def("setFlashColour", &HitFlashComponent::setFlashColour)
                .def("getFlashColour", &HitFlashComponent::getFlashColour)
                .def("setFlashIntensity", &HitFlashComponent::setFlashIntensity)
                .def("getFlashIntensity", &HitFlashComponent::getFlashIntensity)
                .def("setFlashDuration", &HitFlashComponent::setFlashDuration)
                .def("getFlashDuration", &HitFlashComponent::getFlashDuration)
                .def("flash", &HitFlashComponent::flash)
                .def("flashWithColour", &HitFlashComponent::flashWithColour)
                .def("isFlashing", &HitFlashComponent::isFlashing)];

        LuaScriptApi::getInstance()->addClassToCollection("HitFlashComponent", "class inherits GameObjectComponent", HitFlashComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("HitFlashComponent", "void setActivated(bool activated)", "Allows flashing. Off ends all running flashes.");
        LuaScriptApi::getInstance()->addClassToCollection("HitFlashComponent", "bool isActivated()", "Gets whether flashing is allowed.");
        LuaScriptApi::getInstance()->addClassToCollection("HitFlashComponent", "void setFlashColour(Vector3 colour)", "Sets the default flash colour (emissive).");
        LuaScriptApi::getInstance()->addClassToCollection("HitFlashComponent", "Vector3 getFlashColour()", "Gets the default flash colour.");
        LuaScriptApi::getInstance()->addClassToCollection("HitFlashComponent", "void setFlashIntensity(float intensity)", "Sets the default emissive strength at the start of a flash.");
        LuaScriptApi::getInstance()->addClassToCollection("HitFlashComponent", "float getFlashIntensity()", "Gets the default emissive strength.");
        LuaScriptApi::getInstance()->addClassToCollection("HitFlashComponent", "void setFlashDuration(float seconds)", "Sets the default flash duration in seconds.");
        LuaScriptApi::getInstance()->addClassToCollection("HitFlashComponent", "float getFlashDuration()", "Gets the default flash duration in seconds.");
        LuaScriptApi::getInstance()->addClassToCollection("HitFlashComponent", "void flash(GameObject target)", "Lets the game object flash with the default colour, intensity and duration. A new flash on a flashing object starts it again.");
        LuaScriptApi::getInstance()->addClassToCollection("HitFlashComponent", "void flashWithColour(GameObject target, Vector3 colour, float intensity, float duration)",
            "Lets the game object flash with an own colour, intensity and duration in seconds.");
        LuaScriptApi::getInstance()->addClassToCollection("HitFlashComponent", "bool isFlashing(GameObject target)", "Gets whether the game object flashes right now.");

        gameObjectClass.def("getHitFlashComponent", (HitFlashComponent * (*)(GameObject*)) & getHitFlashComponent);
        gameObjectClass.def("getHitFlashComponentFromName", &getHitFlashComponentFromName);
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "HitFlashComponent getHitFlashComponent()", "Gets the HitFlashComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "HitFlashComponent getHitFlashComponentFromName(String name)", "Gets the HitFlashComponent by its component name.");

        gameObjectControllerClass.def("castHitFlashComponent", &GameObjectController::cast<HitFlashComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "HitFlashComponent castHitFlashComponent(HitFlashComponent other)", "Casts an incoming type from a function for Lua auto completion.");
    }

    bool HitFlashComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Once per game object
        return nullptr == makeStrongPtr<HitFlashComponent>(gameObject->getComponent<HitFlashComponent>());
    }

} // namespace NOWA
