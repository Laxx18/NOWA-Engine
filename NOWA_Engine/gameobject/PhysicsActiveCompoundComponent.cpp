#include "NOWAPrecompiled.h"
#include "PhysicsActiveCompoundComponent.h"
#include "PhysicsCompoundConnectionComponent.h"
#include "main/AppStateManager.h"
#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"
#include "utilities/rapidxml.hpp"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    PhysicsActiveCompoundComponent::PhysicsActiveCompoundComponent() :
        PhysicsActiveComponent(),
        deferredGeometryBody(false),
        meshCompoundConfigFile(new Variant(PhysicsActiveCompoundComponent::AttrMeshCompoundConfigFile(), Ogre::String(), this->attributes))
    {
        this->meshCompoundConfigFile->addUserData(GameObject::AttrActionFileOpenDialog(), "Compounds");
        this->meshCompoundConfigFile->setDescription("Name of the XML config file, no path, e.g. torus.xml");
    }

    PhysicsActiveCompoundComponent::~PhysicsActiveCompoundComponent()
    {
    }

    bool PhysicsActiveCompoundComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        PhysicsActiveComponent::parseCommonProperties(propertyElement);

        // either load parts from mesh compound config file, the parts will have its correct position and rotation offset
        if (propertyElement)
        {
            if (XMLConverter::getAttrib(propertyElement, "name") == "MeshCompoundConfigFile")
            {
                this->meshCompoundConfigFile->setValue(XMLConverter::getAttrib(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
        }
        // or load from custom created collisions
        if (true == meshCompoundConfigFile->getString().empty())
        {
            bool hasRepeatedProperties = true;
            this->collisionDataList.clear();

            while (hasRepeatedProperties)
            {
                PhysicsActiveCompoundComponent::CollisionData collisionData;

                if (propertyElement)
                {
                    Ogre::String element = XMLConverter::getAttrib(propertyElement, "name");
                    if (Ogre::StringUtil::match(element, "CollisionTyp*", true))
                    {
                        collisionData.collisionType = XMLConverter::getAttrib(propertyElement, "data", "Box");
                        hasRepeatedProperties = true;
                        propertyElement = propertyElement->next_sibling("property");
                    }
                    else
                    {
                        hasRepeatedProperties = false;
                    }
                }
                else
                {
                    break;
                }

                if (propertyElement)
                {
                    if (Ogre::StringUtil::match(XMLConverter::getAttrib(propertyElement, "name"), "CollisionPositio*", true))
                    {
                        collisionData.collisionPosition = XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3::ZERO);
                        propertyElement = propertyElement->next_sibling("property");
                    }
                }
                if (propertyElement)
                {
                    if (Ogre::StringUtil::match(XMLConverter::getAttrib(propertyElement, "name"), "CollisionOrientatio*", true))
                    {
                        Ogre::Vector4 vec = XMLConverter::getAttribVector4(propertyElement, "data", Ogre::Vector4(0.0f, 0.0f, 0.0f, 1.0f));
                        // Parsed as degree + axis ("-52 1 0 0").
                        // Attention: writeXML wrote the quaternion itself (w x y z) up to now, so every scene saved in the editor came back wrong: the
                        // neck box of the brachiosaurus ("0.898794 -0.438371 0 0" = -52 degree about x) was read as 0.9 degree about a short axis,
                        // i.e. not turned at all (Lax 2026-11-25), "1 0 0 0" (identity) as 1 degree about no axis. writeXML writes degree + axis now.
                        // Such already saved values are recognised: a unit length vector whose axis part is not of unit length is a quaternion.
                        const Ogre::Vector3 axis(vec.y, vec.z, vec.w);
                        const Ogre::Real axisLength = axis.length();
                        const Ogre::Real vectorLength = Ogre::Math::Sqrt(vec.x * vec.x + vec.y * vec.y + vec.z * vec.z + vec.w * vec.w);
                        if (axisLength < 0.0001f)
                        {
                            // Zero ("0 0 0 0") or a quaternion without rotation ("1 0 0 0")
                            collisionData.collisionOrientation = Ogre::Quaternion::IDENTITY;
                        }
                        else if (Ogre::Math::Abs(vectorLength - 1.0f) < 0.001f && Ogre::Math::Abs(axisLength - 1.0f) > 0.001f)
                        {
                            // Saved as quaternion w x y z
                            collisionData.collisionOrientation = Ogre::Quaternion(vec.x, vec.y, vec.z, vec.w);
                            collisionData.collisionOrientation.normalise();
                        }
                        else
                        {
                            collisionData.collisionOrientation = Ogre::Quaternion(Ogre::Degree(vec.x), axis / axisLength);
                        }
                        propertyElement = propertyElement->next_sibling("property");
                    }
                }
                if (propertyElement)
                {
                    if (Ogre::StringUtil::match(XMLConverter::getAttrib(propertyElement, "name"), "CollisionSiz*", true))
                    {
                        collisionData.collisionSize = XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3::ZERO);
                        propertyElement = propertyElement->next_sibling("property");
                    }
                }
                // add the collision data
                if (hasRepeatedProperties)
                {
                    this->collisionDataList.emplace_back(collisionData);
                }
            }
        }

        return true;
    }

    GameObjectCompPtr PhysicsActiveCompoundComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PhysicsActiveCompoundCompPtr clonedCompPtr(boost::make_shared<PhysicsActiveCompoundComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setMass(this->mass->getReal());
        clonedCompPtr->setMassOrigin(this->massOrigin->getVector3());
        clonedCompPtr->setLinearDamping(this->linearDamping->getReal());
        clonedCompPtr->setAngularDamping(this->angularDamping->getVector3());
        clonedCompPtr->setGravity(this->gravity->getVector3());
        clonedCompPtr->setGravitySourceCategory(this->gravitySourceCategory->getString());
        clonedCompPtr->setConstraintDirection(this->constraintDirection->getVector3());
        clonedCompPtr->setSpeed(this->speed->getReal());
        clonedCompPtr->setMaxSpeed(this->maxSpeed->getReal());
        // clonedCompPtr->setDefaultPoseName(this->defaultPoseName);
        clonedCompPtr->setCollisionType(this->collisionType->getListSelectedValue());
        // do not use constraintAxis variable, because its being manipulated during physics body creation
        // clonedCompPtr->setConstraintAxis(this->initConstraintAxis);

        clonedCompPtr->setCollisionDirection(this->collisionDirection->getVector3());
        // Bug in newton, setting afterwards collidable to true, will not work, hence do not clone this property
        // clonedCompPtr->setCollidable(this->collidable->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->copyCollisionData(this->collisionDataList);
        clonedCompPtr->setMeshCompoundConfigFile(this->meshCompoundConfigFile->getString());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool PhysicsActiveCompoundComponent::postInit(void)
    {
        bool success = PhysicsComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsActiveCompoundComponent] Init physics active compound component for game object: " + this->gameObjectPtr->getName());

        this->initialPosition = this->gameObjectPtr->getSceneNode()->getPosition();
        this->initialScale = this->gameObjectPtr->getSceneNode()->getScale();
        this->initialOrientation = this->gameObjectPtr->getSceneNode()->getOrientation();

        // Physics active component must be dynamic, else a mess occurs
        this->gameObjectPtr->setDynamic(true);
        this->gameObjectPtr->getAttribute(GameObject::AttrDynamic())->setVisible(false);

        // if an object has the compoundname set, then do not create collision for each body but collect it in a list, to get all bodies
        // that belong to the compound collision
        /*auto physicsCompoundConnectionCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsCompoundConnectionComponent>());
        if (nullptr == physicsCompoundConnectionCompPtr)
        {
            this->setupCompoundBodies();
        }*/
        // sanity checks
        if (false == this->meshCompoundConfigFile->getString().empty())
        {
            Ogre::String meshName;
            if (NOWA::ITEM == this->gameObjectPtr->getType())
            {
                meshName = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>()->getMesh()->getName();
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsArtifactComponent] Error cannot create static body, because the game object has no entity with mesh for game object: " + this->gameObjectPtr->getName());
                return false;
            }

            size_t dotPos = meshName.find(".");
            if (Ogre::String::npos == dotPos)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsActiveCompoundComponent] Invalid mesh file name: " + meshName + " for game object: " + this->gameObjectPtr->getName());
                return false;
            }
            meshName = meshName.substr(0, dotPos);
            dotPos = this->meshCompoundConfigFile->getString().find(".");
            if (Ogre::String::npos == dotPos)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[PhysicsActiveCompoundComponent] Invalid mesh compound file name: " + this->meshCompoundConfigFile->getString() + " for game object: " + this->gameObjectPtr->getName());
                return false;
            }
            Ogre::String configName = this->meshCompoundConfigFile->getString().substr(0, dotPos);
            if (configName != meshName)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsActiveCompoundComponent] Cannot create compound component, because the mesh compound config file name: " + configName +
                                                                                        " does not match with the entities mesh name: " + meshName + " for game object: " + this->gameObjectPtr->getName());
            }
        }

        auto physicsCompoundConnectionCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsCompoundConnectionComponent>());

        // New: also defer if a GeometricComponentBase is present —
        // it may not have finished postInit yet, so getConvexParts() would be stale.
        auto geometricCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<GeometricComponentBase>());

        if (nullptr == physicsCompoundConnectionCompPtr)
        {
            if (nullptr != geometricCompPtr && geometricCompPtr->hasConvexParts())
            {
                // Defer: geometry component is not guaranteed to be postInit'd before us.
                // connect() is called only after ALL components on this GO have postInit'd.
                this->deferredGeometryBody = true;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsActiveCompoundComponent] Deferring body creation to connect() "
                                                                                   "— GeometricComponentBase found on: " +
                                                                                       this->gameObjectPtr->getName());
            }
            else
            {
                if (!this->createDynamicBody())
                {
                    return false;
                }
            }
        }

        return success;
    }

    bool PhysicsActiveCompoundComponent::connect(void)
    {
        bool success = PhysicsActiveComponent::connect();

        if (true == this->deferredGeometryBody)
        {
            this->deferredGeometryBody = false;
            // All components on this GO are now fully postInit'd;
            // GeometricComponentBase::getConvexParts() is safe to call.
            if (!this->createDynamicBody())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsActiveCompoundComponent] Deferred createDynamicBody() failed for: " + this->gameObjectPtr->getName());
                success = false;
            }
        }

        return success;
    }

    bool PhysicsActiveCompoundComponent::disconnect(void)
    {
        bool success = PhysicsActiveComponent::disconnect();
        return success;
    }

    void PhysicsActiveCompoundComponent::actualizeValue(Variant* attribute)
    {
        PhysicsActiveComponent::actualizeCommonValue(attribute);

        if (PhysicsActiveCompoundComponent::AttrMeshCompoundConfigFile() == attribute->getName())
        {
            this->setMeshCompoundConfigFile(attribute->getString());
        }
    }

    void PhysicsActiveCompoundComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        PhysicsActiveComponent::writeCommonProperties(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");

        // Check if there is a mesh compound config file
        if (false == this->meshCompoundConfigFile->getString().empty())
        {
            propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
            propertyXML->append_attribute(doc.allocate_attribute("name", "MeshCompoundConfigFile"));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->meshCompoundConfigFile->getString())));
            propertiesXML->append_node(propertyXML);
        }
        else
        {
            // Else write collision data directly
            for (unsigned int i = 0; i < static_cast<unsigned int>(this->collisionDataList.size()); i++)
            {
                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
                propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, "CollisionType" + Ogre::StringConverter::toString(i))));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->collisionDataList[i].collisionType)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
                propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, "CollisionPosition" + Ogre::StringConverter::toString(i))));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->collisionDataList[i].collisionPosition)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
                propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, "CollisionOrientation" + Ogre::StringConverter::toString(i))));
                // As degree + axis, like init reads it (formerly the quaternion, see init)
                Ogre::Degree angle;
                Ogre::Vector3 axis = Ogre::Vector3::UNIT_X;
                this->collisionDataList[i].collisionOrientation.ToAngleAxis(angle, axis);
                Ogre::Vector4 degreeAxis(angle.valueDegrees(), axis.x, axis.y, axis.z);
                if (Ogre::Math::Abs(angle.valueDegrees()) < 0.0001f)
                {
                    degreeAxis = Ogre::Vector4::ZERO;
                }
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, degreeAxis)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
                propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, "CollisionSize" + Ogre::StringConverter::toString(i))));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->collisionDataList[i].collisionSize)));
                propertiesXML->append_node(propertyXML);
            }
        }
    }

    void PhysicsActiveCompoundComponent::onRemoveComponent(void)
    {
        PhysicsActiveComponent::onRemoveComponent();
    }

    Ogre::String PhysicsActiveCompoundComponent::getClassName(void) const
    {
        return "PhysicsActiveCompoundComponent";
    }

    Ogre::String PhysicsActiveCompoundComponent::getParentClassName(void) const
    {
        return "PhysicsActiveComponent";
    }

    Ogre::String PhysicsActiveCompoundComponent::getParentParentClassName(void) const
    {
        return "PhysicsComponent";
    }

    void PhysicsActiveCompoundComponent::copyCollisionData(std::vector<PhysicsActiveCompoundComponent::CollisionData> collisionDataList)
    {
        for (auto it = collisionDataList.cbegin(); it != collisionDataList.cend(); ++it)
        {
            this->collisionDataList.emplace_back(*it);
        }
    }

    bool PhysicsActiveCompoundComponent::buildCollisionListFromGeometry(GeometricComponentBase* geometricComp, std::vector<OgreNewt::CollisionPtr>& collisionList, Ogre::Vector3& inertia, Ogre::Real& partVolume)
    {
        const auto convexParts = geometricComp->getConvexParts();

        if (convexParts.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsActiveCompoundComponent] GeometricComponentBase returned no convex parts for: " + this->gameObjectPtr->getName());
            return false;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsActiveCompoundComponent] Building " + Ogre::StringConverter::toString(convexParts.size()) + " convex part(s) from geometry for: " + this->gameObjectPtr->getName());

        // Separate ConvexHull parts (need vertex data on render thread) from primitives
        std::vector<GeometricComponentBase::ConvexPart> hullParts;
        std::vector<GeometricComponentBase::ConvexPart> primitiveParts;

        for (const auto& part : convexParts)
        {
            if (part.type == "ConvexHull")
            {
                hullParts.push_back(part);
            }
            else
            {
                primitiveParts.push_back(part);
            }
        }

        // ── Primitive parts via existing createCollisionPrimitive() ───────────────
        if (false == primitiveParts.empty())
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, &inertia, &partVolume, &collisionList, &primitiveParts]()
            {
                for (const auto& part : primitiveParts)
                {
                    OgreNewt::CollisionPtr collisionPtr = this->createCollisionPrimitive(part.type, part.position, part.orientation, part.size, inertia, this->massOrigin->getVector3(), this->gameObjectPtr->getCategoryId());

                    partVolume += this->volume;

                    if (nullptr != collisionPtr)
                    {
                        collisionList.emplace_back(collisionPtr);
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsActiveCompoundComponent] Created primitive part: " + part.type);
                    }
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsActiveCompoundComponent::buildGeomPrimitives");
        }

        // ── ConvexHull parts — build directly from the vertex cloud ──────────────
        for (const auto& hullPart : hullParts)
        {
            if (hullPart.vertices.empty())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsActiveCompoundComponent] ConvexHull part has no vertices — skipped.");
                continue;
            }

            // Capture by value for the render-thread lambda
            const std::vector<Ogre::Vector3> verts = hullPart.vertices;
            const Ogre::Quaternion orient = hullPart.orientation;
            const Ogre::Vector3 pos = hullPart.position;
            const Ogre::Vector3 scale = this->initialScale;
            const unsigned int categoryId = this->gameObjectPtr->getCategoryId();

            OgreNewt::CollisionPtr hullCollision;

            NOWA::GraphicsModule::RenderCommand renderCmd = [this, &hullCollision, &partVolume, verts, orient, pos, scale, categoryId]()
            {
                // Scale the vertex cloud by the GO's current scale
                std::vector<Ogre::Vector3> scaledVerts;
                scaledVerts.reserve(verts.size());
                for (const auto& v : verts)
                {
                    scaledVerts.push_back(v * scale);
                }

                OgreNewt::CollisionPrimitives::ConvexHull* hull = new OgreNewt::CollisionPrimitives::ConvexHull(this->ogreNewt, &scaledVerts[0], scaledVerts.size(), categoryId, orient, pos, 0.001f);

                if (nullptr != hull)
                {
                    partVolume += hull->calculateVolume();
                    hullCollision = OgreNewt::CollisionPtr(hull);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCmd), "PhysicsActiveCompoundComponent::buildConvexHullPart");

            if (nullptr != hullCollision)
            {
                collisionList.emplace_back(hullCollision);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsActiveCompoundComponent] Created ConvexHull part from " + Ogre::StringConverter::toString(verts.size()) + " verts.");
            }
        }

        if (collisionList.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsActiveCompoundComponent] buildCollisionListFromGeometry produced no collisions for: " + this->gameObjectPtr->getName());
            return false;
        }

        return true;
    }

    bool PhysicsActiveCompoundComponent::createDynamicBody(void)
    {
        this->destroyCollision();
        this->destroyBody();

        Ogre::Vector3 inertia = Ogre::Vector3(1.0f, 1.0f, 1.0f);
        Ogre::Vector3 calculatedMassOrigin = Ogre::Vector3::ZERO;

        this->initialPosition = this->gameObjectPtr->getSceneNode()->getPosition();
        this->initialScale = this->gameObjectPtr->getSceneNode()->getScale();
        this->initialOrientation = this->gameObjectPtr->getSceneNode()->getOrientation();

        std::vector<OgreNewt::CollisionPtr> collisionList;
        Ogre::Real partVolume = 0.0f;
        unsigned int partsCount = 0;

        // ══════════════════════════════════════════════════════════════════════════
        // BRANCH 1 (NEW): Geometry-driven — read convex parts from GeometricComponentBase
        // ══════════════════════════════════════════════════════════════════════════
        auto geometricCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<GeometricComponentBase>());

        if (nullptr != geometricCompPtr && geometricCompPtr->hasConvexParts())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsActiveCompoundComponent] Building compound from GeometricComponentBase for: " + this->gameObjectPtr->getName());

            if (!this->buildCollisionListFromGeometry(geometricCompPtr.get(), collisionList, inertia, partVolume))
            {
                return false;
            }
        }
        // ══════════════════════════════════════════════════════════════════════════
        // BRANCH 2 (unchanged): XML config file — mesh-part convex hulls
        // ══════════════════════════════════════════════════════════════════════════
        else if (false == this->meshCompoundConfigFile->getString().empty())
        {
            Ogre::DataStreamPtr stream = Ogre::ResourceGroupManager::getSingleton().openResource(this->meshCompoundConfigFile->getString());
            if (stream.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[PhysicsActiveCompoundComponent] Could not open mesh compound file: " + this->meshCompoundConfigFile->getString() + " for game object: " + this->gameObjectPtr->getName());
                return false;
            }

            rapidxml::xml_document<> doc;
            Ogre::String data = stream->getAsString();
            std::vector<char> xmlBuffer(data.begin(), data.end());
            xmlBuffer.push_back('\0');
            try
            {
                doc.parse<0>(&xmlBuffer[0]);
            }
            catch (const rapidxml::parse_error&)
            {
                stream->close();
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL,
                    "[PhysicsActiveCompoundComponent] Could not parse mesh compound file: " + this->meshCompoundConfigFile->getString() + " for game object: " + this->gameObjectPtr->getName());
                return false;
            }
            stream->close();
            rapidxml::xml_node<>* rootElement = doc.first_node();
            rapidxml::xml_node<>* childElement = rootElement->first_node();

            while (childElement)
            {
                // create scene node and entity
                Ogre::String sceneNodeName = "CompoundNode" + Ogre::StringConverter::toString(partsCount++) + "_" + this->gameObjectPtr->getName();
                Ogre::String meshName = (childElement->first_attribute("name") ? childElement->first_attribute("name")->value() : "");

                Ogre::Item* item = nullptr;

                NOWA::GraphicsModule::RenderCommand renderCommand = [this, sceneNodeName, meshName, &item]()
                {
                    Ogre::SceneNode* sceneNode = this->gameObjectPtr->getSceneNode()->createChildSceneNode();
                    sceneNode->setName(sceneNodeName);

                    if (NOWA::ITEM == this->gameObjectPtr->getType())
                    {
                        item = this->gameObjectPtr->getSceneManager()->createItem(meshName);
                        sceneNode->attachObject(item);
                    }
                    sceneNode->setScale(this->initialScale);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsActiveCompoundComponent::createDynamicBody");

                // scaling also does reposition the collision parts! how nice! Use the created entity part for the convex hull!
                OgreNewt::CollisionPrimitives::ConvexHull* col = nullptr;

                if (NOWA::ITEM == this->gameObjectPtr->getType())
                {
                    col = new OgreNewt::CollisionPrimitives::ConvexHull(this->ogreNewt, item, this->gameObjectPtr->getCategoryId(), Ogre::Quaternion::IDENTITY, Ogre::Vector3::ZERO, 0.001f, this->initialScale);
                }

                partVolume += col->calculateVolume();

                OgreNewt::CollisionPtr collisionPtr = OgreNewt::CollisionPtr(col);

                if (nullptr != collisionPtr)
                {
                    collisionList.emplace_back(collisionPtr);
                }

                childElement = childElement->next_sibling();
            }
        }
        else
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, &inertia, &partVolume, &collisionList]()
            {
                for (auto& collisionData : this->collisionDataList)
                {
                    // create the collision primitive and push it to the collision list
                    OgreNewt::CollisionPtr collisionPtr = this->createCollisionPrimitive(collisionData.collisionType, collisionData.collisionPosition, collisionData.collisionOrientation, collisionData.collisionSize, inertia,
                        this->massOrigin->getVector3(), this->gameObjectPtr->getCategoryId());
                    // volume will be calculated inside of createCollisionPrimitive
                    partVolume += this->volume;
                    if (nullptr != collisionPtr)
                    {
                        collisionList.emplace_back(collisionPtr);
                    }
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsComponent::createCollisionPrimitive");
        }
        // get the whole volume
        this->volume = partVolume;
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsActiveCompoundComponent] calculated volume: " + Ogre::StringConverter::toString(this->volume) + " for: " + this->gameObjectPtr->getName());

        // create the complex compound collision
        OgreNewt::CollisionPrimitives::CompoundCollision* compoundCollision = new OgreNewt::CollisionPrimitives::CompoundCollision(this->ogreNewt, collisionList, this->gameObjectPtr->getCategoryId());
        OgreNewt::CollisionPtr collisionPtr = OgreNewt::CollisionPtr(compoundCollision);

        OgreNewt::ConvexCollisionPtr convexCollisionPtr = std::static_pointer_cast<OgreNewt::ConvexCollision>(collisionPtr);
        convexCollisionPtr->calculateInertialMatrix(inertia, calculatedMassOrigin);

        this->physicsBody = new OgreNewt::Body(this->ogreNewt, this->gameObjectPtr->getSceneManager(), convexCollisionPtr);
        NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->registerRenderCallbackForBody(this->physicsBody);

        this->setPosition(this->initialPosition);
        this->setOrientation(this->initialOrientation);

        this->physicsBody->setGravity(this->gravity->getVector3());

        this->collisionType->setValue("Compound");

        if (Ogre::Vector3::ZERO != this->massOrigin->getVector3())
        {
            calculatedMassOrigin = this->massOrigin->getVector3();
        }

        // this->physicsBody->setConvexIntertialMatrix(inertia, calculatedMassOrigin);

        // apply mass and scale to inertia (the bigger the object, the more mass)
        inertia *= this->mass->getReal();
        this->physicsBody->setMassMatrix(this->mass->getReal(), inertia);
        this->physicsBody->getMassMatrix(this->savedMass, this->savedInertia);

        // set mass origin
        this->physicsBody->setCenterOfMass(calculatedMassOrigin);

        if (this->linearDamping->getReal() != 0.0f)
        {
            this->physicsBody->setLinearDamping(this->linearDamping->getReal());
        }
        if (this->angularDamping->getVector3() != Ogre::Vector3::ZERO)
        {
            this->physicsBody->setAngularDamping(this->angularDamping->getVector3());
        }

        this->setConstraintAxis(this->constraintAxis->getVector3());
        // pin the object stand in pose and not fall down
        this->setConstraintDirection(this->constraintDirection->getVector3());

        this->setActivated(this->activated->getBool());
        this->setGyroscopicTorqueEnabled(this->gyroscopicTorque->getBool());

        // set user data for ogrenewt
        this->physicsBody->setUserData(OgreNewt::Any(dynamic_cast<PhysicsComponent*>(this)));
        this->physicsBody->attachNode(this->gameObjectPtr->getSceneNode());

        this->setCollidable(this->collidable->getBool());

        this->physicsBody->setType(this->gameObjectPtr->getCategoryId());

        const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), this->ogreNewt);
        this->physicsBody->setMaterialGroupID(materialId);

        // Destroy all temp scene nodes and entities because the origin one will be used again

        std::vector<Ogre::SceneNode*> toBeDeletedSceneNodes;
        auto nodeIt = this->gameObjectPtr->getSceneNode()->getChildIterator();
        while (nodeIt.hasMoreElements())
        {
            // go through all scenenodes in the scene
            Ogre::SceneNode* subNode = (Ogre::SceneNode*)nodeIt.getNext();

            Ogre::SceneNode::ObjectIterator objectIt = subNode->getAttachedObjectIterator();
            while (objectIt.hasMoreElements())
            {
                // go through all scenenodes in the scene
                Ogre::MovableObject* movableObject = objectIt.getNext();
                this->gameObjectPtr->getSceneManager()->destroyMovableObject(movableObject);
            }

            subNode->removeAllChildren();
            toBeDeletedSceneNodes.emplace_back(subNode);
        }

        for (size_t i = 0; i < toBeDeletedSceneNodes.size(); i++)
        {
            this->gameObjectPtr->getSceneNode()->removeChild(toBeDeletedSceneNodes[i]);
            NOWA::GraphicsModule::getInstance()->removeTrackedNode(toBeDeletedSceneNodes[i]);
            this->gameObjectPtr->getSceneManager()->destroySceneNode(toBeDeletedSceneNodes[i]);
        }

        return true;
    }

    void PhysicsActiveCompoundComponent::setMeshCompoundConfigFile(const Ogre::String& meshCompoundConfigFile)
    {
        this->meshCompoundConfigFile->setValue(meshCompoundConfigFile);
        this->createDynamicBody();
    }

}; // namespace end