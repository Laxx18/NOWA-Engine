#include "NOWAPrecompiled.h"
#include "PhysicsComponent.h"
#include "JointComponents.h"
#include "main/AppStateManager.h"
#include "modules/LuaScriptApi.h"
#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

#include "Terra.h"

#include "Animation/OgreBone.h"
#include "Animation/OgreSkeletonAnimation.h"
#include "Animation/OgreSkeletonInstance.h"
#include "OgreBitwise.h"
#include "OgreMesh2.h"
#include "OgreSubMesh2.h"
#include "Vao/OgreVertexArrayObject.h"

#include <map>
#include <tuple>

namespace
{
    void removeDuplicateVertices(std::vector<Ogre::Vector3>& v)
    {
        const Ogre::Real q = 1.0e5f;
        auto key = [q](const Ogre::Vector3& p)
        {
            return std::make_tuple(std::llround(p.x * q), std::llround(p.y * q), std::llround(p.z * q));
        };
        std::sort(v.begin(), v.end(),
            [&key](const Ogre::Vector3& a, const Ogre::Vector3& b)
            {
                return key(a) < key(b);
            });
        v.erase(std::unique(v.begin(), v.end(),
                    [&key](const Ogre::Vector3& a, const Ogre::Vector3& b)
                    {
                        return key(a) == key(b);
                    }),
            v.end());
    }

    // true, wenn die Punkte ein echtes 3D-Volumen aufspannen (Tetraeder-Test)
    bool hasVolume(const std::vector<Ogre::Vector3>& v, Ogre::Real eps)
    {
        if (v.size() < 4)
        {
            return false;
        }
        const Ogre::Vector3& p0 = v[0];

        size_t i1 = 0;
        Ogre::Real best = 0.0f;
        for (size_t i = 1; i < v.size(); ++i)
        {
            const Ogre::Real d = (v[i] - p0).squaredLength();
            if (d > best)
            {
                best = d;
                i1 = i;
            }
        }
        if (best < eps * eps)
        {
            return false;
        }
        Ogre::Vector3 dir = v[i1] - p0;
        dir.normalise();

        size_t i2 = 0;
        best = 0.0f;
        for (size_t i = 1; i < v.size(); ++i)
        {
            const Ogre::Vector3 d = v[i] - p0;
            const Ogre::Real l = (d - dir * d.dotProduct(dir)).squaredLength();
            if (l > best)
            {
                best = l;
                i2 = i;
            }
        }
        if (best < eps * eps)
        {
            return false;
        }
        Ogre::Vector3 n = dir.crossProduct(v[i2] - p0);
        n.normalise();

        best = 0.0f;
        for (size_t i = 1; i < v.size(); ++i)
        {
            best = std::max(best, Ogre::Math::Abs(n.dotProduct(v[i] - p0)));
        }
        return best >= eps;
    }

    // 8 Eckpunkte einer Box, die vom Bone-Ursprung in Richtung 'endPoint' zeigt
    void buildBoneAxisHull(const Ogre::Vector3& endPoint, std::vector<Ogre::Vector3>& out)
    {
        Ogre::Real length = endPoint.length();
        Ogre::Vector3 axis = Ogre::Vector3::UNIT_X;
        if (length > 1.0e-4f)
        {
            axis = endPoint / length;
        }
        length = std::max(length, 0.05f);
        const Ogre::Real radius = std::max(0.02f, length * 0.25f);
        const Ogre::Quaternion rot = Ogre::Vector3::UNIT_X.getRotationTo(axis);

        out.clear();
        for (int x = 0; x < 2; ++x)
        {
            for (int y = 0; y < 2; ++y)
            {
                for (int z = 0; z < 2; ++z)
                {
                    out.push_back(rot * Ogre::Vector3(x ? length : 0.0f, y ? radius : -radius, z ? radius : -radius));
                }
            }
        }
    }

    // Cache of the bone space hull vertices of getWeightedBoneConvexHullV2().
    // The vertices only depend on the mesh, the bone, the minimum weight and the scale, because they are computed in the bind pose.
    // Formerly every ragdoll state change (e.g. every kill: Animation -> Ragdolling) went through the whole mesh once per rag bone and
    // weight step, reset the skeleton to the bind pose twice per bone and wrote a log line per bone, all on the render thread while the
    // logic thread waited. Now this happens once per mesh and bone, every further ragdoll of the same mesh only builds the Newton hull.
    // The mesh state count is part of the key, so a reloaded mesh (editor) gets new vertices.
    // Only used from getWeightedBoneConvexHullV2(), which only runs inside render commands, so there is never more than one thread here.
    struct BoneHullKey
    {
        const void* mesh;
        size_t meshStateCount;
        size_t boneIndex;
        Ogre::Real minWeight;
        Ogre::Real scaleX;
        Ogre::Real scaleY;
        Ogre::Real scaleZ;

        bool operator<(const BoneHullKey& other) const
        {
            return std::tie(mesh, meshStateCount, boneIndex, minWeight, scaleX, scaleY, scaleZ) < std::tie(other.mesh, other.meshStateCount, other.boneIndex, other.minWeight, other.scaleX, other.scaleY, other.scaleZ);
        }
    };

    std::map<BoneHullKey, std::vector<Ogre::Vector3>>& getBoneHullCache(void)
    {
        static std::map<BoneHullKey, std::vector<Ogre::Vector3>> boneHullCache;
        return boneHullCache;
    }
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    PhysicsComponent::PhysicsComponent() :
        GameObjectComponent(),
        ogreNewt(nullptr), // really important line of code, ogrenewt must be not null, when using it
        physicsBody(nullptr),
        initialPosition(Ogre::Vector3::ZERO),
        initialScale(Ogre::Vector3::UNIT_SCALE),
        initialOrientation(Ogre::Quaternion::IDENTITY),
        volume(0.0f),
        collisionType(new Variant(PhysicsComponent::AttrCollisionType(), this->attributes)),
        mass(new Variant(PhysicsComponent::AttrMass(), Ogre::Real(10.0f), this->attributes)),
        collidable(new Variant(PhysicsComponent::AttrCollidable(), true, this->attributes))
    {
    }

    bool PhysicsComponent::postInit(void)
    {
        this->ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();

        // If this game object has already an kind of physics component, do not add another one! Else crash, e.g. PhysicsArtifactComponent may not have an additional PhysicsActiveComponent

        // Deactivated: Case: Terra with TerrainComponent and foliage with artifactcomponent
        /*for (unsigned int i = 0; i < static_cast<unsigned int>(this->gameObjectPtr->getComponents()->size()); i++)
        {
            auto& priorPhysicsComponent = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsComponent>(i));
            if (nullptr != priorPhysicsComponent && priorPhysicsComponent.get() != this)
            {
                Ogre::String message = "[PhysicsComponent] Cannot add physics component, because the game object: " + this->gameObjectPtr->getName() + " does already have a kind of physics component.";
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, message);

                boost::shared_ptr<EventDataFeedback> eventDataFeedback(new EventDataFeedback(false, message));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataFeedback);
                return false;
            }
        }*/
        return true;
    }

    PhysicsComponent::~PhysicsComponent()
    {
    }

    bool PhysicsComponent::connect(void)
    {
        GameObjectComponent::connect();

        return true;
    }

    bool PhysicsComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();
        if (nullptr != this->physicsBody)
        {
            GraphicsModule::getInstance()->removeTrackedNode(this->gameObjectPtr->getSceneNode());

            this->physicsBody->setVelocity(Ogre::Vector3::ZERO);
            this->physicsBody->setOmega(Ogre::Vector3::ZERO);
            this->physicsBody->setForce(Ogre::Vector3::ZERO);
            this->physicsBody->setTorque(Ogre::Vector3::ZERO);
        }

        return true;
    }

    void PhysicsComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        // delete the body
        this->destroyBody();
        // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsComponent] Destructor physics component for game object: " + this->gameObjectPtr->getName());
    }

    OgreNewt::CollisionPtr PhysicsComponent::createDynamicCollision(Ogre::Vector3& inertia, const Ogre::Vector3& collisionSize, const Ogre::Vector3& collisionPosition, const Ogre::Quaternion& collisionOrientation, Ogre::Vector3& massOrigin,
        unsigned int categoryId)
    {
        Ogre::Vector3 tempCollisionSize = collisionSize;
        if (Ogre::Vector3::ZERO == collisionSize)
        {
            tempCollisionSize = this->gameObjectPtr->getSize();
        }

        OgreNewt::CollisionPtr collisionPtr;

        if (this->collisionType->getListSelectedValue() == "ConvexHull")
        {
            Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
            OgreNewt::CollisionPrimitives::ConvexHull* col = nullptr;

            if (nullptr != item)
            {
                col = new OgreNewt::CollisionPrimitives::ConvexHull(this->ogreNewt, item, categoryId, collisionOrientation, collisionPosition, 0.001f, this->gameObjectPtr->getSceneNode()->getScale());
            }

            if (nullptr == col)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[PhysicsComponent] Mesh does not exist for: " + this->gameObjectPtr->getName() + ". This will cause a crash! Check your scene file if the gameobject has a mesh which does exist!");
                return OgreNewt::CollisionPtr();
            }

            if (Ogre::Vector3::ZERO != collisionSize)
            {
                col->scaleCollision(collisionSize);
            }

            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
            // calculate interia and mass center of the body
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "ConcaveHull")
        {
            OgreNewt::CollisionPrimitives::ConcaveHull* col = new OgreNewt::CollisionPrimitives::ConcaveHull(this->ogreNewt, this->gameObjectPtr->getMovableObject<Ogre::Item>(), categoryId, 0.001, this->gameObjectPtr->getSceneNode()->getScale());

            if (Ogre::Vector3::ZERO != collisionSize)
            {
                col->scaleCollision(collisionSize);
            }

            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
            // calculate interia and mass center of the body
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Box")
        {
            OgreNewt::CollisionPrimitives::Box* col = new OgreNewt::CollisionPrimitives::Box(this->ogreNewt, tempCollisionSize, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Capsule")
        {
            if (Ogre::Vector3::ZERO == collisionSize)
            {
                tempCollisionSize.y *= 0.5f;
            }

            OgreNewt::CollisionPrimitives::Capsule* col;
            // Check if all vector components are used. In this case the developer may construct a really custom capsule
            if (tempCollisionSize.z != 0.0f)
            {
                col = new OgreNewt::CollisionPrimitives::Capsule(this->ogreNewt, tempCollisionSize, categoryId, collisionOrientation, collisionPosition);
            }
            else
            {
                // strangly the position must have an offset of size.y / 2
                col = new OgreNewt::CollisionPrimitives::Capsule(this->ogreNewt, tempCollisionSize.x, tempCollisionSize.y, categoryId, collisionOrientation, collisionPosition);
            }

            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "ChamferCylinder")
        {
            if (Ogre::Vector3::ZERO == collisionSize)
            {
                tempCollisionSize.y *= 0.5f;
            }

            OgreNewt::CollisionPrimitives::ChamferCylinder* col = new OgreNewt::CollisionPrimitives::ChamferCylinder(this->ogreNewt, tempCollisionSize.x, tempCollisionSize.y, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Cone")
        {
            if (Ogre::Vector3::ZERO == collisionSize)
            {
                tempCollisionSize.y *= 0.5f;
            }

            OgreNewt::CollisionPrimitives::Cone* col = new OgreNewt::CollisionPrimitives::Cone(this->ogreNewt, tempCollisionSize.x, tempCollisionSize.y, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Cylinder")
        {
            if (Ogre::Vector3::ZERO == collisionSize)
            {
                tempCollisionSize.y *= 0.5f;
            }

            OgreNewt::CollisionPrimitives::Cylinder* col = new OgreNewt::CollisionPrimitives::Cylinder(this->ogreNewt, tempCollisionSize.x, tempCollisionSize.y, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Ellipsoid") // can also be a sphere
        {
            OgreNewt::CollisionPrimitives::Ellipsoid* col = new OgreNewt::CollisionPrimitives::Ellipsoid(this->ogreNewt, tempCollisionSize, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Pyramid")
        {
            OgreNewt::CollisionPrimitives::Pyramid* col = new OgreNewt::CollisionPrimitives::Pyramid(this->ogreNewt, tempCollisionSize, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Sled")
        {
            // Size: x = width, y = height, z = length
            OgreNewt::CollisionPrimitives::Sled* col = new OgreNewt::CollisionPrimitives::Sled(this->ogreNewt, tempCollisionSize, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else
        {
            OgreNewt::CollisionPrimitives::Null* col = new OgreNewt::CollisionPrimitives::Null(this->ogreNewt);
            collisionPtr = OgreNewt::CollisionPtr(col);
        }
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsComponent] calculated volume: " + Ogre::StringConverter::toString(this->volume) + " for: " + this->gameObjectPtr->getName());

        return collisionPtr;
    }

    OgreNewt::CollisionPtr PhysicsComponent::createDynamicCollision(Ogre::Vector3& inertia, const Ogre::Vector3& collisionPosition, const Ogre::Quaternion& collisionOrientation, Ogre::Vector3& massOrigin, unsigned int categoryId)
    {
        if (this->collisionType->getListSelectedValue() == "ConvexHull")
        {
            Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
            OgreNewt::CollisionPrimitives::ConvexHull* col = nullptr;

            col = new OgreNewt::CollisionPrimitives::ConvexHull(this->ogreNewt, item, categoryId, collisionOrientation, collisionPosition, 0.001f, this->gameObjectPtr->getSceneNode()->getScale());

            if (nullptr == col)
            {
                return OgreNewt::CollisionPtr();
            }

            this->volume = col->calculateVolume();
            this->collisionPtr = OgreNewt::CollisionPtr(col);
            // calculate interia and mass center of the body
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "ConcaveHull")
        {
            OgreNewt::CollisionPrimitives::ConcaveHull* col = new OgreNewt::CollisionPrimitives::ConcaveHull(this->ogreNewt, this->gameObjectPtr->getMovableObject<Ogre::Item>(), categoryId, 0.001, this->gameObjectPtr->getSceneNode()->getScale());
            this->volume = col->calculateVolume();
            this->collisionPtr = OgreNewt::CollisionPtr(col);
            // calculate interia and mass center of the body
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Box")
        {
            OgreNewt::CollisionPrimitives::Box* col = new OgreNewt::CollisionPrimitives::Box(this->ogreNewt, this->gameObjectPtr->getSize(), categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            this->collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Capsule")
        {
            // strangly the position must have an offset of size.y / 2
            OgreNewt::CollisionPrimitives::Capsule* col = new OgreNewt::CollisionPrimitives::Capsule(this->ogreNewt, this->gameObjectPtr->getSize().x / 2.0f, this->gameObjectPtr->getSize().y, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            this->collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "ChamferCylinder")
        {
            OgreNewt::CollisionPrimitives::ChamferCylinder* col =
                new OgreNewt::CollisionPrimitives::ChamferCylinder(this->ogreNewt, this->gameObjectPtr->getSize().x / 2.0f, this->gameObjectPtr->getSize().y, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            this->collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Cone")
        {
            OgreNewt::CollisionPrimitives::Cone* col = new OgreNewt::CollisionPrimitives::Cone(this->ogreNewt, this->gameObjectPtr->getSize().x / 2.0f, this->gameObjectPtr->getSize().y, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            this->collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Cylinder")
        {
            OgreNewt::CollisionPrimitives::Cylinder* col = new OgreNewt::CollisionPrimitives::Cylinder(this->ogreNewt, this->gameObjectPtr->getSize().x / 2.0f, this->gameObjectPtr->getSize().y, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            this->collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Ellipsoid") // can also be a sphere
        {
            OgreNewt::CollisionPrimitives::Ellipsoid* col = new OgreNewt::CollisionPrimitives::Ellipsoid(this->ogreNewt, this->gameObjectPtr->getSize() / 2.0f, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            this->collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Pyramid")
        {
            OgreNewt::CollisionPrimitives::Pyramid* col = new OgreNewt::CollisionPrimitives::Pyramid(this->ogreNewt, this->gameObjectPtr->getSize(), categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            this->collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else if (this->collisionType->getListSelectedValue() == "Sled")
        {
            OgreNewt::CollisionPrimitives::Sled* col = new OgreNewt::CollisionPrimitives::Sled(this->ogreNewt, this->gameObjectPtr->getSize(), categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            this->collisionPtr = OgreNewt::CollisionPtr(col);
            col->calculateInertialMatrix(inertia, massOrigin);
        }
        else
        {
            OgreNewt::CollisionPrimitives::Null* col = new OgreNewt::CollisionPrimitives::Null(this->ogreNewt);
            this->collisionPtr = OgreNewt::CollisionPtr(col);
        }
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsComponent] calculated volume: " + Ogre::StringConverter::toString(this->volume) + " for: " + this->gameObjectPtr->getName());

        return this->collisionPtr;
    }

    OgreNewt::CollisionPtr PhysicsComponent::createCollisionPrimitive(const Ogre::String& collisionType, const Ogre::Vector3& collisionPosition, const Ogre::Quaternion& collisionOrientation, const Ogre::Vector3& collisionSize, Ogre::Vector3& inertia,
        Ogre::Vector3& massOrigin, unsigned int categoryId)
    {
        // convex hull is not possible, because an entity would be required
        if (collisionType == "ConvexHull")
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsComponent] Could not create convex hull collision, because this type is no primitive type!");
            return OgreNewt::CollisionPtr();
        }
        else if (collisionType == "ConcaveHull")
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsComponent] Could not create concave hull collision, because this type is no primitive type!");
            return OgreNewt::CollisionPtr();
        }

        OgreNewt::CollisionPtr collisionPtr;

        if (collisionType == "Box")
        {
            OgreNewt::CollisionPrimitives::Box* col = new OgreNewt::CollisionPrimitives::Box(this->ogreNewt, collisionSize, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            col->calculateInertialMatrix(inertia, massOrigin);
            collisionPtr = OgreNewt::CollisionPtr(col);
        }
        else if (collisionType == "Capsule")
        {
            // strangly the position must have an offset of size.y / 2
            OgreNewt::CollisionPrimitives::Capsule* col = new OgreNewt::CollisionPrimitives::Capsule(this->ogreNewt, collisionSize.x, collisionSize.y, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            col->calculateInertialMatrix(inertia, massOrigin);
            collisionPtr = OgreNewt::CollisionPtr(col);
        }
        else if (collisionType == "ChamferCylinder")
        {
            OgreNewt::CollisionPrimitives::ChamferCylinder* col = new OgreNewt::CollisionPrimitives::ChamferCylinder(this->ogreNewt, collisionSize.x, collisionSize.y, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
        }
        else if (collisionType == "Cone")
        {
            OgreNewt::CollisionPrimitives::Cone* col = new OgreNewt::CollisionPrimitives::Cone(this->ogreNewt, collisionSize.x, collisionSize.y, categoryId, collisionOrientation, collisionPosition);

            col->calculateInertialMatrix(inertia, massOrigin);
            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
        }
        else if (collisionType == "Cylinder")
        {
            OgreNewt::CollisionPrimitives::Cylinder* col = new OgreNewt::CollisionPrimitives::Cylinder(this->ogreNewt, collisionSize.x, collisionSize.y, categoryId, collisionOrientation, collisionPosition);

            col->calculateInertialMatrix(inertia, massOrigin);
            this->volume = col->calculateVolume();
            collisionPtr = OgreNewt::CollisionPtr(col);
        }
        else if (collisionType == "Ellipsoid") // can also be a sphere
        {
            OgreNewt::CollisionPrimitives::Ellipsoid* col = new OgreNewt::CollisionPrimitives::Ellipsoid(this->ogreNewt, collisionSize, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            col->calculateInertialMatrix(inertia, massOrigin);
            collisionPtr = OgreNewt::CollisionPtr(col);
        }
        else if (collisionType == "Pyramid")
        {
            OgreNewt::CollisionPrimitives::Pyramid* col = new OgreNewt::CollisionPrimitives::Pyramid(this->ogreNewt, collisionSize, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            col->calculateInertialMatrix(inertia, massOrigin);
            collisionPtr = OgreNewt::CollisionPtr(col);
        }
        else if (collisionType == "Sled")
        {
            OgreNewt::CollisionPrimitives::Sled* col = new OgreNewt::CollisionPrimitives::Sled(this->ogreNewt, collisionSize, categoryId, collisionOrientation, collisionPosition);

            this->volume = col->calculateVolume();
            col->calculateInertialMatrix(inertia, massOrigin);
            collisionPtr = OgreNewt::CollisionPtr(col);
        }
        /*else
        {
            OgreNewt::CollisionPrimitives::Null* col = new OgreNewt::CollisionPrimitives::Null(this->ogreNewt);
            collisionPtr = OgreNewt::CollisionPtr(col);
        }*/

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsComponent] calculated volume: " + Ogre::StringConverter::toString(this->volume) + " for: " + this->gameObjectPtr->getName());

        return collisionPtr;
    }

    OgreNewt::CollisionPtr PhysicsComponent::createDeformableCollision(OgreNewt::CollisionPtr collisionPtr)
    {
        /*OgreNewt::CollisionPrimitives::TetrahedraDeformableCollision* deformableCollision = new OgreNewt::CollisionPrimitives::TetrahedraDeformableCollision(
            this->ogreNewt, collisionPtr->getNewtonCollision(), 0);

        collisionPtr = OgreNewt::CollisionPtr(deformableCollision);
        return collisionPtr;*/

        return OgreNewt::CollisionPtr();
    }

    OgreNewt::CollisionPtr PhysicsComponent::getWeightedBoneConvexHull(Ogre::v1::OldBone* bone, Ogre::v1::MeshPtr mesh, Ogre::Real minWeight, Ogre::Vector3& inertia, Ogre::Vector3& massOrigin, unsigned int categoryId,
        const Ogre::Vector3& offsetPosition, const Ogre::Quaternion& offsetOrientation, const Ogre::Vector3& scale)
    {
        std::vector<Ogre::Vector3> vertexVector;

        // for this bone, gather all of the vertices linked to it, and make an individual convex hull.
        std::string boneName = bone->getName();
        unsigned int boneIndex = bone->getHandle();

        Ogre::Vector3 bonePosition = (-bone->_getBindingPoseInversePosition()) /*- offsetPosition*/;
        Ogre::Quaternion boneOrientation = bone->_getBindingPoseInverseOrientation().Inverse() /** offsetOrientation*/;

        Ogre::Vector3 bonescale = Ogre::Vector3::UNIT_SCALE / (bone->_getBindingPoseInverseScale() * scale);

        Ogre::Matrix4 invMatrix;
        invMatrix.makeInverseTransform(bonePosition, bonescale, boneOrientation);

        unsigned int num_sub = mesh->getNumSubMeshes();

        for (unsigned int i = 0; i < num_sub; i++)
        {
            Ogre::v1::SubMesh* submesh = mesh->getSubMesh(i);
            Ogre::v1::SubMesh::BoneAssignmentIterator bai = submesh->getBoneAssignmentIterator();

            Ogre::v1::VertexDeclaration* decl;
            const Ogre::v1::VertexElement* elem;
            float* posPtr;
            // size_t count;
            Ogre::v1::VertexData* data = nullptr;

            if (submesh->useSharedVertices)
            {
                data = mesh->sharedVertexData[0];
                // count = data->vertexCount;
                decl = data->vertexDeclaration;
                elem = decl->findElementBySemantic(Ogre::VES_POSITION);
            }
            else
            {
                data = submesh->vertexData[0];
                // count = data->vertexCount;
                decl = data->vertexDeclaration;
                elem = decl->findElementBySemantic(Ogre::VES_POSITION);
            }

            // size_t start = data->vertexStart;
            // pointer
            Ogre::v1::HardwareVertexBufferSharedPtr sptr = data->vertexBufferBinding->getBuffer(elem->getSource());
            unsigned char* ptr = static_cast<unsigned char*>(sptr->lock(Ogre::v1::HardwareBuffer::HBL_READ_ONLY));
            unsigned char* offsetVertex;

            while (bai.hasMoreElements())
            {
                Ogre::VertexBoneAssignment vba = bai.getNext();
                if (vba.boneIndex == boneIndex)
                {
                    // found a vertex that is attached to this bone.
                    if (vba.weight >= minWeight)
                    {
                        // get offset to Position data!
                        offsetVertex = ptr + (vba.vertexIndex * sptr->getVertexSize());
                        elem->baseVertexPointerToElement(offsetVertex, &posPtr);

                        Ogre::Vector3 vert;
                        vert.x = *posPtr;
                        posPtr++;
                        vert.y = *posPtr;
                        posPtr++;
                        vert.z = *posPtr;
                        // apply transformation in to local space.
                        vert = invMatrix * vert;

                        vertexVector.push_back(vert);
                        // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[RagDoll] vertex found! id:" + Ogre::StringConverter::toString(vba.vertexIndex));
                    }
                }
            }
            sptr->unlock();
        }

        // okay, we have gathered all verts for this bone, make a convex hull!
        unsigned int numVerts = static_cast<unsigned int>(vertexVector.size());

        // Degeneriert = zu wenige Punkte oder (fast) flach/linienförmig -> Newton baut keinen gültigen Hull
        bool degenerate = numVerts < 4;
        if (false == degenerate)
        {
            Ogre::Vector3 minV = vertexVector[0];
            Ogre::Vector3 maxV = vertexVector[0];
            for (const Ogre::Vector3& v : vertexVector)
            {
                minV.makeFloor(v);
                maxV.makeCeil(v);
            }
            const Ogre::Vector3 ext = maxV - minV;
            const Ogre::Real eps = 1e-3f;
            degenerate = (ext.x < eps || ext.y < eps || ext.z < eps);
        }

        if (true == degenerate)
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsComponent] Degenerate hull for bone: '" + boneName + "' (" + Ogre::StringConverter::toString(numVerts) + " verts, minWeight " +
                                                                                Ogre::StringConverter::toString(minWeight) + "), game object: '" + this->gameObjectPtr->getName() + "', creating box hull.");

            OgreNewt::CollisionPrimitives::Box* tempCol = new OgreNewt::CollisionPrimitives::Box(this->ogreNewt, Ogre::Vector3(0.1f, 0.1f, 0.1f) * scale, categoryId, offsetOrientation, offsetPosition);
            tempCol->calculateInertialMatrix(inertia, massOrigin);
            return OgreNewt::CollisionPtr(tempCol);
        }
        Ogre::Vector3* verts = new Ogre::Vector3[numVerts];
        unsigned int j = 0;
        while (!vertexVector.empty())
        {
            verts[j] = vertexVector.back();
            vertexVector.pop_back();
            j++;
        }

        OgreNewt::CollisionPrimitives::ConvexHull* tempCol = new OgreNewt::CollisionPrimitives::ConvexHull(this->ogreNewt, verts, numVerts, categoryId, offsetOrientation, offsetPosition);
        tempCol->calculateInertialMatrix(inertia, massOrigin);
        OgreNewt::CollisionPtr col = OgreNewt::CollisionPtr(tempCol);

        delete[] verts;

        return col;
    }

    // Helper function to find bone index in skeleton
    size_t PhysicsComponent::findBoneIndex(Ogre::SkeletonInstance* skelInstance, Ogre::Bone* bone)
    {
        size_t numBones = skelInstance->getNumBones();
        for (size_t i = 0; i < numBones; ++i)
        {
            if (skelInstance->getBone(i) == bone)
            {
                return i;
            }
        }
        return size_t(-1);
    }

    // Helper function to convert SimpleMatrixAf4x3 to Matrix4
    Ogre::Matrix4 PhysicsComponent::convertSimpleMatrixToMatrix4(const Ogre::SimpleMatrixAf4x3& simpleMatrix)
    {
        Ogre::Matrix4 mat;
        simpleMatrix.store(&mat);
        return mat;
    }

    // Extract vertices from a VAO that are weighted to a specific bone
    void PhysicsComponent::extractVerticesFromVAO(const Ogre::VertexArrayObject* vao, size_t targetBoneIndex, Ogre::Real minWeight, const Ogre::Matrix4& invMatrix, std::vector<Ogre::Vector3>& vertexVector)
    {
        if (!vao)
        {
            return;
        }

        // Cast away const � readRequests/mapAsyncTickets are non-const but only create
        // temporary read tickets, so this is safe.
        Ogre::VertexArrayObject* mutableVao = const_cast<Ogre::VertexArrayObject*>(vao);

        // Setup read requests for the three semantics we need.
        // readRequests will automatically find the correct buffer for each semantic.
        Ogre::VertexArrayObject::ReadRequestsVec requests;
        requests.push_back(Ogre::VertexArrayObject::ReadRequests(Ogre::VES_POSITION));
        requests.push_back(Ogre::VertexArrayObject::ReadRequests(Ogre::VES_BLEND_WEIGHTS));
        requests.push_back(Ogre::VertexArrayObject::ReadRequests(Ogre::VES_BLEND_INDICES));

        try
        {
            mutableVao->readRequests(requests, 0, 0, true);
            mutableVao->mapAsyncTickets(requests);
        }
        catch (Ogre::Exception&)
        {
            // This submesh doesn't have skinning data (no blend weights/indices)
            return;
        }

        size_t numVertices = requests[0].vertexBuffer->getNumElements();

        // Pre-allocate space in vector to avoid reallocations
        vertexVector.reserve(vertexVector.size() + numVertices / 10);

        for (size_t vertIdx = 0; vertIdx < numVertices; ++vertIdx)
        {
            // ========== POSITION ==========
            Ogre::Vector3 worldPos;
            if (requests[0].type == Ogre::VET_HALF4)
            {
                const Ogre::uint16* posData = reinterpret_cast<const Ogre::uint16*>(requests[0].data);
                worldPos.x = Ogre::Bitwise::halfToFloat(posData[0]);
                worldPos.y = Ogre::Bitwise::halfToFloat(posData[1]);
                worldPos.z = Ogre::Bitwise::halfToFloat(posData[2]);
            }
            else // VET_FLOAT3
            {
                const float* posData = reinterpret_cast<const float*>(requests[0].data);
                worldPos.x = posData[0];
                worldPos.y = posData[1];
                worldPos.z = posData[2];
            }

            // ========== BLEND WEIGHTS ==========
            float weights[4] = {0.0f, 0.0f, 0.0f, 0.0f};

            if (requests[1].type == Ogre::VET_FLOAT4)
            {
                const float* weightData = reinterpret_cast<const float*>(requests[1].data);
                weights[0] = weightData[0];
                weights[1] = weightData[1];
                weights[2] = weightData[2];
                weights[3] = weightData[3];
            }
            else if (requests[1].type == Ogre::VET_UBYTE4_NORM)
            {
                // 4 normalized bytes: value / 255.0f
                const Ogre::uint8* weightData = reinterpret_cast<const Ogre::uint8*>(requests[1].data);
                weights[0] = static_cast<float>(weightData[0]) / 255.0f;
                weights[1] = static_cast<float>(weightData[1]) / 255.0f;
                weights[2] = static_cast<float>(weightData[2]) / 255.0f;
                weights[3] = static_cast<float>(weightData[3]) / 255.0f;
            }
            else if (requests[1].type == Ogre::VET_USHORT4_NORM)
            {
                // 4 normalized ushorts: value / 65535.0f
                const Ogre::uint16* weightData = reinterpret_cast<const Ogre::uint16*>(requests[1].data);
                weights[0] = static_cast<float>(weightData[0]) / 65535.0f;
                weights[1] = static_cast<float>(weightData[1]) / 65535.0f;
                weights[2] = static_cast<float>(weightData[2]) / 65535.0f;
                weights[3] = static_cast<float>(weightData[3]) / 65535.0f;
            }
            else if (requests[1].type == Ogre::VET_HALF4)
            {
                const Ogre::uint16* weightData = reinterpret_cast<const Ogre::uint16*>(requests[1].data);
                weights[0] = Ogre::Bitwise::halfToFloat(weightData[0]);
                weights[1] = Ogre::Bitwise::halfToFloat(weightData[1]);
                weights[2] = Ogre::Bitwise::halfToFloat(weightData[2]);
                weights[3] = Ogre::Bitwise::halfToFloat(weightData[3]);
            }
            else if (requests[1].type == Ogre::VET_HALF2)
            {
                const Ogre::uint16* weightData = reinterpret_cast<const Ogre::uint16*>(requests[1].data);
                weights[0] = Ogre::Bitwise::halfToFloat(weightData[0]);
                weights[1] = Ogre::Bitwise::halfToFloat(weightData[1]);
            }
            else if (requests[1].type == Ogre::VET_FLOAT2)
            {
                const float* weightData = reinterpret_cast<const float*>(requests[1].data);
                weights[0] = weightData[0];
                weights[1] = weightData[1];
            }
            else if (requests[1].type == Ogre::VET_FLOAT1)
            {
                const float* weightData = reinterpret_cast<const float*>(requests[1].data);
                weights[0] = weightData[0];
            }

            // ========== BLEND INDICES ==========
            Ogre::uint16 boneIndices[4] = {0, 0, 0, 0};

            if (requests[2].type == Ogre::VET_UBYTE4)
            {
                // Most common: 4 x uint8 bone indices
                const Ogre::uint8* indexData = reinterpret_cast<const Ogre::uint8*>(requests[2].data);
                boneIndices[0] = static_cast<Ogre::uint16>(indexData[0]);
                boneIndices[1] = static_cast<Ogre::uint16>(indexData[1]);
                boneIndices[2] = static_cast<Ogre::uint16>(indexData[2]);
                boneIndices[3] = static_cast<Ogre::uint16>(indexData[3]);
            }
            else if (requests[2].type == Ogre::VET_USHORT4)
            {
                // For skeletons with > 255 bones
                const Ogre::uint16* indexData = reinterpret_cast<const Ogre::uint16*>(requests[2].data);
                boneIndices[0] = indexData[0];
                boneIndices[1] = indexData[1];
                boneIndices[2] = indexData[2];
                boneIndices[3] = indexData[3];
            }
            else if (requests[2].type == Ogre::VET_SHORT4)
            {
                const Ogre::int16* indexData = reinterpret_cast<const Ogre::int16*>(requests[2].data);
                boneIndices[0] = static_cast<Ogre::uint16>(indexData[0]);
                boneIndices[1] = static_cast<Ogre::uint16>(indexData[1]);
                boneIndices[2] = static_cast<Ogre::uint16>(indexData[2]);
                boneIndices[3] = static_cast<Ogre::uint16>(indexData[3]);
            }

            // Check all bone influences (up to 4 per vertex)
            bool vertexAdded = false;
            for (int influenceIdx = 0; influenceIdx < 4 && !vertexAdded; ++influenceIdx)
            {
                if (boneIndices[influenceIdx] == static_cast<Ogre::uint16>(targetBoneIndex) && weights[influenceIdx] >= minWeight)
                {
                    Ogre::Vector3 localPos = invMatrix * worldPos;
                    vertexVector.push_back(localPos);
                    vertexAdded = true;
                }
            }

            // Advance data pointers by stride (same pattern as MeshModifyComponent)
            requests[0].data += requests[0].vertexBuffer->getBytesPerElement();
            requests[1].data += requests[1].vertexBuffer->getBytesPerElement();
            requests[2].data += requests[2].vertexBuffer->getBytesPerElement();
        }

        // Unmap async tickets
        mutableVao->unmapAsyncTickets(requests);
    }

    // Main function to get weighted bone convex hull for V2
    OgreNewt::CollisionPtr PhysicsComponent::getWeightedBoneConvexHullV2(Ogre::Bone* bone, Ogre::Item* item, Ogre::Real minWeight, Ogre::Vector3& inertia, Ogre::Vector3& massOrigin, unsigned int categoryId, const Ogre::Vector3& offsetPosition,
        const Ogre::Quaternion& offsetOrientation, const Ogre::Vector3& scale)
    {
        std::vector<Ogre::Vector3> vertexVector;

        if (nullptr == bone || nullptr == item)
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsComponent] Invalid bone or item provided");

            OgreNewt::CollisionPrimitives::Box* tempCol = new OgreNewt::CollisionPrimitives::Box(this->ogreNewt, Ogre::Vector3(0.1f, 0.1f, 0.1f) * scale, categoryId, offsetOrientation, offsetPosition);
            tempCol->calculateInertialMatrix(inertia, massOrigin);
            return OgreNewt::CollisionPtr(tempCol);
        }

        Ogre::SkeletonInstance* skelInstance = item->getSkeletonInstance();
        const Ogre::MeshPtr& mesh = item->getMesh();

        if (nullptr == skelInstance || mesh.isNull())
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsComponent] Item has no skeleton or mesh");

            OgreNewt::CollisionPrimitives::Box* tempCol = new OgreNewt::CollisionPrimitives::Box(this->ogreNewt, Ogre::Vector3(0.1f, 0.1f, 0.1f) * scale, categoryId, offsetOrientation, offsetPosition);
            tempCol->calculateInertialMatrix(inertia, massOrigin);
            return OgreNewt::CollisionPtr(tempCol);
        }

        size_t boneIndex = this->findBoneIndex(skelInstance, bone);
        if (size_t(-1) == boneIndex)
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsComponent] Bone not found in skeleton");

            OgreNewt::CollisionPrimitives::Box* tempCol = new OgreNewt::CollisionPrimitives::Box(this->ogreNewt, Ogre::Vector3(0.1f, 0.1f, 0.1f) * scale, categoryId, offsetOrientation, offsetPosition);
            tempCol->calculateInertialMatrix(inertia, massOrigin);
            return OgreNewt::CollisionPtr(tempCol);
        }

        Ogre::String boneName = bone->getName();

        // Cached from an earlier ragdoll of the same mesh and bone? Then skip the whole vertex extraction, see getBoneHullCache().
        const BoneHullKey hullKey{mesh.get(), mesh->getStateCount(), boneIndex, minWeight, scale.x, scale.y, scale.z};
        auto cachedHullIt = getBoneHullCache().find(hullKey);
        if (cachedHullIt != getBoneHullCache().end())
        {
            const std::vector<Ogre::Vector3>& cachedVertices = cachedHullIt->second;
            OgreNewt::CollisionPrimitives::ConvexHull* cachedCol = new OgreNewt::CollisionPrimitives::ConvexHull(this->ogreNewt, cachedVertices.data(), static_cast<unsigned int>(cachedVertices.size()), categoryId, offsetOrientation, offsetPosition);
            cachedCol->calculateInertialMatrix(inertia, massOrigin);
            return OgreNewt::CollisionPtr(cachedCol);
        }

        // resetToPose() throws the current pose away, and this function is called PER rag bone. Without
        // saving it, the RagBone constructor of the next bone reads a skeleton whose pose the previous
        // hull has reset to bind - including the 'Pose' entry from the .rag file. So: save the local
        // transforms of all bones, go to bind pose, compute, restore.
        const size_t numBones = skelInstance->getNumBones();

        std::vector<Ogre::Vector3> savedBonePositions;
        std::vector<Ogre::Quaternion> savedBoneOrientations;
        std::vector<Ogre::Vector3> savedBoneScales;

        savedBonePositions.reserve(numBones);
        savedBoneOrientations.reserve(numBones);
        savedBoneScales.reserve(numBones);

        for (size_t idx = 0; idx < numBones; idx++)
        {
            Ogre::Bone* savedBone = skelInstance->getBone(idx);

            savedBonePositions.push_back(savedBone->getPosition());
            savedBoneOrientations.push_back(savedBone->getOrientation());
            savedBoneScales.push_back(savedBone->getScale());
        }

        // Bind pose
        skelInstance->resetToPose();
        skelInstance->update();

        std::vector<Ogre::Vector3> childBindPositions;
        for (size_t idx = 0; idx < numBones; idx++)
        {
            Ogre::Bone* candidate = skelInstance->getBone(idx);
            if (candidate->getParent() == bone)
            {
                Ogre::Matrix4 childMat;
                candidate->_getLocalSpaceTransform().store(&childMat);
                childBindPositions.push_back(childMat.getTrans());
            }
        }

        // Do NOT use _getFullTransform() here. In Ogre-Next that is the SKINNING matrix
        // (derived * inverseBindPose), which right after resetToPose() is the identity matrix by
        // definition - invMatrix would then not transform into bone space at all and the hull would
        // cover half the model instead of the bone.
        // _getLocalSpaceTransform() returns the accumulated bone transform in SKELETON space and is the
        // V2 counterpart of v1 _getDerivedPosition/Orientation, which is what v1 builds its
        // _getBindingPoseInverse* from. extractBoneDerivedTransform uses the same function.
        Ogre::Matrix4 bindPoseMat4;
        bone->_getLocalSpaceTransform().store(&bindPoseMat4);

        // Decompose the bind pose transform DIRECTLY - do not invert the matrix first.
        //
        // v1 looks like it works on an inverse, but its _getBindingPoseInverse* values are stored
        // COMPONENT WISE, not as a real matrix inverse:
        //     mBindDerivedInversePosition    = -_getDerivedPosition();
        //     mBindDerivedInverseScale       = Vector3::UNIT_SCALE / _getDerivedScale();
        //     mBindDerivedInverseOrientation = _getDerivedOrientation().Inverse();
        // so v1's -_getBindingPoseInversePosition() is exactly derivedPos and
        // _getBindingPoseInverseOrientation().Inverse() is exactly derivedOri. v1 therefore simply uses
        // the bind pose DERIVED transform.
        //
        // Inverting the matrix and taking its translation gives -R^-1 * t instead of t, so every hull
        // ends up displaced by its own rotated position - the shapes are right, the places are not.
        Ogre::Vector3 bindPos;
        Ogre::Vector3 bindScale;
        Ogre::Quaternion bindOrient;
        bindPoseMat4.decomposition(bindPos, bindScale, bindOrient);

        // Restore the pose, see above
        for (size_t idx = 0; idx < numBones; idx++)
        {
            Ogre::Bone* savedBone = skelInstance->getBone(idx);

            savedBone->setPosition(savedBonePositions[idx]);
            savedBone->setOrientation(savedBoneOrientations[idx]);
            savedBone->setScale(savedBoneScales[idx]);
        }
        skelInstance->update();

        // offsetPosition/offsetOrientation do NOT belong in this transform. v1 deliberately commented
        // them out here and passes them to the ConvexHull constructor instead - the V2 version did the
        // opposite on both counts. From here on this is exactly the v1 math.
        // Same three values v1 ends up with: derivedPos, derivedScale / scale, derivedOri.
        Ogre::Vector3 bonePosition = bindPos;
        Ogre::Vector3 boneScale = bindScale / scale;
        Ogre::Quaternion boneOrientation = bindOrient;

        Ogre::Matrix4 invMatrix;
        invMatrix.makeInverseTransform(bonePosition, boneScale, boneOrientation);

        // Extract vertices
        // Gewichts-Stufen: erst der Wert aus der .rag, dann schrittweise weicher
        std::vector<Ogre::Real> thresholds;
        thresholds.push_back(minWeight);
        const Ogre::Real steps[] = {0.35f, 0.2f, 0.1f, 0.02f};
        for (Ogre::Real s : steps)
        {
            if (s < thresholds.back())
            {
                thresholds.push_back(s);
            }
        }

        const unsigned int numSubMeshes = mesh->getNumSubMeshes();
        bool valid = false;
        Ogre::Real usedWeight = minWeight;

        for (Ogre::Real threshold : thresholds)
        {
            vertexVector.clear();
            for (unsigned int subMeshIdx = 0; subMeshIdx < numSubMeshes; ++subMeshIdx)
            {
                const Ogre::SubMesh* subMesh = mesh->getSubMesh(subMeshIdx);
                const Ogre::VertexArrayObjectArray& vaos = subMesh->mVao[Ogre::VpNormal];

                for (const Ogre::VertexArrayObject* vao : vaos)
                {
                    this->extractVerticesFromVAO(vao, boneIndex, threshold, invMatrix, vertexVector);
                }
            }
            removeDuplicateVertices(vertexVector);

            if (true == hasVolume(vertexVector, 2.0e-3f))
            {
                valid = true;
                usedWeight = threshold;
                break;
            }
        }

        if (false == valid)
        {
            // Bone hat keine (brauchbaren) Vertices: Hull entlang der Bone-Achse zu den Kindern
            Ogre::Vector3 endPoint = Ogre::Vector3::ZERO;
            if (false == childBindPositions.empty())
            {
                for (const Ogre::Vector3& childPos : childBindPositions)
                {
                    endPoint += invMatrix * childPos;
                }
                endPoint /= static_cast<Ogre::Real>(childBindPositions.size());
            }
            buildBoneAxisHull(endPoint, vertexVector);

            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsComponent] Bone '" + boneName + "' has no weighted volume, using synthetic axis hull. Game object: '" + this->gameObjectPtr->getName() + "'");
        }
        else
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_NORMAL,
                "[PhysicsComponent] Bone '" + boneName + "': " + Ogre::StringConverter::toString(vertexVector.size()) + " unique verts at weight " + Ogre::StringConverter::toString(usedWeight));
        }

        // Remember the vertices for the next ragdoll of this mesh and bone
        getBoneHullCache()[hullKey] = vertexVector;

        OgreNewt::CollisionPrimitives::ConvexHull* tempCol = new OgreNewt::CollisionPrimitives::ConvexHull(this->ogreNewt, vertexVector.data(), static_cast<unsigned int>(vertexVector.size()), categoryId, offsetOrientation, offsetPosition);
        tempCol->calculateInertialMatrix(inertia, massOrigin);
        return OgreNewt::CollisionPtr(tempCol);
    }

    OgreNewt::CollisionPtr PhysicsComponent::serializeTreeCollision(const Ogre::String& scenePath, unsigned int categoryId, bool overwrite)
    {
        if (true == scenePath.empty())
        {
            return OgreNewt::CollisionPtr();
        }

        Ogre::String serializeCollisionPath = scenePath;

        Ogre::String meshName;

        Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr != item)
        {
            meshName = item->getMesh()->getName();
        }
        else
        {
            return OgreNewt::CollisionPtr();
        }

        serializeCollisionPath += "/";
        serializeCollisionPath += meshName;
        //"../media/TestWorld/Meshname.bvh"
        serializeCollisionPath += ".bvh";

        // Check if serialized collision file does exist
        FILE* file;
        file = fopen(serializeCollisionPath.c_str(), "rb");

        if (nullptr == file || true == overwrite)
        {
            OgreNewt::CollisionSerializer saveWorldCollision;
            Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();

            auto start = std::chrono::high_resolution_clock::now();

            this->collisionPtr = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::TreeCollision(this->ogreNewt, item, true, categoryId));

            auto finish = std::chrono::high_resolution_clock::now();
            std::chrono::duration<double, std::milli> elapsed = finish - start;

            if (nullptr == this->collisionPtr)
            {
                return OgreNewt::CollisionPtr();
            }

            Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Created tree collision in " + Ogre::StringConverter::toString(elapsed.count() * 0.001) + "s", Ogre::LML_TRIVIAL);

            Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Writing collision for tree in file:" + serializeCollisionPath);
            // Export collision file for faster loading
            saveWorldCollision.exportCollision(this->collisionPtr, serializeCollisionPath);

            boost::shared_ptr<NOWA::EventDataResourceCreated> eventDataResourceCreated(new NOWA::EventDataResourceCreated());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataResourceCreated);
        }

        if (false == overwrite)
        {
            file = fopen(serializeCollisionPath.c_str(), "rb");
            if (nullptr == file)
            {
                Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Could not open the object tree collision file!");

                Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();

                auto start = std::chrono::high_resolution_clock::now();

                OgreNewt::CollisionPtr fallbackCollisionPtr(new OgreNewt::CollisionPrimitives::TreeCollision(this->ogreNewt, item, true, categoryId));

                auto finish = std::chrono::high_resolution_clock::now();
                std::chrono::duration<double, std::milli> elapsed = finish - start;

                Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Created tree collision (fallback, no file) in " + Ogre::StringConverter::toString(elapsed.count() * 0.001) + "s", Ogre::LML_TRIVIAL);

                return fallbackCollisionPtr;
            }
            else
            {
                Ogre::FileHandleDataStream streamFile(file, Ogre::DataStream::READ);
                if (streamFile.size() <= 0)
                {
                    // File is thrash, must be recreated
                    OgreNewt::CollisionSerializer saveWorldCollision;
                    Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();

                    auto start = std::chrono::high_resolution_clock::now();

                    this->collisionPtr = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::TreeCollision(this->ogreNewt, item, true, categoryId));

                    auto finish = std::chrono::high_resolution_clock::now();
                    std::chrono::duration<double, std::milli> elapsed = finish - start;

                    if (nullptr == this->collisionPtr)
                    {
                        return OgreNewt::CollisionPtr();
                    }

                    Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Recreated tree collision (corrupted file) in " + Ogre::StringConverter::toString(elapsed.count() * 0.001) + "s", Ogre::LML_TRIVIAL);

                    Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Writing collision for tree in file:" + serializeCollisionPath);
                    // Export collision file for faster loading
                    saveWorldCollision.exportCollision(this->collisionPtr, serializeCollisionPath);

                    boost::shared_ptr<NOWA::EventDataResourceCreated> eventDataResourceCreated(new NOWA::EventDataResourceCreated());
                    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataResourceCreated);
                }
                else
                {
                    OgreNewt::CollisionSerializer loadWorldCollision;

                    auto start = std::chrono::high_resolution_clock::now();

                    // Import collision from file for faster loading
                    this->collisionPtr = loadWorldCollision.importCollision(streamFile, ogreNewt);

                    auto finish = std::chrono::high_resolution_clock::now();
                    std::chrono::duration<double, std::milli> elapsed = finish - start;

                    Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Imported tree collision from file in " + Ogre::StringConverter::toString(elapsed.count() * 0.001) + "s", Ogre::LML_TRIVIAL);
                }

                streamFile.close();
                fclose(file);
            }
        }

        return this->collisionPtr;
    }

    OgreNewt::CollisionPtr PhysicsComponent::serializeCompoundCollision(const Ogre::String& scenePath, const std::vector<OgreNewt::CollisionPtr>& childCollisions, const Ogre::String& collisionName, unsigned int categoryId, bool overwrite)
    {
        if (scenePath.empty())
        {
            Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Empty scene path for compound serialization", Ogre::LML_CRITICAL);
            return OgreNewt::CollisionPtr();
        }

        if (childCollisions.empty())
        {
            Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] No child collisions provided for compound", Ogre::LML_CRITICAL);
            return OgreNewt::CollisionPtr();
        }

        Ogre::String serializeCollisionPath = scenePath + "/" + collisionName + ".ply";

        // Check if serialized collision file exists
        FILE* file = fopen(serializeCollisionPath.c_str(), "rb");

        if (nullptr == file || true == overwrite)
        {
            if (file)
            {
                fclose(file);
            }

            auto start = std::chrono::high_resolution_clock::now();

            // Create compound collision
            this->collisionPtr = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::CompoundCollision(this->ogreNewt, childCollisions, categoryId));

            if (nullptr == this->collisionPtr)
            {
                Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Failed to create compound collision", Ogre::LML_CRITICAL);
                return OgreNewt::CollisionPtr();
            }

            auto finish = std::chrono::high_resolution_clock::now();
            std::chrono::duration<double, std::milli> elapsed = finish - start;

            Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Created compound with " + Ogre::StringConverter::toString(childCollisions.size()) + " children in " + Ogre::StringConverter::toString(elapsed.count() * 0.001) + "s",
                Ogre::LML_TRIVIAL);

            // Serialize to .ply file
            OgreNewt::CollisionSerializer saveCompoundCollision;
            Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Writing compound collision to file: " + serializeCollisionPath);

            saveCompoundCollision.exportCollision(this->collisionPtr, serializeCollisionPath);

            boost::shared_ptr<NOWA::EventDataResourceCreated> eventDataResourceCreated(new NOWA::EventDataResourceCreated());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataResourceCreated);
        }

        if (false == overwrite)
        {
            file = fopen(serializeCollisionPath.c_str(), "rb");
            if (nullptr == file)
            {
                Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Could not open compound collision file: " + serializeCollisionPath, Ogre::LML_CRITICAL);

                auto start = std::chrono::high_resolution_clock::now();

                // Fallback: create compound directly
                OgreNewt::CollisionPtr fallbackCollisionPtr(new OgreNewt::CollisionPrimitives::CompoundCollision(this->ogreNewt, childCollisions, categoryId));

                auto finish = std::chrono::high_resolution_clock::now();
                std::chrono::duration<double, std::milli> elapsed = finish - start;

                Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Created compound collision (fallback, no file) in " + Ogre::StringConverter::toString(elapsed.count() * 0.001) + "s", Ogre::LML_TRIVIAL);

                return fallbackCollisionPtr;
            }
            else
            {
                Ogre::FileHandleDataStream streamFile(file, Ogre::DataStream::READ);

                if (streamFile.size() <= 0)
                {
                    // File is trash, must be recreated
                    auto start = std::chrono::high_resolution_clock::now();

                    this->collisionPtr = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::CompoundCollision(this->ogreNewt, childCollisions, categoryId));

                    if (nullptr == this->collisionPtr)
                    {
                        streamFile.close();
                        fclose(file);
                        return OgreNewt::CollisionPtr();
                    }

                    auto finish = std::chrono::high_resolution_clock::now();
                    std::chrono::duration<double, std::milli> elapsed = finish - start;

                    Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Recreated compound (corrupted file) in " + Ogre::StringConverter::toString(elapsed.count() * 0.001) + "s", Ogre::LML_TRIVIAL);

                    OgreNewt::CollisionSerializer saveCompoundCollision;
                    saveCompoundCollision.exportCollision(this->collisionPtr, serializeCollisionPath);

                    boost::shared_ptr<NOWA::EventDataResourceCreated> eventDataResourceCreated(new NOWA::EventDataResourceCreated());
                    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataResourceCreated);
                }
                else
                {
                    // Import from file
                    Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Loading compound collision from: " + serializeCollisionPath);

                    OgreNewt::CollisionSerializer loadCompoundCollision;

                    auto start = std::chrono::high_resolution_clock::now();

                    this->collisionPtr = loadCompoundCollision.importCollision(streamFile, this->ogreNewt);

                    auto finish = std::chrono::high_resolution_clock::now();
                    std::chrono::duration<double, std::milli> elapsed = finish - start;

                    Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Imported compound collision from file in " + Ogre::StringConverter::toString(elapsed.count() * 0.001) + "s", Ogre::LML_TRIVIAL);
                }

                streamFile.close();
                fclose(file);
            }
        }

        return this->collisionPtr;
    }

    OgreNewt::CollisionPtr PhysicsComponent::serializeHeightFieldCollision(const Ogre::String& scenePath, unsigned int categoryId, Ogre::Terra* terra, bool overwrite)
    {
        if (true == scenePath.empty())
        {
            return OgreNewt::CollisionPtr();
        }

        Ogre::String serializeCollisionPath = scenePath;
        serializeCollisionPath += "/";
        serializeCollisionPath += this->gameObjectPtr->getName();
        //"../media/TestWorld/gameObjectName.ply"
        serializeCollisionPath += ".ply";

        // Check if serialized collision file does exist
        FILE* file;
        file = fopen(serializeCollisionPath.c_str(), "rb");

        if (nullptr == file || true == overwrite)
        {
            auto start = std::chrono::high_resolution_clock::now();

            this->collisionPtr = this->createHeightFieldCollision(terra);

            auto finish = std::chrono::high_resolution_clock::now();
            std::chrono::duration<double, std::milli> elapsed = finish - start;

            if (nullptr == this->collisionPtr)
            {
                return OgreNewt::CollisionPtr();
            }

            Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Created height field collision in " + Ogre::StringConverter::toString(elapsed.count() * 0.001) + "s", Ogre::LML_TRIVIAL);

            Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Writing collision for tree in file:" + serializeCollisionPath);
            // Export collision file for faster loading

            OgreNewt::CollisionSerializer saveWorldCollision;
            saveWorldCollision.exportCollision(this->collisionPtr, serializeCollisionPath);

            boost::shared_ptr<NOWA::EventDataResourceCreated> eventDataResourceCreated(new NOWA::EventDataResourceCreated());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataResourceCreated);

            return this->collisionPtr;
        }

        if (false == overwrite)
        {
            file = fopen(serializeCollisionPath.c_str(), "rb");
            if (nullptr == file)
            {
                auto start = std::chrono::high_resolution_clock::now();

                this->collisionPtr = this->createHeightFieldCollision(terra);

                auto finish = std::chrono::high_resolution_clock::now();
                std::chrono::duration<double, std::milli> elapsed = finish - start;

                Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Created height field collision (fallback, no file) in " + Ogre::StringConverter::toString(elapsed.count() * 0.001) + "s", Ogre::LML_TRIVIAL);
            }
            else
            {
                Ogre::FileHandleDataStream streamFile(file, Ogre::DataStream::READ);
                // File to small (thrash)
                if (streamFile.size() <= 0)
                {
                    auto start = std::chrono::high_resolution_clock::now();

                    this->collisionPtr = this->createHeightFieldCollision(terra);

                    auto finish = std::chrono::high_resolution_clock::now();
                    std::chrono::duration<double, std::milli> elapsed = finish - start;

                    if (nullptr == this->collisionPtr)
                    {
                        return OgreNewt::CollisionPtr();
                    }

                    Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Recreated height field collision (corrupted file) in " + Ogre::StringConverter::toString(elapsed.count() * 0.001) + "s", Ogre::LML_TRIVIAL);

                    Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Writing collision for tree in file:" + serializeCollisionPath);
                    // Export collision file for faster loading

                    OgreNewt::CollisionSerializer saveWorldCollision;
                    saveWorldCollision.exportCollision(this->collisionPtr, serializeCollisionPath);

                    boost::shared_ptr<NOWA::EventDataResourceCreated> eventDataResourceCreated(new NOWA::EventDataResourceCreated());
                    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataResourceCreated);
                }
                else
                {
                    OgreNewt::CollisionSerializer loadWorldCollision;

                    auto start = std::chrono::high_resolution_clock::now();

                    // Import collision from file for faster loading
                    this->collisionPtr = loadWorldCollision.importCollision(streamFile, ogreNewt);

                    auto finish = std::chrono::high_resolution_clock::now();
                    std::chrono::duration<double, std::milli> elapsed = finish - start;

                    Ogre::LogManager::getSingleton().logMessage("[PhysicsComponent] Imported height field collision from file in " + Ogre::StringConverter::toString(elapsed.count() * 0.001) + "s", Ogre::LML_TRIVIAL);
                }

                streamFile.close();
                fclose(file);
            }
        }

        return this->collisionPtr;
    }
#if 0
    OgreNewt::CollisionPtr PhysicsComponent::createHeightFieldCollision(Ogre::Terra* terra)
    {
        int sizeX = (int)terra->getXZDimensions().x;
        int sizeZ = (int)terra->getXZDimensions().y;
        auto* elevation = new Ogre::Real[sizeX * sizeZ];
        std::fill(elevation, elevation + sizeX * sizeZ, 0.0f);

        const Ogre::Vector3 origin = terra->getTerrainOrigin();

        const Ogre::Real cellSizeX = 1.0f;
        const Ogre::Real cellSizeZ = 1.0f;

        for (int z = 0; z < sizeZ; ++z)
        {
            for (int x = 0; x < sizeX; ++x)
            {
                Ogre::Vector3 p(origin.x + x * cellSizeX, 0.0f, origin.z + z * cellSizeZ);
                bool ok = terra->getHeightAt(p); // p.y gets filled with WORLD height

                // FIX: Subtract origin.y to get height relative to terrain's local origin
                // because getHeightAt returns world height (includes m_terrainOrigin.y)
                const Ogre::Real h = ok ? (p.y - origin.y) : 0.0f;
                elevation[z * sizeX + x] = h;
            }
        }

        Ogre::Quaternion orientation = Ogre::Quaternion::IDENTITY;
        // Position should be the terrain origin (including Y)
        Ogre::Vector3 position = origin;

        auto col = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::HeightField(this->ogreNewt, sizeX, sizeZ, elevation,
            /*verticalScale*/ 1.0f,
            /*horizontalScaleX*/ cellSizeX,
            /*horizontalScaleZ*/ cellSizeZ, position, orientation, this->gameObjectPtr->getCategoryId()));

        delete[] elevation;
        return col;
    }
#endif

    OgreNewt::CollisionPtr PhysicsComponent::createHeightFieldCollision(Ogre::Terra* terra)
    {
        // Physics collision doesn't need render-mesh resolution. Sampling every
        // world unit produces millions of heightfield points for a large terrain,
        // which dominates both the .ply file size and the ply build cost. A coarser
        // sample spacing is visually indistinguishable for gameplay physics and
        // cuts point count (and therefore file size / parse time / build time) by
        // the square of this factor. Tune per-terrain if you have very jagged
        // small-scale features that need to be walkable precisely.
        const int downsampleFactor = 4; // 1 sample every 4 world units -> 16x fewer points

        const int fullSizeX = (int)terra->getXZDimensions().x;
        const int fullSizeZ = (int)terra->getXZDimensions().y;

        int sizeX = (fullSizeX / downsampleFactor) + 1;
        int sizeZ = (fullSizeZ / downsampleFactor) + 1;

        auto* elevation = new Ogre::Real[sizeX * sizeZ];
        std::fill(elevation, elevation + sizeX * sizeZ, 0.0f);

        const Ogre::Vector3 origin = terra->getTerrainOrigin();

        const Ogre::Real cellSizeX = (Ogre::Real)downsampleFactor;
        const Ogre::Real cellSizeZ = (Ogre::Real)downsampleFactor;

        for (int z = 0; z < sizeZ; ++z)
        {
            for (int x = 0; x < sizeX; ++x)
            {
                Ogre::Vector3 p(origin.x + x * cellSizeX, 0.0f, origin.z + z * cellSizeZ);
                bool ok = terra->getHeightAt(p); // p.y gets filled with WORLD height

                // Subtract origin.y to get height relative to terrain's local origin
                // because getHeightAt returns world height (includes m_terrainOrigin.y)
                const Ogre::Real h = ok ? (p.y - origin.y) : 0.0f;
                elevation[z * sizeX + x] = h;
            }
        }

        Ogre::Quaternion orientation = Ogre::Quaternion::IDENTITY;
        // Position should be the terrain origin (including Y)
        Ogre::Vector3 position = origin;

        auto col = OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::HeightField(this->ogreNewt, sizeX, sizeZ, elevation,
            /*verticalScale*/ 1.0f,
            /*horizontalScaleX*/ cellSizeX,
            /*horizontalScaleZ*/ cellSizeZ, position, orientation, this->gameObjectPtr->getCategoryId()));

        delete[] elevation;
        return col;
    }

    bool PhysicsComponent::reCreateBodyForItem(Ogre::Item* item)
    {
        return true;
    }

    void PhysicsComponent::destroyCollision(void)
    {
        if (nullptr != this->physicsBody)
        {
            if (nullptr != this->collisionPtr)
            {
                this->collisionPtr.reset();
            }
        }
    }

    void PhysicsComponent::destroyBody(void)
    {
        // The Newton world runs on its OWN thread (ndWorld::ThreadFunction -> PhysicsUpdate ->
        // SubStepUpdate -> ndScene::ApplyExtForce -> ndBodyDynamic::ApplyExternalForces ->
        // OgreNewt::Body::onForceAndTorqueCallback). That callback is a std::function bound to THIS
        // component, so removing it and deleting the body without waiting for the physics thread is a
        // data race: deleting a game object while the simulation runs crashes with an access violation
        // inside the moveCallback thunk, because the physics thread is calling into an object the logic
        // thread is in the middle of freeing.
        //
        // Sync() waits for the running physics update to finish, so from here on the callback can no
        // longer be entered. It must happen BEFORE the re-entry guard's early out is relevant and
        // before anything below touches the body.
        if (nullptr != this->physicsBody && nullptr != this->ogreNewt && false == this->ogreNewt->isShuttingDown())
        {
            if (false == this->ogreNewt->isMainThread())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsComponent] destroyBody: Sync() from a foreign thread, game object: " + (this->gameObjectPtr ? this->gameObjectPtr->getName() : Ogre::String("?")));
            }

            this->ogreNewt->Sync();
        }

        // Re-entry guard — prevents infinite recursion when getComponentWithOccurrence
        // releases a shared_ptr whose destructor calls destroyBody() again
        if (nullptr == this->physicsBody)
        {
            return;
        }

        boost::shared_ptr<EventDataDeleteBody> deleteBodyEvent(boost::make_shared<EventDataDeleteBody>(this->physicsBody));
        AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(deleteBodyEvent);

        Ogre::Node* node = this->gameObjectPtr ? this->gameObjectPtr->getSceneNode() : nullptr;

        // CRITICAL: nil out physicsBody FIRST before any component iteration
        // This is the re-entry guard — if we get called again, we exit immediately above
        OgreNewt::Body* bodyToDestroy = this->physicsBody;
        this->physicsBody = nullptr;

        // Now safely iterate joints — even if a shared_ptr destructor triggers
        // ~PhysicsComponent again, physicsBody is already nullptr so we return early
        unsigned int i = 0;
        boost::shared_ptr<JointComponent> jointCompPtr = nullptr;
        do
        {
            jointCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponentWithOccurrence<JointComponent>(i));
            if (nullptr != jointCompPtr)
            {
                jointCompPtr->releaseJoint();
                // The joint component caches the body (JointComponent::connect). After the delete below it would dangle: a compound
                // (PhysicsCompoundConnectionComponent::destroyCompoundCollision on stop) destroys and recreates the root body, and the
                // hinge actuator of the Level15 hammer then read the deleted body in its disconnect (getUpdatedJointPosition) -> crash.
                if (bodyToDestroy == jointCompPtr->getBody())
                {
                    jointCompPtr->setBody(nullptr);
                }
                i++;
            }
        } while (nullptr != jointCompPtr);

        bodyToDestroy->setRenderUpdateCallback(nullptr);
        bodyToDestroy->removeForceAndTorqueCallback();
        bodyToDestroy->removeNodeUpdateNotify();
        bodyToDestroy->detachNode();
        bodyToDestroy->removeDestructorCallback();
        bodyToDestroy->setUserData(OgreNewt::Any(nullptr));
        delete bodyToDestroy;

        if (nullptr != node)
        {
            GraphicsModule::getInstance()->removeTrackedNode(node);
        }
    }

    void PhysicsComponent::update(Ogre::Real dt, bool notSimulating)
    {
        GameObjectComponent::update(dt);
    }

    void PhysicsComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (GameObject::AttrPosition() == attribute->getName())
        {
            this->setPosition(attribute->getVector3());
        }
        else if (GameObject::AttrScale() == attribute->getName())
        {
            this->setScale(attribute->getVector3());
        }
        else if (GameObject::AttrOrientation() == attribute->getName())
        {
            this->setOrientation(MathHelper::getInstance()->degreesToQuat(attribute->getVector3()));
        }
        else if (PhysicsComponent::AttrCollidable() == attribute->getName())
        {
            this->setCollidable(attribute->getBool());
        }
    }

    void PhysicsComponent::setBody(OgreNewt::Body* body)
    {
        this->physicsBody = body;
    }

    Ogre::Vector3 PhysicsComponent::getGravityDirection(void)
    {
        return Ogre::Vector3::NEGATIVE_UNIT_Y;
    }

    OgreNewt::Body* PhysicsComponent::getBody(void) const
    {
        return this->physicsBody;
    }

    void PhysicsComponent::setPosition(Ogre::Real x, Ogre::Real y, Ogre::Real z)
    {
        this->setPosition(Ogre::Vector3(x, y, z));
    }

    void PhysicsComponent::setPosition(const Ogre::Vector3& position)
    {
        this->gameObjectPtr->setAttributePosition(position);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setPositionOrientation(position, this->getOrientation());
        }
    }

    void PhysicsComponent::translate(const Ogre::Vector3& relativePosition)
    {
        this->gameObjectPtr->setAttributePosition(this->gameObjectPtr->getSceneNode()->_getDerivedPosition() + relativePosition);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setKinematicPositionOrientation(this->gameObjectPtr->getSceneNode()->_getDerivedPosition() + relativePosition, this->getOrientation());
        }
    }

    void PhysicsComponent::rotate(const Ogre::Quaternion& relativeRotation)
    {
        this->gameObjectPtr->setAttributeOrientation(this->gameObjectPtr->getSceneNode()->_getDerivedOrientation() * relativeRotation);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setKinematicPositionOrientation(this->gameObjectPtr->getSceneNode()->_getDerivedPosition(), this->gameObjectPtr->getSceneNode()->_getDerivedOrientation() * relativeRotation);
        }
    }

    void PhysicsComponent::setPositionOrientation(const Ogre::Vector3& position, const Ogre::Quaternion& orientation)
    {
        this->gameObjectPtr->setAttributePosition(position);
        this->gameObjectPtr->setAttributeOrientation(orientation);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setPositionOrientation(position, orientation);
        }
    }

    void PhysicsComponent::setKinematicPositionOrientation(const Ogre::Vector3& position, const Ogre::Quaternion& orientation)
    {
        this->gameObjectPtr->setAttributePosition(position);
        this->gameObjectPtr->setAttributeOrientation(orientation);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setKinematicPositionOrientation(position, orientation);
        }
    }

    Ogre::Vector3 PhysicsComponent::getPosition(void) const
    {
        if (nullptr != this->physicsBody)
        {
            return this->physicsBody->getPosition();
        }
        else
        {
            return Ogre::Vector3::ZERO;
        }
    }

    void PhysicsComponent::setScale(const Ogre::Vector3& scale)
    {
        // Check if the scale really changed, because reCreateCollision is an heavy operation
        // No: Else if an object is huge, e.g. a scale of 0.003 is not possible
        // if (false == this->gameObjectPtr->getSceneNode()->getScale().positionEquals(scale, 0.01f))
        {
            if (true == MathHelper::getInstance()->vector3Equals(this->gameObjectPtr->getSceneNode()->getScale(), scale))
            {
                return;
            }

            this->gameObjectPtr->setAttributeScale(scale);
            if (nullptr != this->physicsBody)
            {
                this->reCreateCollision(true);
            }
        }
    }

    Ogre::Vector3 PhysicsComponent::getScale(void) const
    {
        return this->gameObjectPtr->getSceneNode()->getScale();
    }

    void PhysicsComponent::setActivated(bool activated)
    {
        if (nullptr != this->physicsBody)
        {
            if (true == activated)
            {
                this->physicsBody->setAutoSleep(0);
            }
            else
            {
                this->physicsBody->setAutoSleep(1);
            }
        }
    }

    void PhysicsComponent::setOrientation(const Ogre::Quaternion& orientation)
    {
        this->gameObjectPtr->setAttributeOrientation(orientation);
        if (nullptr != this->physicsBody)
        {
            this->physicsBody->setPositionOrientation(this->physicsBody->getPosition(), orientation);
        }
    }

    Ogre::Quaternion PhysicsComponent::getOrientation(void) const
    {
        if (nullptr != this->physicsBody)
        {
            return this->physicsBody->getOrientation();
        }
        else
        {
            return Ogre::Quaternion::IDENTITY;
        }
    }

    void PhysicsComponent::setDirection(const Ogre::Vector3& direction, const Ogre::Vector3& localDirectionVector)
    {
        if (nullptr != this->physicsBody)
        {
            Ogre::Vector3 targetDir = direction.normalisedCopy();
            Ogre::Quaternion currentOrient = this->physicsBody->getOrientation();

            // Get current local direction relative to world space
            Ogre::Vector3 currentDir = currentOrient * localDirectionVector;
            Ogre::Quaternion targetOrientation;
            if ((currentDir + targetDir).squaredLength() < 0.00005f)
            {
                // Oops, a 180 degree turn (infinite possible rotation axes)
                // Default to yaw i.e. use current UP
                targetOrientation = Ogre::Quaternion(-currentOrient.y, -currentOrient.z, currentOrient.w, currentOrient.x);
            }
            else
            {
                // Derive shortest arc to new direction
                Ogre::Quaternion rotQuat = currentDir.getRotationTo(targetDir);
                targetOrientation = rotQuat * currentOrient;
            }
            this->setOrientation(targetOrientation);
        }
    }

    const Ogre::Vector3 PhysicsComponent::getInitialPosition(void) const
    {
        return this->initialPosition;
    }

    const Ogre::Vector3 PhysicsComponent::getInitialScale(void) const
    {
        return this->initialScale;
    }

    const Ogre::Quaternion PhysicsComponent::getInitialOrientation(void) const
    {
        return this->initialOrientation;
    }

    void PhysicsComponent::setVolume(Ogre::Real volume)
    {
        this->volume = volume;
    }

    Ogre::Real PhysicsComponent::getVolume(void) const
    {
        return this->volume;
    }

    OgreNewt::World* PhysicsComponent::getOgreNewt(void) const
    {
        return this->ogreNewt;
    }

    void PhysicsComponent::setCollisionType(const Ogre::String& collisionType)
    {
        this->collisionType->setListSelectedValue(collisionType);
        this->reCreateCollision();
    }

    const Ogre::String PhysicsComponent::getCollisionType(void) const
    {
        return this->collisionType->getListSelectedValue();
    }

    void PhysicsComponent::setMass(Ogre::Real mass)
    {
        this->mass->setValue(mass);
    }

    Ogre::Real PhysicsComponent::getMass(void) const
    {
        return this->mass->getReal();
    }

    /*std::list<GameObjectPtr>* PhysicsComponent::getTaggedList(void) const
    {
        return this->taggedList;
    }*/

    void PhysicsComponent::localToGlobal(const Ogre::Quaternion& localOrient, const Ogre::Vector3& localPos, Ogre::Quaternion& globalOrient, Ogre::Vector3& globalPos)
    {
        globalOrient = Ogre::Quaternion::IDENTITY;
        globalPos = Ogre::Vector3::ZERO;

        if (nullptr == this->physicsBody)
        {
            return;
        }

        Ogre::Quaternion bodyOrient = Ogre::Quaternion::IDENTITY;
        Ogre::Vector3 bodyPos = Ogre::Vector3::ZERO;

        this->physicsBody->getPositionOrientation(bodyPos, bodyOrient);

        globalPos = (bodyOrient * localPos) + bodyPos;
        globalOrient = bodyOrient * localOrient;
    }

    void PhysicsComponent::globalToLocal(const Ogre::Quaternion& globalOrient, const Ogre::Vector3& globalPos, Ogre::Quaternion& localOrient, Ogre::Vector3& localPos)
    {
        localOrient = Ogre::Quaternion::IDENTITY;
        localPos = Ogre::Vector3::ZERO;

        if (nullptr == this->physicsBody)
        {
            return;
        }

        Ogre::Quaternion bodyOrient = Ogre::Quaternion::IDENTITY;
        Ogre::Vector3 bodyPos = Ogre::Vector3::ZERO;

        this->physicsBody->getPositionOrientation(bodyPos, bodyOrient);

        Ogre::Quaternion bodyOrientInv = bodyOrient.Inverse();

        localOrient = bodyOrientInv * globalOrient;
        localPos = bodyOrientInv * (globalPos - bodyPos);
    }

    void PhysicsComponent::clampAngularVelocity(Ogre::Real clampValue)
    {
        if (nullptr == this->physicsBody)
        {
            return;
        }

        this->physicsBody->clampAngularVelocity(clampValue);
    }

    void PhysicsComponent::setCollidable(bool collidable)
    {
        this->collidable->setValue(collidable);
        if (nullptr != this->physicsBody)
        {
            static_cast<OgreNewt::Body*>(this->physicsBody)->setCollidable(collidable);
        }
    }

    bool PhysicsComponent::getCollidable(void) const
    {
        return this->collidable->getBool();
    }

    Ogre::Vector3 PhysicsComponent::getLastPosition(void) const
    {
        if (nullptr == this->physicsBody)
        {
            return Ogre::Vector3::ZERO;
        }

        return this->physicsBody->getLastPosition();
    }

    Ogre::Quaternion PhysicsComponent::getLastOrientation(void) const
    {
        if (nullptr == this->physicsBody)
        {
            return Ogre::Quaternion::IDENTITY;
        }

        return this->physicsBody->getLastOrientation();
    }

}; // namespace end