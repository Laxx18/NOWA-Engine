#include "NOWAPrecompiled.h"
#include "ContactShadowComponent.h"
#include "RenderQueueEnums.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "main/AppStateManager.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"
#include "OgreHlmsManager.h"
#include "OgreHlmsUnlit.h"
#include "OgreHlmsUnlitDatablock.h"
#include "OgreItem.h"
#include "OgreMesh2.h"
#include "OgreMeshManager.h"
#include "OgreMeshManager2.h"
#include "OgreTextureGpuManager.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    namespace
    {
        // One plane mesh (1 x 1 m, normal +Y) for all spots, created once (v1 and v2 under the same name)
        const Ogre::String SHADOW_MESH_NAME = "ContactShadowPlane";
        const Ogre::String SHADOW_TEXTURE_NAME = "ContactShadow.png";
        // Metres the spot lies above the hit surface, so that it does not flicker with the ground (z fighting)
        const Ogre::Real SURFACE_LIFT = 0.02f;
        // Spot size at 'Max Height' relative to the size on the ground
        const Ogre::Real MIN_SCALE_IN_AIR = 0.5f;

        Ogre::MeshPtr getOrCreateShadowMesh(void)
        {
            // The v1 plane stays loaded: Item creation looks the v2 mesh up by name and, if it is not registered (anymore), imports it
            // again from the v1 mesh of the same name. Without the v1 mesh that lookup crashed (meshV1 nullptr in ItemFactory).
            Ogre::v1::MeshPtr planeMeshV1 = Ogre::v1::MeshManager::getSingletonPtr()->getByName(SHADOW_MESH_NAME, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
            if (true == planeMeshV1.isNull())
            {
                planeMeshV1 = Ogre::v1::MeshManager::getSingleton().createPlane(SHADOW_MESH_NAME, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, Ogre::Plane(Ogre::Vector3::UNIT_Y, 0.0f), 1.0f, 1.0f, 1, 1, true, 1, 1.0f, 1.0f,
                    Ogre::Vector3::UNIT_Z, Ogre::v1::HardwareBuffer::HBU_STATIC, Ogre::v1::HardwareBuffer::HBU_STATIC);
            }

            Ogre::MeshPtr mesh = Ogre::MeshManager::getSingletonPtr()->getByName(SHADOW_MESH_NAME, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
            if (true == mesh.isNull())
            {
                mesh = Ogre::MeshManager::getSingletonPtr()->createByImportingV1(SHADOW_MESH_NAME, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, planeMeshV1.get(), true, true, true);
            }

            return mesh;
        }
    }

    ContactShadowComponent::ContactShadowComponent() :
        GameObjectComponent(),
        name("ContactShadowComponent"),
        activated(new Variant(ContactShadowComponent::AttrActivated(), true, this->attributes)),
        sizeFactor(new Variant(ContactShadowComponent::AttrSizeFactor(), 0.9f, this->attributes)),
        darkness(new Variant(ContactShadowComponent::AttrDarkness(), 0.55f, this->attributes)),
        maxHeight(new Variant(ContactShadowComponent::AttrMaxHeight(), 3.0f, this->attributes)),
        groundCategories(new Variant(ContactShadowComponent::AttrGroundCategories(), Ogre::String("All-Player-Enemy-Weapon-Item"), this->attributes)),
        shadowDepth(new Variant(ContactShadowComponent::AttrShadowDepth(), 3.0f, this->attributes)),
        physicsActiveComponent(nullptr),
        shadowNode(nullptr),
        shadowItem(nullptr),
        shadowDatablock(nullptr),
        groundCategoryId(0),
        shadowSize(Ogre::Vector2::UNIT_SCALE),
        restDistance(-1.0f),
        heightAboveGround(-1.0f),
        currentAlpha(-1.0f),
        shadowVisible(false),
        firstPlacement(true),
        shownLogged(false)
    {
        this->activated->setDescription("If false, no spot is shown.");
        this->sizeFactor->setDescription("Size of the spot relative to the bounding box of the game object (1 = as wide and deep as the bounding box). "
                                         "Long animals with a tail or neck look better with a smaller value.");
        this->sizeFactor->setConstraints(0.05f, 5.0f);
        this->darkness->setDescription("How dark the spot is in its middle while the character stands on the ground: 0 = invisible, 1 = black.");
        this->darkness->setConstraints(0.0f, 1.0f);
        this->maxHeight->setDescription("Height in metres above the ground at which the spot is gone. Up to this height it gets fainter and smaller.");
        this->maxHeight->setConstraints(0.1f, 50.0f);
        this->groundCategories->setDescription("Categories the ray hits as ground, e.g. 'All-Player-Enemy-Weapon-Item'. The own body is always ignored. "
                                               "Used from the next start of the simulation on.");
        this->shadowDepth->setDescription("How deep the spot is along the world z axis (towards the camera) in metres, 0 = from the bounding box. The 2.5D camera looks almost "
                                          "flat over the ground, so the spot is seen very foreshortened; a deep spot still shows as a dark patch around the feet. "
                                          "Keep it smaller than the depth of the platforms (usually 4 m), else it hangs over their front edge.");
        this->shadowDepth->setConstraints(0.0f, 20.0f);
    }

    ContactShadowComponent::~ContactShadowComponent()
    {
    }

    void ContactShadowComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<ContactShadowComponent>(ContactShadowComponent::getStaticClassId(), ContactShadowComponent::getStaticClassName());
    }

    void ContactShadowComponent::initialise()
    {
    }

    void ContactShadowComponent::shutdown()
    {
    }

    void ContactShadowComponent::uninstall()
    {
    }

    void ContactShadowComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    const Ogre::String& ContactShadowComponent::getName() const
    {
        return this->name;
    }

    bool ContactShadowComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ContactShadowComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ContactShadowComponent::AttrSizeFactor())
        {
            this->sizeFactor->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.9f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ContactShadowComponent::AttrDarkness())
        {
            this->darkness->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.55f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ContactShadowComponent::AttrMaxHeight())
        {
            this->maxHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data", 3.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ContactShadowComponent::AttrGroundCategories())
        {
            this->groundCategories->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ContactShadowComponent::AttrShadowDepth())
        {
            this->shadowDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 3.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    GameObjectCompPtr ContactShadowComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        ContactShadowComponentPtr clonedCompPtr(boost::make_shared<ContactShadowComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setSizeFactor(this->sizeFactor->getReal());
        clonedCompPtr->setDarkness(this->darkness->getReal());
        clonedCompPtr->setMaxHeight(this->maxHeight->getReal());
        clonedCompPtr->setGroundCategories(this->groundCategories->getString());
        clonedCompPtr->setShadowDepth(this->shadowDepth->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool ContactShadowComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ContactShadowComponent] Init component for game object: " + this->gameObjectPtr->getName());
        return true;
    }

    void ContactShadowComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();
        this->destroyShadow();
    }

    bool ContactShadowComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->groundCategoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->groundCategories->getString());
        this->restDistance = -1.0f;
        this->heightAboveGround = -1.0f;
        this->currentAlpha = -1.0f;
        this->shadowVisible = false;
        this->firstPlacement = true;

        auto physicsActiveCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsActiveComponent>());
        if (nullptr == physicsActiveCompPtr)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ContactShadowComponent] Game object: " + this->gameObjectPtr->getName() + " has no physics active component, no contact shadow is shown.");
            this->physicsActiveComponent = nullptr;
            return true;
        }
        this->physicsActiveComponent = physicsActiveCompPtr.get();

        this->shownLogged = false;
        this->updateShadowSize();

        this->createShadow();

        return true;
    }

    bool ContactShadowComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->destroyShadow();
        this->physicsActiveComponent = nullptr;

        return true;
    }

    void ContactShadowComponent::updateShadowSize(void)
    {
        // Size on the ground from the bounding box as it stands in the world (2.5D characters only turn around the vertical axis)
        const Ogre::Vector3 size = this->gameObjectPtr->getSize();
        Ogre::Matrix3 rotation;
        this->gameObjectPtr->getOrientation().ToRotationMatrix(rotation);
        const Ogre::Real extentX = Ogre::Math::Abs(rotation[0][0]) * size.x + Ogre::Math::Abs(rotation[0][1]) * size.y + Ogre::Math::Abs(rotation[0][2]) * size.z;
        const Ogre::Real extentZ = Ogre::Math::Abs(rotation[2][0]) * size.x + Ogre::Math::Abs(rotation[2][1]) * size.y + Ogre::Math::Abs(rotation[2][2]) * size.z;
        const Ogre::Real factor = this->sizeFactor->getReal();
        this->shadowSize.x = std::max(0.3f, extentX * factor);
        if (this->shadowDepth->getReal() > 0.0f)
        {
            this->shadowSize.y = this->shadowDepth->getReal();
        }
        else
        {
            // In 2.5D the characters are long along x and thin along z, a spot that is at least half as deep as long reads better
            this->shadowSize.y = std::max(std::max(0.3f, extentZ * factor), this->shadowSize.x * 0.5f);
        }
    }

    void ContactShadowComponent::createShadow(void)
    {
        this->destroyShadow();

        if (false == Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(SHADOW_TEXTURE_NAME))
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ContactShadowComponent] Texture: '" + SHADOW_TEXTURE_NAME + "' does not exist, no contact shadow for game object: " + this->gameObjectPtr->getName());
            return;
        }

        const Ogre::String datablockName = "ContactShadow_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, datablockName, sceneManager]()
        {
            Ogre::HlmsUnlit* hlmsUnlit = static_cast<Ogre::HlmsUnlit*>(Ogre::Root::getSingletonPtr()->getHlmsManager()->getHlms(Ogre::HLMS_UNLIT));

            Ogre::HlmsUnlitDatablock* datablock = dynamic_cast<Ogre::HlmsUnlitDatablock*>(hlmsUnlit->getDatablock(datablockName));
            if (nullptr == datablock)
            {
                Ogre::HlmsMacroblock macroblock;
                macroblock.mCullMode = Ogre::CULL_NONE;
                macroblock.mDepthWrite = false;
                macroblock.mDepthCheck = true;

                Ogre::HlmsBlendblock blendblock;
                blendblock.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);

                datablock = static_cast<Ogre::HlmsUnlitDatablock*>(hlmsUnlit->createDatablock(datablockName, datablockName, macroblock, blendblock, Ogre::HlmsParamVec()));

                Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
                Ogre::TextureGpu* texture = textureManager->createOrRetrieveTexture(SHADOW_TEXTURE_NAME, Ogre::GpuPageOutStrategy::Discard, Ogre::CommonTextureTypes::Diffuse, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);

                Ogre::HlmsSamplerblock samplerblock;
                samplerblock.setAddressingMode(Ogre::TAM_CLAMP);
                datablock->setTexture(0, texture, &samplerblock);
            }

            // Black, the texture gives the soft round falloff in its alpha, the colour alpha the darkness
            datablock->setUseColour(true);
            datablock->setColour(Ogre::ColourValue(0.0f, 0.0f, 0.0f, 0.0f));
            this->shadowDatablock = datablock;

            Ogre::MeshPtr mesh = getOrCreateShadowMesh();

            this->shadowItem = sceneManager->createItem(mesh, Ogre::SCENE_DYNAMIC);
            this->shadowItem->setName("ContactShadow_" + this->gameObjectPtr->getName());
            this->shadowItem->setDatablock(this->shadowDatablock);
            this->shadowItem->setCastShadows(false);
            this->shadowItem->setQueryFlags(0 << 0);
            this->shadowItem->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_TRANSPARENT);

            this->shadowNode = sceneManager->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_DYNAMIC);
            this->shadowNode->setName("ContactShadow_" + this->gameObjectPtr->getName());
            this->shadowNode->attachObject(this->shadowItem);
            this->shadowNode->setVisible(false);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ContactShadowComponent::createShadow");
    }

    void ContactShadowComponent::destroyShadow(void)
    {
        if (nullptr == this->shadowNode && nullptr == this->shadowItem && nullptr == this->shadowDatablock)
        {
            return;
        }

        // Before the node dies, else the interpolation writes into a destroyed node
        if (nullptr != this->shadowNode)
        {
            NOWA::GraphicsModule::getInstance()->removeTrackedNode(this->shadowNode);
        }

        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        Ogre::SceneNode* node = this->shadowNode;
        Ogre::Item* item = this->shadowItem;
        Ogre::HlmsUnlitDatablock* datablock = this->shadowDatablock;

        this->shadowNode = nullptr;
        this->shadowItem = nullptr;
        this->shadowDatablock = nullptr;
        this->shadowVisible = false;

        NOWA::GraphicsModule::RenderCommand renderCommand = [sceneManager, node, item, datablock]()
        {
            if (nullptr != node)
            {
                node->detachAllObjects();
            }
            if (nullptr != item)
            {
                sceneManager->destroyItem(item);
            }
            if (nullptr != node)
            {
                sceneManager->destroySceneNode(node);
            }
            if (nullptr != datablock && true == datablock->getLinkedRenderables().empty())
            {
                datablock->getCreator()->destroyDatablock(datablock->getName());
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ContactShadowComponent::destroyShadow");
    }

    void ContactShadowComponent::setShadowVisible(bool visible)
    {
        if (visible == this->shadowVisible || nullptr == this->shadowNode)
        {
            return;
        }
        this->shadowVisible = visible;
        if (false == visible)
        {
            // Shown again (e.g. after a respawn) it jumps to its place instead of sliding there
            this->firstPlacement = true;
        }

        Ogre::SceneNode* node = this->shadowNode;
        NOWA::GraphicsModule::RenderCommand renderCommand = [node, visible]()
        {
            node->setVisible(visible);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ContactShadowComponent::setShadowVisible");
    }

    void ContactShadowComponent::setShadowAlpha(Ogre::Real alpha)
    {
        // Only when it changes noticeably, a character standing still sends nothing
        if (Ogre::Math::Abs(alpha - this->currentAlpha) < 0.01f || nullptr == this->shadowDatablock)
        {
            return;
        }
        this->currentAlpha = alpha;

        Ogre::HlmsUnlitDatablock* datablock = this->shadowDatablock;
        NOWA::GraphicsModule::RenderCommand renderCommand = [datablock, alpha]()
        {
            datablock->setColour(Ogre::ColourValue(0.0f, 0.0f, 0.0f, alpha));
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ContactShadowComponent::setShadowAlpha");
    }

    void ContactShadowComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || nullptr == this->shadowNode)
        {
            return;
        }

        if (false == this->activated->getBool() || false == this->gameObjectPtr->isVisible() || nullptr == this->physicsActiveComponent || nullptr == this->physicsActiveComponent->getBody())
        {
            this->setShadowVisible(false);
            return;
        }

        // Same direction as the ray of getContactBelow
        Ogre::Vector3 up = -this->physicsActiveComponent->getGravityDirection();
        if (up.squaredLength() < 0.000001f)
        {
            up = Ogre::Vector3::UNIT_Y;
        }
        up.normalise();

        // One ray from the body down along the gravity (the own body is ignored)
        const PhysicsActiveComponent::ContactData contact = this->physicsActiveComponent->getContactBelow(0, Ogre::Vector3::ZERO, false, this->groundCategoryId, false);
        Ogre::Vector3 normal = contact.getNormal();
        if (contact.getHeight() >= 500.0f || normal.squaredLength() > 10000.0f || normal.squaredLength() < 0.000001f)
        {
            this->heightAboveGround = -1.0f;
            this->setShadowVisible(false);
            return;
        }

        // The smallest distance ever measured is the distance while standing (body origin to feet), everything above it is the jump height
        const Ogre::Real distance = contact.getHeight();
        if (this->restDistance < 0.0f || distance < this->restDistance)
        {
            this->restDistance = distance;
        }
        this->heightAboveGround = std::max(0.0f, distance - this->restDistance);

        const Ogre::Real airFactor = Ogre::Math::Clamp(this->heightAboveGround / std::max(0.1f, this->maxHeight->getReal()), 0.0f, 1.0f);
        if (airFactor >= 1.0f)
        {
            this->setShadowVisible(false);
            return;
        }

        normal.normalise();
        // Walls and very steep slopes: the spot stays flat
        if (normal.dotProduct(up) < 0.3f)
        {
            normal = up;
        }

        const Ogre::Vector3 groundPoint = this->physicsActiveComponent->getBody()->getPosition() - up * distance;
        const Ogre::Vector3 position = groundPoint + normal * SURFACE_LIFT;
        const Ogre::Quaternion orientation = Ogre::Vector3::UNIT_Y.getRotationTo(normal);
        const Ogre::Real scaleFactor = 1.0f - (1.0f - MIN_SCALE_IN_AIR) * airFactor;
        const Ogre::Vector3 scale(this->shadowSize.x * scaleFactor, 1.0f, this->shadowSize.y * scaleFactor);

        if (true == this->firstPlacement)
        {
            // No interpolation from the origin to the first place
            NOWA::GraphicsModule::getInstance()->setNodeTransform(this->shadowNode, position, orientation, scale);
            this->firstPlacement = false;
        }
        else
        {
            NOWA::GraphicsModule::getInstance()->updateNodeTransform(this->shadowNode, position, orientation, scale);
        }

        this->setShadowAlpha(this->darkness->getReal() * (1.0f - airFactor));
        this->setShadowVisible(true);

        if (false == this->shownLogged)
        {
            this->shownLogged = true;
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ContactShadowComponent] Spot of game object: " + this->gameObjectPtr->getName() + " shown at: " + Ogre::StringConverter::toString(position) +
                                                                                   " size: " + Ogre::StringConverter::toString(scale) + " on: " + (nullptr != contact.getHitGameObject() ? contact.getHitGameObject()->getName() : Ogre::String("?")));
        }
    }

    void ContactShadowComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (ContactShadowComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (ContactShadowComponent::AttrSizeFactor() == attribute->getName())
        {
            this->setSizeFactor(attribute->getReal());
        }
        else if (ContactShadowComponent::AttrDarkness() == attribute->getName())
        {
            this->setDarkness(attribute->getReal());
        }
        else if (ContactShadowComponent::AttrMaxHeight() == attribute->getName())
        {
            this->setMaxHeight(attribute->getReal());
        }
        else if (ContactShadowComponent::AttrGroundCategories() == attribute->getName())
        {
            this->setGroundCategories(attribute->getString());
        }
        else if (ContactShadowComponent::AttrShadowDepth() == attribute->getName())
        {
            this->setShadowDepth(attribute->getReal());
        }
    }

    void ContactShadowComponent::writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", "Size Factor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->sizeFactor->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Darkness"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->darkness->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Max Height"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Ground Categories"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->groundCategories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Shadow Depth"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shadowDepth->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    void ContactShadowComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        if (false == activated)
        {
            this->setShadowVisible(false);
        }
    }

    bool ContactShadowComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void ContactShadowComponent::setSizeFactor(Ogre::Real sizeFactor)
    {
        this->sizeFactor->setValue(Ogre::Math::Clamp(sizeFactor, 0.05f, 5.0f));
        // While the simulation runs the spot follows at once
        if (nullptr != this->shadowNode)
        {
            this->updateShadowSize();
        }
    }

    Ogre::Real ContactShadowComponent::getSizeFactor(void) const
    {
        return this->sizeFactor->getReal();
    }

    void ContactShadowComponent::setDarkness(Ogre::Real darkness)
    {
        this->darkness->setValue(Ogre::Math::Clamp(darkness, 0.0f, 1.0f));
    }

    Ogre::Real ContactShadowComponent::getDarkness(void) const
    {
        return this->darkness->getReal();
    }

    void ContactShadowComponent::setMaxHeight(Ogre::Real maxHeight)
    {
        this->maxHeight->setValue(Ogre::Math::Clamp(maxHeight, 0.1f, 50.0f));
    }

    Ogre::Real ContactShadowComponent::getMaxHeight(void) const
    {
        return this->maxHeight->getReal();
    }

    void ContactShadowComponent::setGroundCategories(const Ogre::String& groundCategories)
    {
        this->groundCategories->setValue(groundCategories);
    }

    Ogre::String ContactShadowComponent::getGroundCategories(void) const
    {
        return this->groundCategories->getString();
    }

    void ContactShadowComponent::setShadowDepth(Ogre::Real shadowDepth)
    {
        this->shadowDepth->setValue(Ogre::Math::Clamp(shadowDepth, 0.0f, 20.0f));
        if (nullptr != this->shadowNode)
        {
            this->updateShadowSize();
        }
    }

    Ogre::Real ContactShadowComponent::getShadowDepth(void) const
    {
        return this->shadowDepth->getReal();
    }

    Ogre::Real ContactShadowComponent::getHeightAboveGround(void) const
    {
        return this->heightAboveGround;
    }

    // Lua registration part

    ContactShadowComponent* getContactShadowComponent(GameObject* gameObject)
    {
        return makeStrongPtr<ContactShadowComponent>(gameObject->getComponent<ContactShadowComponent>()).get();
    }

    ContactShadowComponent* getContactShadowComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<ContactShadowComponent>(gameObject->getComponentFromName<ContactShadowComponent>(name)).get();
    }

    void ContactShadowComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<ContactShadowComponent, GameObjectComponent>("ContactShadowComponent")
                .def("setActivated", &ContactShadowComponent::setActivated)
                .def("isActivated", &ContactShadowComponent::isActivated)
                .def("setSizeFactor", &ContactShadowComponent::setSizeFactor)
                .def("getSizeFactor", &ContactShadowComponent::getSizeFactor)
                .def("setDarkness", &ContactShadowComponent::setDarkness)
                .def("getDarkness", &ContactShadowComponent::getDarkness)
                .def("setMaxHeight", &ContactShadowComponent::setMaxHeight)
                .def("getMaxHeight", &ContactShadowComponent::getMaxHeight)
                .def("setGroundCategories", &ContactShadowComponent::setGroundCategories)
                .def("getGroundCategories", &ContactShadowComponent::getGroundCategories)
                .def("setShadowDepth", &ContactShadowComponent::setShadowDepth)
                .def("getShadowDepth", &ContactShadowComponent::getShadowDepth)
                .def("getHeightAboveGround", &ContactShadowComponent::getHeightAboveGround)];

        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "class inherits GameObjectComponent", ContactShadowComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "void setActivated(bool activated)", "Shows or hides the spot.");
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "bool isActivated()", "Gets whether the spot is shown.");
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "void setSizeFactor(float sizeFactor)", "Sets the size of the spot relative to the bounding box of the game object (0.05 - 5).");
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "float getSizeFactor()", "Gets the size factor.");
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "void setDarkness(float darkness)", "Sets how dark the spot is on the ground (0 = invisible, 1 = black).");
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "float getDarkness()", "Gets the darkness.");
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "void setMaxHeight(float maxHeight)", "Sets the height in metres above the ground at which the spot is gone.");
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "float getMaxHeight()", "Gets the max height.");
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "void setGroundCategories(String groundCategories)", "Sets the categories the ray hits as ground. Used from the next start of the simulation on.");
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "String getGroundCategories()", "Gets the ground categories.");
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "void setShadowDepth(float shadowDepth)", "Sets how deep the spot is along the world z axis in metres (0 = from the bounding box).");
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "float getShadowDepth()", "Gets the shadow depth.");
        LuaScriptApi::getInstance()->addClassToCollection("ContactShadowComponent", "float getHeightAboveGround()", "Gets the height of the character above the ground of the last frame (0 = on the ground, -1 = no ground found).");

        gameObjectClass.def("getContactShadowComponent", (ContactShadowComponent * (*)(GameObject*)) & getContactShadowComponent);
        gameObjectClass.def("getContactShadowComponentFromName", &getContactShadowComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ContactShadowComponent getContactShadowComponent()", "Gets the ContactShadowComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ContactShadowComponent getContactShadowComponentFromName(String name)", "Gets the ContactShadowComponent by its component name.");

        gameObjectControllerClass.def("castContactShadowComponent", &GameObjectController::cast<ContactShadowComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "ContactShadowComponent castContactShadowComponent(ContactShadowComponent other)", "Casts an incoming type from a function for Lua auto completion.");
    }

    bool ContactShadowComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Needs a physics active component (or a derived one), once per game object
        auto physicsActiveCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PhysicsActiveComponent>());
        auto existingCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<ContactShadowComponent>());
        return nullptr != physicsActiveCompPtr && nullptr == existingCompPtr;
    }

} // namespace NOWA
