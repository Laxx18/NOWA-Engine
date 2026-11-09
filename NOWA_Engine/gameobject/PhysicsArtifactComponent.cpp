#include "NOWAPrecompiled.h"
#include "PhysicsArtifactComponent.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "utilities/XMLConverter.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    PhysicsArtifactComponent::PhysicsArtifactComponent()
        : PhysicsComponent(),
        collisionMode(COLLISION_TREE),
        serialize(new Variant(PhysicsArtifactComponent::AttrSerialize(), false, this->attributes))
    {
        // Attention: formerly hidden, every artifact was a tree collision of all triangles. A very complex mesh (e.g. the doors Door_41_* in
        // Level17) costs a lot of memory and contact time that way. "Box" takes the bounding box of the mesh instead.
        std::vector<Ogre::String> data = {"Tree", "Box"};
        this->collisionType->setValue(data);
        this->collisionType->setListSelectedValue("Tree");
        this->collisionType->setDescription("Tree: the exact collision of all triangles of the mesh (default). Box: a box around the bounding box of the mesh, "
                                            "much cheaper for complex meshes (doors, statues, decoration) where the exact shape does not matter.");
        this->mass->setValue(10000.0f);
        this->mass->setDescription("Mass for physics artifact component can be used, when this component is the gravity source, else mass has no meaning and can be anything.");

        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &PhysicsArtifactComponent::handleGameObjectChanged), NOWA::EventDataGeometryChanged::getStaticEventType());
    }

    PhysicsArtifactComponent::~PhysicsArtifactComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsArtifactComponent] Destructor physics artifact component for game object: " + this->gameObjectPtr->getName());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &PhysicsArtifactComponent::handleGameObjectChanged), NOWA::EventDataGeometryChanged::getStaticEventType());
    }

    void PhysicsArtifactComponent::handleGameObjectChanged(NOWA::EventDataPtr eventData)
    {
        boost::shared_ptr<NOWA::EventDataGeometryChanged> castEventData = boost::static_pointer_cast<NOWA::EventDataGeometryChanged>(eventData);

        // Event not for this state
        if (this->gameObjectPtr->getId() != castEventData->getGameObjectId())
        {
            // Not for this game object
            return;
        }

        if (nullptr != this->physicsBody)
        {
            this->destroyBody();
            // this->destroyCollision();
        }
        // Must overwrite the collision file
        this->reCreateCollision(true);
    }

    bool PhysicsArtifactComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Mass")
        {
            this->mass->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Serialize")
        {
            this->serialize->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PhysicsComponent::AttrCollidable())
        {
            this->collidable->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Older scenes do not have it: Tree, as before.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CollisionType")
        {
            this->collisionType->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "Tree"));
            propertyElement = propertyElement->next_sibling("property");
        }

        // Snapshot loaded, game object pointer should exist, set transform
        if (nullptr != this->gameObjectPtr)
        {
            bool oldIsDynamic = this->gameObjectPtr->isDynamic();
            this->gameObjectPtr->setDynamic(true);
            Ogre::Vector3 position = this->gameObjectPtr->getPosition();
            Ogre::Quaternion orientation = this->gameObjectPtr->getOrientation();
            // This must be done this way, because pos, orientation must be set at once, else orientation will be the old one
            if (nullptr != this->physicsBody)
            {
                this->setPosition(position);
                this->setOrientation(orientation);
            }
            this->gameObjectPtr->setDynamic(oldIsDynamic);
        }

        return true;
    }

    GameObjectCompPtr PhysicsArtifactComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PhysicsArtifactCompPtr clonedCompPtr(boost::make_shared<PhysicsArtifactComponent>());

        // clonedCompPtr->setCollisionType(this->collisionType->getListSelectedValue());
        clonedCompPtr->setMass(this->mass->getReal());
        // Bug in newton, setting afterwards collidable to true, will not work, hence do not clone this property
        // clonedCompPtr->setCollidable(this->collidable->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCollidable(this->collidable->getBool());
        clonedCompPtr->setSerialize(this->serialize->getBool());
        // No body yet, so this only sets the value (reCreateCollision returns without a body).
        clonedCompPtr->setCollisionType(this->collisionType->getListSelectedValue());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool PhysicsArtifactComponent::postInit(void)
    {
        bool success = PhysicsComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsArtifactComponent] Init physics artifact component for game object: " + this->gameObjectPtr->getName());

        if (!this->createStaticBody())
        {
            return false;
        }

        this->physicsBody->setType(gameObjectPtr->getCategoryId());

        const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), this->ogreNewt);
        this->physicsBody->setMaterialGroupID(materialId);

        return success;
    }

    void PhysicsArtifactComponent::actualizeValue(Variant* attribute)
    {
        PhysicsComponent::actualizeValue(attribute);

        if (GameObject::AttrClampY() == attribute->getName())
        {
            // Clamp physics y coordinate, if activated and something to clamp to
            this->setPosition(this->physicsBody->getPosition().x, this->gameObjectPtr->getSceneNode()->getPosition().y, this->physicsBody->getPosition().z);
        }
        else if (PhysicsComponent::AttrMass() == attribute->getName())
        {
            this->mass->setValue(attribute->getReal());
        }
        else if (PhysicsArtifactComponent::AttrSerialize() == attribute->getName())
        {
            this->setSerialize(attribute->getBool());
        }
        else if (PhysicsComponent::AttrCollisionType() == attribute->getName())
        {
            // Rebuilds the collision of the existing body, see reCreateCollision.
            this->setCollisionType(attribute->getListSelectedValue());
        }
    }

    void PhysicsArtifactComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Mass"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->mass->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Serialize"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->serialize->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, PhysicsComponent::AttrCollidable())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->collidable->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CollisionType"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->collisionType->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);
    }

    bool PhysicsArtifactComponent::isBoxCollision(void) const
    {
        return "Box" == this->collisionType->getListSelectedValue();
    }

    OgreNewt::CollisionPtr PhysicsArtifactComponent::createBoxCollision(Ogre::Item* item)
    {
        // The collision lives in the frame of the body (= node), so the size and the center of the mesh bounding box are scaled, not rotated.
        // The current scale of the node (also after scaling in the editor), like the tree collision takes it from the item.
        Ogre::Vector3 scale = this->initialScale;
        if (nullptr != item->getParentSceneNode())
        {
            scale = item->getParentSceneNode()->getScale();
        }
        const Ogre::Aabb aabb = item->getMesh()->getAabb();
        Ogre::Vector3 size = aabb.getSize() * scale;
        Ogre::Vector3 center = aabb.mCenter * scale;
        if (Ogre::StringUtil::match(item->getMesh()->getName(), "Plane*", true))
        {
            size.y = 0.001f;
        }
        // Newton does not like a box without thickness.
        size.x = std::max(size.x, 0.001f);
        size.y = std::max(size.y, 0.001f);
        size.z = std::max(size.z, 0.001f);
        return OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::Box(this->ogreNewt, size, this->gameObjectPtr->getCategoryId(), Ogre::Quaternion::IDENTITY, center));
    }

    void PhysicsArtifactComponent::showDebugData(void)
    {
        GameObjectComponent::showDebugData();
        if (nullptr != this->physicsBody)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->physicsBody->showDebugCollision(!this->gameObjectPtr->isDynamic(), this->bShowDebugData);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::showDebugData");
        }
    }

    Ogre::String PhysicsArtifactComponent::getClassName(void) const
    {
        return "PhysicsArtifactComponent";
    }

    Ogre::String PhysicsArtifactComponent::getParentClassName(void) const
    {
        return "PhysicsComponent";
    }

    bool PhysicsArtifactComponent::createStaticBody(void)
    {
        Ogre::String name = this->gameObjectPtr->getName();
        // Body has already been created, do not do it twice!
        if (nullptr != this->physicsBody)
        {
            return true;
        }

        if (nullptr == this->ogreNewt)
        {
            this->ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();
        }

        this->initialPosition = this->gameObjectPtr->getSceneNode()->getPosition();
        this->initialScale = this->gameObjectPtr->getSceneNode()->getScale();
        this->initialOrientation = this->gameObjectPtr->getSceneNode()->getOrientation();
        Ogre::String meshName;

        // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
        //     "[DIAG][PhysicsArtifactComponent] createStaticBody: node='" + name + "' scale=" + Ogre::StringConverter::toString(this->initialScale) + " pos=" + Ogre::StringConverter::toString(this->initialPosition));

        // Collision for static objects
        OgreNewt::CollisionPtr staticCollision;

        Ogre::Item* boxItem = true == this->isBoxCollision() ? this->gameObjectPtr->getMovableObject<Ogre::Item>() : nullptr;
        if (nullptr != boxItem)
        {
            // Collision Type Box: never serialized, a box is created in no time.
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, boxItem, &staticCollision]()
            {
                staticCollision = this->createBoxCollision(boxItem);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::createBoundingBoxCollision");
        }
        else if (false == this->serialize->getBool())
        {
            Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
            if (nullptr != item)
            {
                meshName = item->getMesh()->getName();
                if (Ogre::StringUtil::match(meshName, "Plane*", true))
                {
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this, item, &staticCollision]()
                    {
                        // if the mesh name is a plane, the tree collision does not work, so use box
                        Ogre::Vector3 size = item->getMesh()->getAabb().getSize() * this->initialScale;
                        size.y = 0.001f;
                        staticCollision = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::Box(this->ogreNewt, size, this->gameObjectPtr->getCategoryId(), Ogre::Quaternion::IDENTITY, Ogre::Vector3::ZERO));
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::createBoxCollision");
                    // Causes crash, when deleted all bodies!, something is wrong with that!
                    // this->ogreNewt->AddSceneCollision(staticCollision, 0);
                }
                else
                {
                    // Build TreeCollision on the render thread so that all pending
                    // immutable buffer uploads (e.g. from PlanetTerraComponent) are
                    // committed before vao->mapAsyncTickets() is called inside the
                    // TreeCollision ctor. Calling mapAsyncTickets with pending uploads
                    // forces an immediate flush and logs the D3D11 performance warning.
                    // enqueueAndWait guarantees the render thread has processed its
                    // queue before we read back vertex data.
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this, item, &staticCollision]()
                    {
                        staticCollision = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::TreeCollision(this->ogreNewt, item, true, this->gameObjectPtr->getCategoryId()));
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::createTreeCollision");
                    // this->ogreNewt->AddSceneCollision(staticCollision, 0);
                }
            }
            else
            {
                // Foliage type?
            }
        }
        else
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, &staticCollision]()
            {
                Ogre::String projectFilePath = Core::getSingletonPtr()->getCurrentProjectPath();
                staticCollision = OgreNewt::CollisionPtr(this->serializeTreeCollision(projectFilePath, this->gameObjectPtr->getCategoryId()));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::serializeTreeCollision");
        }

        if (nullptr == staticCollision)
        {
            // Foliage type, it uses this component later and set compound stuff
            staticCollision = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::Null(this->ogreNewt));
        }

        // Non movable bodies are kinematic!
        this->physicsBody = new OgreNewt::Body(this->ogreNewt, this->gameObjectPtr->getSceneManager(), staticCollision, true);
        NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->registerRenderCallbackForBody(this->physicsBody);

        // Its prohibited to set mass for non movable bodies!

        this->physicsBody->setUserData(OgreNewt::Any(dynamic_cast<PhysicsComponent*>(this)));
        this->physicsBody->setCollidable(this->collidable->getBool());
        this->physicsBody->attachNode(this->gameObjectPtr->getSceneNode());

        this->setPosition(this->initialPosition);
        this->setOrientation(this->initialOrientation);

        // Artifact body should always sleep?
        this->physicsBody->setAutoSleep(1);
        // Not required, since artifact does not move

        // Object will not be moved frequently
        // this->gameObjectPtr->setDynamic(false); // Am I shit? Let the designer choose, because else an object with artifact collision can be no more moved!

        this->gameObjectPtr->setDynamic(false);
        this->gameObjectPtr->getAttribute(GameObject::AttrDynamic())->setVisible(false);

        return true;
    }

    bool PhysicsArtifactComponent::reCreateBodyForItem(Ogre::Item* item)
    {
        if (nullptr == item)
        {
            return nullptr != this->physicsBody;
        }

        if (nullptr == this->ogreNewt)
        {
            this->ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();
        }

        // Step 1: tear the old body down completely. Unlike reCreateCollision, which keeps the
        // body and swaps only its collision, the body is rebuilt here - mirroring
        // PhysicsActiveComponent::reCreateDynamicBodyForItem. reCreateCollision's early
        // "return if no body" is deliberately NOT copied: this is also the path that gives a
        // component its first body after an item swap, so bailing out when there is none would
        // defeat the point.
        this->destroyCollision();
        this->destroyBody();

        // Step 2: build the collision from the PASSED item, on the render thread.
        //
        // The render-thread hop is not optional and not about thread affinity as such: the
        // TreeCollision constructor calls vao->mapAsyncTickets() internally, and doing that
        // while immutable buffer uploads are still pending forces an immediate flush and logs
        // the D3D11 performance warning. enqueueAndWait guarantees the render thread has
        // drained its queue first - the same reasoning as in createStaticBody.
        OgreNewt::CollisionPtr staticCollision;

        const Ogre::String meshName = item->getMesh()->getName();

        if (true == this->isBoxCollision())
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, item, &staticCollision]()
            {
                staticCollision = this->createBoxCollision(item);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::reCreateBoundingBoxCollisionForItem");
        }
        else if (Ogre::StringUtil::match(meshName, "Plane*", true))
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, item, &staticCollision]()
            {
                // TreeCollision does not work for a plane, so use a flattened box - same
                // special case as createStaticBody.
                Ogre::Vector3 size = item->getMesh()->getAabb().getSize() * this->initialScale;
                size.y = 0.001f;
                staticCollision = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::Box(this->ogreNewt, size, this->gameObjectPtr->getCategoryId(), Ogre::Quaternion::IDENTITY, Ogre::Vector3::ZERO));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::reCreateBoxCollisionForItem");
        }
        else
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, item, &staticCollision]()
            {
                staticCollision = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::TreeCollision(this->ogreNewt, item, true, this->gameObjectPtr->getCategoryId()));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::reCreateTreeCollisionForItem");
        }

        if (nullptr == staticCollision)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[PhysicsArtifactComponent] Could not create collision from item for game object: " + this->gameObjectPtr->getName() + " and mesh: " + meshName + ". Maybe the mesh is corrupt.");
            return false;
        }

        // Step 3: new body. Third argument true = kinematic, as for every artifact body.
        this->physicsBody = new OgreNewt::Body(this->ogreNewt, this->gameObjectPtr->getSceneManager(), staticCollision, true);
        NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->registerRenderCallbackForBody(this->physicsBody);

        // Mass must NOT be set - it is prohibited for non-movable bodies.

        this->physicsBody->setUserData(OgreNewt::Any(dynamic_cast<PhysicsComponent*>(this)));
        this->physicsBody->setCollidable(this->collidable->getBool());
        this->physicsBody->attachNode(this->gameObjectPtr->getSceneNode());

        // Step 4: sync to the node's CURRENT transform, not to whatever postInit captured.
        //
        // A TreeCollision hull is MESH-LOCAL - vertex data and scale only - so the body
        // transform is the only thing carrying its world placement. The item may well have been
        // swapped and the node moved since this component was initialised, which is precisely
        // the bug the same block in reCreateCollision was added to fix. Prefer the movable's
        // own parent node when there is one, because a swapped item can hang off a different
        // node than gameObjectPtr->getSceneNode() returns.
        Ogre::SceneNode* itemNode = this->gameObjectPtr->getSceneNode();
        Ogre::MovableObject* syncMovable = this->gameObjectPtr->getMovableObject();
        if (nullptr != syncMovable && nullptr != syncMovable->getParentSceneNode())
        {
            itemNode = syncMovable->getParentSceneNode();
        }
        this->initialPosition = itemNode->getPosition();
        this->initialOrientation = itemNode->getOrientation();
        this->initialScale = itemNode->getScale();
        this->setPosition(this->initialPosition);
        this->setOrientation(this->initialOrientation);

        this->physicsBody->setAutoSleep(1);
        this->physicsBody->setType(this->gameObjectPtr->getCategoryId());

        // A fresh body resets m_shapeMaterial.m_userId to 0, so the material group has to be
        // re-applied - same trailing step as reCreateCollision.
        const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), this->ogreNewt);
        this->physicsBody->setMaterialGroupID(materialId);

        this->gameObjectPtr->setDynamic(false);

        return true;
    }

    void PhysicsArtifactComponent::changeCollisionFaceId(unsigned int id)
    {
        if (nullptr != this->collisionPtr)
        {
            auto treeCollision = std::dynamic_pointer_cast<OgreNewt::CollisionPrimitives::TreeCollision>(this->collisionPtr);
            if (nullptr != treeCollision)
            {
                treeCollision->setFaceId(id);
            }
        }
    }

    bool PhysicsArtifactComponent::createCompoundBody(const std::vector<OgreNewt::CollisionPtr>& childCollisions, const Ogre::String& collisionName)
    {
        if (childCollisions.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsArtifactComponent] Cannot create compound: no collision shapes");
            return false;
        }

        // Store for potential recreation
        this->compoundChildCollisions = childCollisions;
        this->compoundCollisionName = collisionName;
        this->collisionMode = COLLISION_COMPOUND;

        if (nullptr != this->physicsBody)
        {
            this->destroyBody();
        }

        this->initialPosition = this->gameObjectPtr->getSceneNode()->getPosition();
        this->initialScale = this->gameObjectPtr->getSceneNode()->getScale();
        this->initialOrientation = this->gameObjectPtr->getSceneNode()->getOrientation();

        OgreNewt::CollisionPtr compoundCollision;

        // Serialize compound collision
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, childCollisions, collisionName, &compoundCollision]()
        {
            Ogre::String scenePath = Core::getSingletonPtr()->getCurrentProjectPath() + "/" + Core::getSingletonPtr()->getSceneName();
            compoundCollision = this->serializeCompoundCollision(scenePath, childCollisions, collisionName, this->gameObjectPtr->getCategoryId(), true);
        };
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::createCompoundBody");

        if (nullptr == compoundCollision)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsArtifactComponent] Failed to create compound collision");
            return false;
        }

        // Create body
        this->physicsBody = new OgreNewt::Body(this->ogreNewt, this->gameObjectPtr->getSceneManager(), compoundCollision, true);
        NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->registerRenderCallbackForBody(this->physicsBody);

        this->physicsBody->setCollidable(this->collidable->getBool());
        this->physicsBody->setUserData(OgreNewt::Any(dynamic_cast<PhysicsComponent*>(this)));

        this->physicsBody->attachNode(this->gameObjectPtr->getSceneNode());

        this->setPosition(this->initialPosition);
        this->setOrientation(this->initialOrientation);

        // this->physicsBody->setAutoSleep(1);
        this->gameObjectPtr->setDynamic(false);
        this->gameObjectPtr->getAttribute(GameObject::AttrDynamic())->setVisible(false);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsArtifactComponent] Created compound body with " + Ogre::StringConverter::toString(childCollisions.size()) + " shapes");

        return true;
    }

    void PhysicsArtifactComponent::reCreateCollision(bool overwrite)
    {
        if (nullptr == this->physicsBody)
        {
            return;
        }

        if (COLLISION_COMPOUND == this->collisionMode)
        {
            // Handle compound collision recreation
            if (this->compoundChildCollisions.empty())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsArtifactComponent] Cannot recreate compound: no children stored");
                return;
            }

            if (nullptr != this->physicsBody)
            {
                this->destroyCollision();
            }

            OgreNewt::CollisionPtr compoundCollision;

            if (false == this->serialize->getBool())
            {
                compoundCollision = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::CompoundCollision(this->ogreNewt, this->compoundChildCollisions, this->gameObjectPtr->getCategoryId()));
            }
            else
            {
                NOWA::GraphicsModule::RenderCommand renderCommand = [this, overwrite, &compoundCollision]()
                {
                    Ogre::String scenePath = Core::getSingletonPtr()->getCurrentProjectPath() + "/" + Core::getSingletonPtr()->getSceneName();
                    compoundCollision = this->serializeCompoundCollision(scenePath, this->compoundChildCollisions, this->compoundCollisionName, this->gameObjectPtr->getCategoryId(), overwrite);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::recreateCompound");
            }

            if (compoundCollision)
            {
                this->physicsBody->setCollision(compoundCollision);
            }

            // TreeCollision/Compound shapes are MESH-LOCAL
            // (vertex data + scale only, see OgreNewt::TreeCollision(Item) ctor).
            // The body transform is therefore the ONLY carrier of the world
            // placement — but reCreateCollision never updated it. The body kept
            // the transform captured in createStaticBody's postInit, which on
            // scene load runs BEFORE the city exists (placeholder Node.mesh item,
            // node possibly still at ZERO). Sync the body to the CURRENT node
            // transform whenever the collision is rebuilt.
            Ogre::SceneNode* itemNode = this->gameObjectPtr->getSceneNode();
            Ogre::MovableObject* syncMovable = this->gameObjectPtr->getMovableObject();
            if (nullptr != syncMovable && nullptr != syncMovable->getParentSceneNode())
            {
                itemNode = syncMovable->getParentSceneNode();
            }
            this->initialPosition = itemNode->getPosition();
            this->initialOrientation = itemNode->getOrientation();
            this->initialScale = itemNode->getScale();
            this->setPosition(this->initialPosition);
            this->setOrientation(this->initialOrientation);

            // Re-apply material group ID — reCreateCollision creates a fresh body
            // which resets m_shapeMaterial.m_userId to 0
            const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), this->ogreNewt);
            this->physicsBody->setMaterialGroupID(materialId);

            return; // Exit early for compound mode
        }

        Ogre::String meshName;

        if (nullptr != this->physicsBody)
        {
            this->destroyCollision();
        }

        // Collision for static objects
        OgreNewt::CollisionPtr staticCollision;
        Ogre::Item* boxItem = true == this->isBoxCollision() ? this->gameObjectPtr->getMovableObject<Ogre::Item>() : nullptr;
        if (nullptr != boxItem)
        {
            // Collision Type Box: never serialized, a box is created in no time.
            meshName = boxItem->getMesh()->getName();
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, boxItem, &staticCollision]()
            {
                staticCollision = this->createBoxCollision(boxItem);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::reCreateBoundingBoxCollision");
        }
        else if (false == this->serialize->getBool())
        {
            Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
            if (nullptr != item)
            {
                meshName = item->getMesh()->getName();
                if (Ogre::StringUtil::match(meshName, "Plane*", true))
                {
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this, item, &staticCollision]()
                    {
                        // if the mesh name is a plane, the tree collision does not work, so use box
                        // Attention: Is this correct?
                        Ogre::Vector3 size = item->getMesh()->getAabb().getSize() * this->initialScale;

                        size.y = 0.001f;
                        staticCollision = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::Box(this->ogreNewt, size, this->gameObjectPtr->getCategoryId(), Ogre::Quaternion::IDENTITY, Ogre::Vector3::ZERO));
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::reCreateBoxCollision");
                }
                else
                {
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this, item, &staticCollision]()
                    {
                        staticCollision = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::TreeCollision(this->ogreNewt, item, true, this->gameObjectPtr->getCategoryId()));
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsArtifactComponent::reCreateTreeCollision");
                }
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[PhysicsArtifactComponent] Error cannot create static body, because the game object has no entity/item with mesh for game object: " + this->gameObjectPtr->getName());
                throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[PhysicsArtifactComponent] Error cannot create static body, because the game object has no entity/item with mesh for game object: " + this->gameObjectPtr->getName() + ".\n",
                    "NOWA");
            }
        }
        else
        {
            // For more complexe objects its better to serialize the collision hull, so that the creation is a lot of faster next time
            // Note: Collision file is located in the project folder for all scenes
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, overwrite, &staticCollision]()
            {
                Ogre::String projectFilePath = Core::getSingletonPtr()->getCurrentProjectPath();
                staticCollision = OgreNewt::CollisionPtr(this->serializeTreeCollision(projectFilePath, this->gameObjectPtr->getCategoryId(), overwrite));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsComponent::serializeTreeCollision");
        }

        if (nullptr == staticCollision)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsArtifactComponent] Could create collision file for game object: " + this->gameObjectPtr->getName() + " and mesh: " + meshName + ". Maybe the mesh is corrupt.");
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[PhysicsArtifactComponent] Could create collision file for game object: " + this->gameObjectPtr->getName() + " and mesh: " + meshName + ". Maybe the mesh is corrupt.\n", "NOWA");
        }

        // Set the new collision hull
        this->physicsBody->setCollision(staticCollision);
        this->physicsBody->setCollidable(this->collidable->getBool());

        // Sync body transform to the CURRENT node transform
        // (mesh-local collision — see comment in the compound branch above).
        // createCityOnRenderThread calls reCreateCollision AFTER setting the node
        // to cityOrigin/cityFrame, so this line places the hull exactly where the
        // freshly built city mesh actually is — independent of postInit order.
        Ogre::SceneNode* itemNode = this->gameObjectPtr->getSceneNode();
        Ogre::MovableObject* syncMovable = this->gameObjectPtr->getMovableObject();
        if (nullptr != syncMovable && nullptr != syncMovable->getParentSceneNode())
        {
            itemNode = syncMovable->getParentSceneNode();
        }
        this->initialPosition = itemNode->getPosition();
        this->initialOrientation = itemNode->getOrientation();
        this->initialScale = itemNode->getScale();
        this->setPosition(this->initialPosition);
        this->setOrientation(this->initialOrientation);

        // Re-apply material group ID — reCreateCollision creates a fresh body
        // which resets m_shapeMaterial.m_userId to 0
        const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), this->ogreNewt);
        this->physicsBody->setMaterialGroupID(materialId);
    }

    void PhysicsArtifactComponent::setActivated(bool activated)
    {
        PhysicsComponent::setActivated(activated);

        if (nullptr == this->physicsBody)
        {
            return;
        }

        if (nullptr != this->ogreNewt && this->ogreNewt->isShuttingDown())
        {
            return;
        }

        if (false == activated)
        {
            // Wait for the running physics update FIRST. The force and torque callback is a
            // std::function bound to this component, and the physics thread may be calling it right
            // now; replacing it underneath that call is a data race. Only once Sync() has returned is
            // it safe to unbind, and only then is it safe for a caller to destroy this component.
            if (nullptr != this->ogreNewt)
            {
                this->ogreNewt->Sync();
            }

            // Only remove from world if it was actually added.
            // During createDynamicBody the body is not yet in the world -
            // in that case just store the flag and skip, the body will
            // simply never be added (enqueuePhysics checks m_isInWorld).
            if (this->physicsBody->isInWorld())
            {
                this->physicsBody->setUserData(OgreNewt::Any(nullptr));
                this->physicsBody->removeFromWorld();
            }
        }
        else
        {
            // Re-add to world if not already in it
            if (false == this->physicsBody->isInWorld())
            {
                this->ogreNewt->Sync();
                this->physicsBody->setUserData(OgreNewt::Any(static_cast<PhysicsComponent*>(this)));
                this->physicsBody->addToWorld();
            }

            this->physicsBody->unFreeze();
        }
    }

    void PhysicsArtifactComponent::setSerialize(bool serialize)
    {
        this->serialize->setValue(serialize);
        if (true == serialize)
        {
            this->reCreateCollision(true);
        }
        else
        {
            Ogre::String meshName = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>()->getMesh()->getName();
            Ogre::String sourceCollisionFilePathName = Core::getSingletonPtr()->getCurrentProjectPath() + "/" + meshName + ".bvh";
            try
            {
                DeleteFile(sourceCollisionFilePathName.c_str());
            }
            catch (...)
            {
            }

            sourceCollisionFilePathName = Core::getSingletonPtr()->getCurrentProjectPath() + "/" + meshName + ".ply";
            try
            {
                DeleteFile(sourceCollisionFilePathName.c_str());
            }
            catch (...)
            {
            }
        }
    }

    bool PhysicsArtifactComponent::getSerialize(void) const
    {
        return this->serialize->getBool();
    }

}; // namespace end