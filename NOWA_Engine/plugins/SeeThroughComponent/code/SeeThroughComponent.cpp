#include "NOWAPrecompiled.h"
#include "SeeThroughComponent.h"
#include "OgreHlmsManager.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreItem.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    SeeThroughComponent::SeeThroughComponent() :
        GameObjectComponent(),
        name("SeeThroughComponent"),
        activated(new Variant(SeeThroughComponent::AttrActivated(), true, this->attributes)),
        transparency(new Variant(SeeThroughComponent::AttrTransparency(), 0.8f, this->attributes)),
        categories(new Variant(SeeThroughComponent::AttrCategories(), Ogre::String("Player"), this->attributes)),
        fadeTime(new Variant(SeeThroughComponent::AttrFadeTime(), 0.25f, this->attributes)),
        margin(new Variant(SeeThroughComponent::AttrMargin(), 0.05f, this->attributes)),
        onlyInFront(new Variant(SeeThroughComponent::AttrOnlyInFront(), true, this->attributes)),
        categoryId(0),
        amount(0.0f),
        localMinimum(Ogre::Vector3::ZERO),
        localMaximum(Ogre::Vector3::ZERO),
        boundsValid(false),
        fadedItem(nullptr),
        warmupFrames(0),
        warmupAabbChanged(false)
    {
        this->activated->setDescription("If false, the game object stays opaque (fades back, if it was transparent).");
        this->transparency->setDescription("How transparent the game object gets: 0.8 = 80 percent transparent, 1 = invisible.");
        this->transparency->setConstraints(0.0f, 1.0f);
        this->categories->setDescription("Categories of the game objects, which make this one transparent, e.g. 'Player' or 'Player+Enemy'.");
        this->fadeTime->setDescription("Seconds for fading in and out. 0 = at once.");
        this->fadeTime->setConstraints(0.0f, 10.0f);
        this->margin->setDescription("Extra metres around the bounding box (X and Y), so the object does not flicker while the target stands at its edge. "
                                     "Negative values shrink the box, e.g. for a tree whose bounding box is much wider than its trunk.");
        this->margin->setConstraints(-10.0f, 10.0f);
        this->onlyInFront->setDescription("If true, the game object only fades, if its bounding box reaches in front of the target (towards the camera, +Z). "
                                          "Background decoration behind the player stays opaque.");
    }

    SeeThroughComponent::~SeeThroughComponent()
    {
    }

    void SeeThroughComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<SeeThroughComponent>(SeeThroughComponent::getStaticClassId(), SeeThroughComponent::getStaticClassName());
    }

    void SeeThroughComponent::initialise()
    {
    }

    void SeeThroughComponent::shutdown()
    {
    }

    void SeeThroughComponent::uninstall()
    {
    }

    void SeeThroughComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    const Ogre::String& SeeThroughComponent::getName() const
    {
        return this->name;
    }

    bool SeeThroughComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == SeeThroughComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == SeeThroughComponent::AttrTransparency())
        {
            this->transparency->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.8f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == SeeThroughComponent::AttrCategories())
        {
            this->categories->setValue(XMLConverter::getAttrib(propertyElement, "data", "Player"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == SeeThroughComponent::AttrFadeTime())
        {
            this->fadeTime->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.25f), 0.0f, 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == SeeThroughComponent::AttrMargin())
        {
            this->margin->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.05f), -10.0f, 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == SeeThroughComponent::AttrOnlyInFront())
        {
            this->onlyInFront->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    GameObjectCompPtr SeeThroughComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        SeeThroughComponentPtr clonedCompPtr(boost::make_shared<SeeThroughComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setTransparency(this->transparency->getReal());
        clonedCompPtr->setCategories(this->categories->getString());
        clonedCompPtr->setFadeTime(this->fadeTime->getReal());
        clonedCompPtr->setMargin(this->margin->getReal());
        clonedCompPtr->setOnlyInFront(this->onlyInFront->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool SeeThroughComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[SeeThroughComponent] Init component for game object: " + this->gameObjectPtr->getName());
        return true;
    }

    void SeeThroughComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();
        this->restoreAtOnce();
    }

    bool SeeThroughComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->categoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->categories->getString());
        this->amount = 0.0f;
        this->warmupFrames = 0;
        this->readLocalBounds();

        if (true == this->boundsValid)
        {
            // Shader warm up, see warmupFrames. Almost opaque (alpha 0.999), so nobody sees it.
            this->warmupFrames = 4;
            const Ogre::Real transparency = this->transparency->getReal();
            GraphicsModule::RenderCommand renderCommand = [this, transparency]()
            {
                Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
                if (nullptr == item)
                {
                    return;
                }
                if (false == this->warmupAabbChanged)
                {
                    this->warmupOriginalAabb = item->getLocalAabb();
                    this->warmupAabbChanged = true;
                }
                // Never culled while warming up: the vertex shader puts it off screen anyway, the shaders get compiled.
                item->setLocalAabb(Ogre::Aabb(this->warmupOriginalAabb.mCenter, Ogre::Vector3(100000.0f)));
                this->applyInternal(0.001f / std::max(transparency, 0.001f), transparency);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "SeeThroughComponent::warmup");
        }

        return true;
    }

    bool SeeThroughComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        // Back to the original datablocks at once, the editor shows the game object opaque
        this->restoreAtOnce();

        return true;
    }

    void SeeThroughComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating)
        {
            return;
        }

        // Shader warm up after connect: some logic frames (= a few rendered frames) faded, then back, unless the target is behind already.
        if (this->warmupFrames > 0)
        {
            --this->warmupFrames;
            if (0 == this->warmupFrames)
            {
                GraphicsModule::RenderCommand renderCommand = [this]()
                {
                    Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
                    if (true == this->warmupAabbChanged && nullptr != item)
                    {
                        item->setLocalAabb(this->warmupOriginalAabb);
                    }
                    this->warmupAabbChanged = false;
                    this->restoreInternal(false);
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "SeeThroughComponent::warmupEnd");
                this->amount = 0.0f;
            }
            return;
        }

        const bool behind = true == this->activated->getBool() && true == this->isTargetBehind();
        const Ogre::Real fadeTime = this->fadeTime->getReal();

        Ogre::Real newAmount = this->amount;
        if (fadeTime <= 0.0f)
        {
            newAmount = true == behind ? 1.0f : 0.0f;
        }
        else
        {
            newAmount = Ogre::Math::Clamp(newAmount + (true == behind ? dt : -dt) / fadeTime, 0.0f, 1.0f);
        }

        if (newAmount != this->amount)
        {
            this->amount = newAmount;
            this->applyAmount(newAmount);
        }
    }

    void SeeThroughComponent::readLocalBounds(void)
    {
        this->boundsValid = false;

        Ogre::Aabb localAabb;
        bool hasItem = false;

        GraphicsModule::RenderCommand renderCommand = [this, &localAabb, &hasItem]()
        {
            Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
            if (nullptr != item)
            {
                localAabb = item->getLocalAabb();
                hasItem = true;
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "SeeThroughComponent::readLocalBounds");

        if (false == hasItem || localAabb.getSize().squaredLength() <= 0.0f)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SeeThroughComponent] Game object: " + this->gameObjectPtr->getName() + " has no item, so it can not get transparent.");
            return;
        }

        this->localMinimum = localAabb.getMinimum();
        this->localMaximum = localAabb.getMaximum();
        this->boundsValid = true;
    }

    bool SeeThroughComponent::isTargetBehind(void) const
    {
        if (0 == this->categoryId || false == this->boundsValid)
        {
            return false;
        }

        // World bounding box from the 8 corners of the local one, so a rotated or scaled game object works too (logic thread transform)
        const Ogre::Vector3 position = this->gameObjectPtr->getPosition();
        const Ogre::Quaternion orientation = this->gameObjectPtr->getOrientation();
        const Ogre::Vector3 scale = this->gameObjectPtr->getScale();

        Ogre::Vector3 worldMinimum(std::numeric_limits<Ogre::Real>::max());
        Ogre::Vector3 worldMaximum(-std::numeric_limits<Ogre::Real>::max());
        for (unsigned int corner = 0; corner < 8; ++corner)
        {
            const Ogre::Vector3 local((corner & 1) ? this->localMaximum.x : this->localMinimum.x, (corner & 2) ? this->localMaximum.y : this->localMinimum.y, (corner & 4) ? this->localMaximum.z : this->localMinimum.z);
            const Ogre::Vector3 world = position + orientation * (local * scale);
            worldMinimum.makeFloor(world);
            worldMaximum.makeCeil(world);
        }

        const Ogre::Real margin = this->margin->getReal();
        const bool onlyInFront = this->onlyInFront->getBool();

        auto isInside = [&](const Ogre::Vector3& point) -> bool
        {
            return point.x > worldMinimum.x - margin && point.x < worldMaximum.x + margin && point.y > worldMinimum.y - margin && point.y < worldMaximum.y + margin;
        };

        const auto gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromCategoryId(this->categoryId);
        for (const auto& targetGameObjectPtr : gameObjects)
        {
            if (nullptr == targetGameObjectPtr || targetGameObjectPtr.get() == this->gameObjectPtr.get())
            {
                continue;
            }

            const Ogre::Vector3 feet = targetGameObjectPtr->getPosition();

            // The camera looks along -Z: a bounding box, which ends behind the target, can not hide it
            if (true == onlyInFront && worldMaximum.z < feet.z)
            {
                continue;
            }

            // The feet and the middle of the body: half covered is enough
            const Ogre::Vector3 middle = feet + Ogre::Vector3(0.0f, targetGameObjectPtr->getSize().y * 0.5f, 0.0f);
            if (true == isInside(feet + Ogre::Vector3(0.0f, 0.1f, 0.0f)) || true == isInside(middle))
            {
                return true;
            }
        }
        return false;
    }

    void SeeThroughComponent::applyAmount(Ogre::Real amount)
    {
        const Ogre::Real transparency = this->transparency->getReal();
        GraphicsModule::RenderCommand renderCommand = [this, amount, transparency]()
        {
            this->applyInternal(amount, transparency);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "SeeThroughComponent::applyAmount");
    }

    void SeeThroughComponent::restoreAtOnce(void)
    {
        this->amount = 0.0f;
        this->warmupFrames = 0;
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
            if (true == this->warmupAabbChanged && nullptr != item)
            {
                item->setLocalAabb(this->warmupOriginalAabb);
            }
            this->warmupAabbChanged = false;
            this->restoreInternal(true);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "SeeThroughComponent::restoreAtOnce");
    }

    void SeeThroughComponent::applyInternal(Ogre::Real amount, Ogre::Real transparency)
    {
        // RUNS ON RENDER THREAD!
        if (amount <= 0.0f)
        {
            this->restoreInternal(false);
            return;
        }

        Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
        if (nullptr == item)
        {
            return;
        }

        // The item has been replaced meanwhile (e.g. a procedural mesh was rebuilt): it has the originals again, start anew
        if (item != this->fadedItem && false == this->originalDatablocks.empty())
        {
            this->restoreInternal(false);
        }

        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();

        // First time: an own clone of every sub item datablock, the originals are shared by many game objects
        if (true == this->originalDatablocks.empty())
        {
            this->fadedItem = item;
            const size_t subItemCount = item->getNumSubItems();
            for (size_t i = 0; i < subItemCount; ++i)
            {
                Ogre::SubItem* subItem = item->getSubItem(i);
                Ogre::HlmsDatablock* original = subItem->getDatablock();
                Ogre::String cloneName;

                Ogre::HlmsPbsDatablock* originalPbs = dynamic_cast<Ogre::HlmsPbsDatablock*>(original);
                if (nullptr != originalPbs)
                {
                    cloneName = "SeeThroughComponent_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(this->index) + "_" + Ogre::StringConverter::toString(i);
                    Ogre::HlmsDatablock* clone = hlmsManager->getDatablockNoDefault(cloneName);
                    if (nullptr == clone)
                    {
                        clone = originalPbs->clone(cloneName);
                    }
                    subItem->setDatablock(clone);
                }

                this->originalDatablocks.push_back(original);
                this->cloneNames.push_back(cloneName);
            }
        }

        // Fade: the whole surface incl. specular gets transparent. Rendered after the opaque objects, so the target behind stays visible.
        const Ogre::Real alpha = Ogre::Math::Clamp(1.0f - transparency * amount, 0.0f, 1.0f);
        for (const Ogre::String& cloneName : this->cloneNames)
        {
            if (true == cloneName.empty())
            {
                continue;
            }
            Ogre::HlmsPbsDatablock* clone = dynamic_cast<Ogre::HlmsPbsDatablock*>(hlmsManager->getDatablockNoDefault(cloneName));
            if (nullptr != clone)
            {
                clone->setTransparency(alpha, Ogre::HlmsPbsDatablock::Fade);
            }
        }
    }

    void SeeThroughComponent::restoreInternal(bool destroyClones)
    {
        // RUNS ON RENDER THREAD!
        if (false == this->originalDatablocks.empty())
        {
            // Only the item, which got the clones. A replaced item already has its originals.
            Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
            if (nullptr != item && item == this->fadedItem)
            {
                const size_t subItemCount = std::min(item->getNumSubItems(), this->originalDatablocks.size());
                for (size_t i = 0; i < subItemCount; ++i)
                {
                    if (nullptr != this->originalDatablocks[i] && false == this->cloneNames[i].empty())
                    {
                        item->getSubItem(i)->setDatablock(this->originalDatablocks[i]);
                    }
                }
            }

            this->originalDatablocks.clear();
            this->cloneNames.clear();
            this->fadedItem = nullptr;
        }

        if (true == destroyClones)
        {
            this->destroyClonesInternal();
        }
    }

    void SeeThroughComponent::destroyClonesInternal(void)
    {
        // RUNS ON RENDER THREAD! The names are the ones of applyInternal; the clones outlive restoreInternal(false), so they are looked up by name.
        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();
        const Ogre::String prefix = "SeeThroughComponent_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(this->index) + "_";
        size_t subItemCount = 64;
        Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
        if (nullptr != item)
        {
            subItemCount = std::max(subItemCount, item->getNumSubItems());
        }
        for (size_t i = 0; i < subItemCount; ++i)
        {
            const Ogre::String cloneName = prefix + Ogre::StringConverter::toString(i);
            Ogre::HlmsDatablock* clone = hlmsManager->getDatablockNoDefault(cloneName);
            if (nullptr != clone && true == clone->getLinkedRenderables().empty())
            {
                clone->getCreator()->destroyDatablock(cloneName);
            }
        }
    }

    void SeeThroughComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (SeeThroughComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (SeeThroughComponent::AttrTransparency() == attribute->getName())
        {
            this->setTransparency(attribute->getReal());
        }
        else if (SeeThroughComponent::AttrCategories() == attribute->getName())
        {
            this->setCategories(attribute->getString());
        }
        else if (SeeThroughComponent::AttrFadeTime() == attribute->getName())
        {
            this->setFadeTime(attribute->getReal());
        }
        else if (SeeThroughComponent::AttrMargin() == attribute->getName())
        {
            this->setMargin(attribute->getReal());
        }
        else if (SeeThroughComponent::AttrOnlyInFront() == attribute->getName())
        {
            this->setOnlyInFront(attribute->getBool());
        }
    }

    void SeeThroughComponent::writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(SeeThroughComponent::AttrActivated().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(SeeThroughComponent::AttrTransparency().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->transparency->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(SeeThroughComponent::AttrCategories().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->categories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(SeeThroughComponent::AttrFadeTime().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fadeTime->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(SeeThroughComponent::AttrMargin().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->margin->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(SeeThroughComponent::AttrOnlyInFront().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->onlyInFront->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    void SeeThroughComponent::setActivated(bool activated)
    {
        // Switched off: update() fades the game object back to opaque
        this->activated->setValue(activated);
    }

    bool SeeThroughComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void SeeThroughComponent::setTransparency(Ogre::Real transparency)
    {
        this->transparency->setValue(Ogre::Math::Clamp(transparency, 0.0f, 1.0f));
        // Already faded: show the new value at once
        if (this->amount > 0.0f)
        {
            this->applyAmount(this->amount);
        }
    }

    Ogre::Real SeeThroughComponent::getTransparency(void) const
    {
        return this->transparency->getReal();
    }

    void SeeThroughComponent::setCategories(const Ogre::String& categories)
    {
        this->categories->setValue(categories);
        if (nullptr != this->gameObjectPtr && nullptr != AppStateManager::getSingletonPtr()->getGameObjectController())
        {
            this->categoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(categories);
        }
    }

    Ogre::String SeeThroughComponent::getCategories(void) const
    {
        return this->categories->getString();
    }

    void SeeThroughComponent::setFadeTime(Ogre::Real fadeTime)
    {
        this->fadeTime->setValue(Ogre::Math::Clamp(fadeTime, 0.0f, 10.0f));
    }

    Ogre::Real SeeThroughComponent::getFadeTime(void) const
    {
        return this->fadeTime->getReal();
    }

    void SeeThroughComponent::setMargin(Ogre::Real margin)
    {
        this->margin->setValue(Ogre::Math::Clamp(margin, -10.0f, 10.0f));
    }

    Ogre::Real SeeThroughComponent::getMargin(void) const
    {
        return this->margin->getReal();
    }

    void SeeThroughComponent::setOnlyInFront(bool onlyInFront)
    {
        this->onlyInFront->setValue(onlyInFront);
    }

    bool SeeThroughComponent::getOnlyInFront(void) const
    {
        return this->onlyInFront->getBool();
    }

    bool SeeThroughComponent::isSeeThroughActive(void) const
    {
        return this->amount > 0.0f;
    }

    // Lua registration part

    SeeThroughComponent* getSeeThroughComponent(GameObject* gameObject)
    {
        return makeStrongPtr<SeeThroughComponent>(gameObject->getComponent<SeeThroughComponent>()).get();
    }

    SeeThroughComponent* getSeeThroughComponentFromIndex(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<SeeThroughComponent>(gameObject->getComponentWithOccurrence<SeeThroughComponent>(occurrenceIndex)).get();
    }

    SeeThroughComponent* getSeeThroughComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<SeeThroughComponent>(gameObject->getComponentFromName<SeeThroughComponent>(name)).get();
    }

    void SeeThroughComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<SeeThroughComponent, GameObjectComponent>("SeeThroughComponent")
                .def("setActivated", &SeeThroughComponent::setActivated)
                .def("isActivated", &SeeThroughComponent::isActivated)
                .def("setTransparency", &SeeThroughComponent::setTransparency)
                .def("getTransparency", &SeeThroughComponent::getTransparency)
                .def("setCategories", &SeeThroughComponent::setCategories)
                .def("getCategories", &SeeThroughComponent::getCategories)
                .def("setFadeTime", &SeeThroughComponent::setFadeTime)
                .def("getFadeTime", &SeeThroughComponent::getFadeTime)
                .def("setMargin", &SeeThroughComponent::setMargin)
                .def("getMargin", &SeeThroughComponent::getMargin)
                .def("setOnlyInFront", &SeeThroughComponent::setOnlyInFront)
                .def("getOnlyInFront", &SeeThroughComponent::getOnlyInFront)
                .def("isSeeThroughActive", &SeeThroughComponent::isSeeThroughActive)];

        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "class inherits GameObjectComponent", SeeThroughComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "void setActivated(bool activated)", "If false, the game object stays opaque (fades back, if it was transparent).");
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "bool isActivated()", "Gets whether the component is activated.");
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "void setTransparency(float transparency)", "How transparent the game object gets: 0.8 = 80 percent transparent, 1 = invisible.");
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "float getTransparency()", "Gets the transparency.");
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "void setCategories(string categories)", "Categories of the game objects, which make this one transparent, e.g. 'Player+Enemy'.");
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "string getCategories()", "Gets the categories.");
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "void setFadeTime(float seconds)", "Seconds for fading in and out. 0 = at once.");
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "float getFadeTime()", "Gets the fade time in seconds.");
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "void setMargin(float margin)", "Extra metres around the bounding box (X and Y). Negative values shrink it.");
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "float getMargin()", "Gets the margin.");
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "void setOnlyInFront(bool onlyInFront)", "If true, only fades, if the bounding box reaches in front of the target (+Z).");
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "bool getOnlyInFront()", "Gets whether only in front counts.");
        LuaScriptApi::getInstance()->addClassToCollection("SeeThroughComponent", "bool isSeeThroughActive()", "Gets whether the game object is (partly) transparent right now.");

        gameObjectClass.def("getSeeThroughComponent", (SeeThroughComponent * (*)(GameObject*)) & getSeeThroughComponent);
        gameObjectClass.def("getSeeThroughComponentFromIndex", (SeeThroughComponent * (*)(GameObject*, unsigned int)) & getSeeThroughComponentFromIndex);
        gameObjectClass.def("getSeeThroughComponentFromName", &getSeeThroughComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "SeeThroughComponent getSeeThroughComponent()", "Gets the component. This can be used if the game object has this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "SeeThroughComponent getSeeThroughComponentFromIndex(unsigned int occurrenceIndex)",
            "Gets the component by the given occurence index, since a game object may this component maybe several times.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "SeeThroughComponent getSeeThroughComponentFromName(string name)", "Gets the component from name.");

        gameObjectControllerClass.def("castSeeThroughComponent", &GameObjectController::cast<SeeThroughComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "SeeThroughComponent castSeeThroughComponent(SeeThroughComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool SeeThroughComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Needs an item for the datablocks, once per game object
        if (nullptr == gameObject->getMovableObjectUnsafe<Ogre::Item>())
        {
            return false;
        }
        auto existingCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<SeeThroughComponent>());
        return nullptr == existingCompPtr;
    }

} // namespace NOWA
