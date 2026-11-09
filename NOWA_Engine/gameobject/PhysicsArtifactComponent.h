#ifndef PHYSICS_ARTIFACT_COMPONENT_H
#define PHYSICS_ARTIFACT_COMPONENT_H

#include "PhysicsComponent.h"
#include "main/Events.h"

namespace NOWA
{
    class EXPORTED PhysicsArtifactComponent : public PhysicsComponent
    {
    public:
        typedef boost::shared_ptr<NOWA::PhysicsArtifactComponent> PhysicsArtifactCompPtr;

    public:
        PhysicsArtifactComponent();

        virtual ~PhysicsArtifactComponent();

        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        virtual bool postInit(void) override;

        virtual Ogre::String getClassName(void) const override;

        virtual Ogre::String getParentClassName(void) const override;

        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        virtual bool isMovable(void) const override
        {
            return false;
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("PhysicsArtifactComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "PhysicsArtifactComponent";
        }

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
        {
        }

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: This Component is used for a non movable maybe complex collision hull, like an whole world, or terra.";
        }

        virtual void update(Ogre::Real dt, bool notSimulating = false) override {};

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        virtual void showDebugData(void) override;

        virtual void reCreateCollision(bool overwrite = false) override;

        /**
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        void setSerialize(bool serialize);

        bool getSerialize(void) const;

        bool createStaticBody(void);

        /**
         * @brief Rebuilds the static body from an EXPLICIT item, instead of from whatever
         *        item the GameObject currently holds.
         *
         * This exists for the same reason PhysicsActiveComponent::reCreateDynamicBodyForItem
         * does. reCreateCollision() finds its geometry with
         * gameObjectPtr->getMovableObject<Ogre::Item>(), which is correct right up until
         * something swaps the GameObject's item out from under it - MeshModifyComponent does
         * exactly that, replacing the procedural item with an editable clone whose vertex
         * buffers it then deforms. After that swap the collision must be built from the item
         * the caller names, not from the one the lookup happens to return.
         *
         * Always builds the collision directly from the item's vertex data, ignoring the
         * Serialize property: a serialized hull is a cached file keyed by mesh name, and the
         * whole point here is geometry that changes under the editor's hands. Writing that to
         * the cache would poison it for every other user of the same mesh name.
         *
         * @param[in] item The item whose mesh the collision hull is built from. Ignored if null.
         * @return True if a body exists afterwards.
         */
        virtual bool reCreateBodyForItem(Ogre::Item* item) override;

        void changeCollisionFaceId(unsigned int id);

        /**
         * @brief Creates static body from compound collision
         * @param collisions Vector of child collision shapes (e.g., cylinders for trees)
         * @param collisionName Unique name for serialization (e.g., "FoliageCollision")
         * @return true if successful
         */
        bool createCompoundBody(const std::vector<OgreNewt::CollisionPtr>& childCollisions, const Ogre::String& collisionName);

        /**
         * @brief Whether the attribute 'Collision Type' is "Box": the collision is a box around the bounding box of the mesh instead
         *        of a tree collision of all its triangles (cheap for complex meshes like doors or statues).
         */
        bool isBoxCollision(void) const;

    public:
        static const Ogre::String AttrSerialize(void)
        {
            return "Serialize";
        }

    protected:
        enum CollisionMode
        {
            COLLISION_TREE,    // TreeCollision from mesh
            COLLISION_COMPOUND // CompoundCollision from child shapes
        };

    protected:
        void handleGameObjectChanged(NOWA::EventDataPtr eventData);

        /**
         * @brief Box collision around the bounding box of the item's mesh (scaled, centered like the mesh). Call it on the render thread,
         *        like the tree collision. A plane mesh (name "Plane*") gets a flat box.
         */
        OgreNewt::CollisionPtr createBoxCollision(Ogre::Item* item);

    protected:
        Variant* serialize;
        CollisionMode collisionMode;
        Ogre::String compoundCollisionName;
        std::vector<OgreNewt::CollisionPtr> compoundChildCollisions; // Store for recreation
    };

}; // namespace end

#endif