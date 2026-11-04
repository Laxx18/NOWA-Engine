/*
Copyright (c) 2025 Lukas Kalinowski

GPL v3
*/

#ifndef PHYSICSCRUMBLECOMPONENT_H
#define PHYSICSCRUMBLECOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

namespace OgreNewt
{
    class Body;
}

namespace NOWA
{
    class PhysicsComponent;

    /**
     * @brief		A wall or block that crumbles. It has an energy: every hit (from lua, e.g. the cudgel) costs some of it, at 0 the mesh is broken into
     *				random convex pieces (a Voronoi split of its bounding box), each one a physics body of its own, and they fall apart. The game object
     *				itself is hidden and stops colliding, it stays in the scene (its lua script keeps working) and comes back when the simulation stops.
     *
     *				Works with every game object that has an Ogre::Item (e.g. a ProceduralBlockComponent or a mesh) and a physics component (e.g. a
     *				static PhysicsArtifactComponent). The pieces are cut out of the bounding box, so a box shaped object (a block, a wall) looks right.
     *				The outer faces of the pieces get the datablock of the object, the broken faces inside the 'Inner Datablock'.
     *				'Damage Textures': textures the object gets while it loses energy (e.g. more and more cracks), empty = it keeps its own texture.
     */
    class EXPORTED PhysicsCrumbleComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<PhysicsCrumbleComponent> PhysicsCrumbleComponentPtr;

    public:
        PhysicsCrumbleComponent();

        virtual ~PhysicsCrumbleComponent();

        /**
         * @see		Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see		Ogre::Plugin::initialise
         */
        virtual void initialise() override;

        /**
         * @see		Ogre::Plugin::shutdown
         */
        virtual void shutdown() override;

        /**
         * @see		Ogre::Plugin::uninstall
         */
        virtual void uninstall() override;

        /**
         * @see		Ogre::Plugin::getName
         */
        virtual const Ogre::String& getName() const override;

        /**
         * @see		Ogre::Plugin::getAbiCookie
         */
        virtual void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;

        /**
         * @see		GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see		GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see		GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see		GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see		GameObjectComponent::onCloned
         */
        virtual bool onCloned(void) override;

        /**
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void);

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        /**
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        /**
         * @see		GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see		GameObjectComponent::setActivated
         * @note		A deactivated component ignores hits, crumble() still works.
         */
        virtual void setActivated(bool activated) override;

        /**
         * @see		GameObjectComponent::isActivated
         */
        virtual bool isActivated(void) const override;

    public:
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("PhysicsCrumbleComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "PhysicsCrumbleComponent";
        }

        static bool canStaticAddComponent(GameObject* gameObject);

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: A wall or block that crumbles. Every hit from lua (hit(damage), e.g. the cudgel) costs 'Energy', at 0 the object breaks into 'Piece Count' "
                   "random convex pieces, each one a physics body, and they fall apart. The game object is hidden and stops colliding, it comes back when the "
                   "simulation stops. Needs an Ogre::Item (e.g. ProceduralBlockComponent) and a physics component (e.g. PhysicsArtifactComponent). The pieces are "
                   "cut out of the bounding box, so it is meant for box shaped objects. After 'Piece Life Time' seconds the pieces shrink away (0 = they stay). "
                   "'Damage Textures' (separated by ';', e.g. 'BlockDesertStrataCracked2_D.png'): the object gets them while it loses energy, empty = it keeps its own texture.";
        }

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        /**
         * @brief		A hit: costs the given energy. At 0 energy the object crumbles.
         * @param[in]	damage		The energy the hit costs.
         * @return		true, if the object crumbled with this hit.
         */
        bool hit(Ogre::Real damage);

        /**
         * @brief		A hit from the given direction (e.g. the direction of the blow): the pieces fly that way a bit more.
         * @param[in]	damage		The energy the hit costs.
         * @param[in]	direction	The direction of the blow (needs not be normalised, zero = no direction).
         * @return		true, if the object crumbled with this hit.
         */
        bool hitFrom(Ogre::Real damage, const Ogre::Vector3& direction);

        /**
         * @brief		Lets the object crumble at once, whatever energy it has left.
         */
        void crumble(void);

        /**
         * @brief		Gets whether the object has crumbled.
         */
        bool isCrumbled(void) const;

        /**
         * @brief		Sets the energy, also the energy it has left during the simulation.
         */
        void setEnergy(Ogre::Real energy);

        Ogre::Real getEnergy(void) const;

        /**
         * @brief		Gets the energy it has left during the simulation.
         */
        Ogre::Real getRemainingEnergy(void) const;

        /**
         * @brief		Gets the distance of the given world position to the object (its oriented bounding box). 0 = inside or on its surface.
         */
        Ogre::Real getDistanceTo(const Ogre::Vector3& position) const;

        void setPieceCount(unsigned int pieceCount);

        unsigned int getPieceCount(void) const;

        void setPieceDensity(Ogre::Real pieceDensity);

        Ogre::Real getPieceDensity(void) const;

        void setBurstSpeed(Ogre::Real burstSpeed);

        Ogre::Real getBurstSpeed(void) const;

        void setPieceLifeTime(Ogre::Real pieceLifeTime);

        Ogre::Real getPieceLifeTime(void) const;

        void setFadeTime(Ogre::Real fadeTime);

        Ogre::Real getFadeTime(void) const;

        void setGravity(const Ogre::Vector3& gravity);

        Ogre::Vector3 getGravity(void) const;

        void setInnerDatablock(const Ogre::String& innerDatablock);

        Ogre::String getInnerDatablock(void) const;

        /**
         * @brief		Sets the textures the object gets while it loses energy, separated by ';', e.g. "BlockDesertStrataCracked2_D.png" or "Cracked2_D.png;Cracked3_D.png".
         *				With n textures the energy is split into n + 1 equal parts: the first texture comes when the first part is gone, the last one shortly
         *				before it crumbles. Empty: the object keeps its own texture (the one of its datablock in the level).
         */
        void setDamageTextures(const Ogre::String& damageTextures);

        Ogre::String getDamageTextures(void) const;

        void setSeed(unsigned int seed);

        unsigned int getSeed(void) const;

        /**
         * @brief		Sets the lua function, which is called when the object crumbles. E.g. reactOnCrumbled(function() ... end)
         */
        void reactOnCrumbled(luabind::object closureFunction);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrEnergy(void)
        {
            return "Energy";
        }
        static const Ogre::String AttrPieceCount(void)
        {
            return "Piece Count";
        }
        static const Ogre::String AttrPieceDensity(void)
        {
            return "Piece Density";
        }
        static const Ogre::String AttrBurstSpeed(void)
        {
            return "Burst Speed";
        }
        static const Ogre::String AttrPieceLifeTime(void)
        {
            return "Piece Life Time";
        }
        static const Ogre::String AttrFadeTime(void)
        {
            return "Fade Time";
        }
        static const Ogre::String AttrGravity(void)
        {
            return "Gravity";
        }
        static const Ogre::String AttrInnerDatablock(void)
        {
            return "Inner Datablock";
        }
        static const Ogre::String AttrDamageTextures(void)
        {
            return "Damage Textures";
        }
        static const Ogre::String AttrSeed(void)
        {
            return "Seed";
        }

    private:
        // One flat polygon of a piece, its points counter clockwise seen from outside. inner: a broken face (a cut between two pieces).
        struct PieceFace
        {
            std::vector<Ogre::Vector3> points;
            bool inner;
        };

        // The mesh data of a piece, built on the logic thread, given to the render thread.
        struct PieceMeshData
        {
            Ogre::String meshName;
            // 12 floats per vertex: position, normal, tangent (4), uv. One list for the outer faces (submesh 0) and one for the broken ones (submesh 1).
            std::vector<float> vertices[2];
            std::vector<Ogre::uint32> indices[2];
            Ogre::Vector3 aabbMin;
            Ogre::Vector3 aabbMax;
            Ogre::Vector3 worldPosition;
            Ogre::Quaternion worldOrientation;
        };

        struct Piece
        {
            Ogre::String meshName;
            Ogre::Item* item;
            Ogre::SceneNode* sceneNode;
            OgreNewt::Body* body;
            Ogre::Real age;
        };

        static bool isLuaFunction(const luabind::object& closureFunction);

        bool applyHit(Ogre::Real damage, const Ogre::Vector3& direction);

        void crumbleInternal(const Ogre::Vector3& direction);

        // Cuts the convex polyhedron with a plane, keeps the part where normal.dotProduct(p) <= distance. The new face on the plane is an inner one.
        static void clipPolyhedron(std::vector<PieceFace>& faces, const Ogre::Vector3& normal, Ogre::Real distance);

        // Sorts points of one flat convex polygon counter clockwise around the given normal.
        static void sortCounterClockwise(std::vector<Ogre::Vector3>& points, const Ogre::Vector3& normal);

        void addFaceToMesh(PieceMeshData& meshData, const PieceFace& face, const Ogre::Vector3& pieceCenter, const Ogre::Vector3& uvOffset, const Ogre::Quaternion& ownerOrientation, Ogre::Vector3& outMin, Ogre::Vector3& outMax);

        void destroyPieces(void);

        void restoreOwner(void);

        // The damage stage of the remaining energy, 0 = untouched, n = the n-th damage texture.
        unsigned int computeDamageStage(void) const;

        // Gives the object the damage texture of its current energy (logic thread, the look is changed on the render thread).
        void updateDamageLook(bool force);

        // Loads the damage textures in the background, so the first hit does not wait for the disk.
        void preloadDamageTextures(void);

        // RUNS ON RENDER THREAD! Own clone of the datablock (it is shared by many objects) with the diffuse texture exchanged.
        void applyDamageTextureInternal(Ogre::Item* ownerItem, const Ogre::String& textureName);

        // RUNS ON RENDER THREAD! The original datablocks back, the clone is destroyed.
        void restoreDamageLookInternal(void);

        // Waits for the render thread: the original look back (when the simulation stops or the component is removed).
        void restoreDamageLook(void);

        std::vector<Ogre::String> getDamageTextureList(void) const;

    private:
        Ogre::String name;

        bool isSimulating;
        bool crumbled;
        Ogre::Real remainingEnergy;
        unsigned int meshCounter;

        // What the owner was like before it crumbled, so it can be restored when the simulation stops.
        bool ownerWasVisible;
        bool ownerWasCollidable;
        // The body of the object is moved far away while it is crumbled: a TreeCollision (static mesh, e.g. a ProceduralBlock with a
        // PhysicsArtifactComponent) still makes contacts with setCollidable(false), Newton 4 checks the collision mode only for convex shapes.
        bool ownerBodyMoved;
        Ogre::Vector3 ownerBodyPosition;
        Ogre::Quaternion ownerBodyOrientation;

        std::vector<Piece> pieces;

        // Damage look. damageStage on the logic thread, the rest only on the render thread.
        unsigned int damageStage;
        Ogre::Item* damageItem;
        Ogre::String damageCloneName;
        std::vector<Ogre::HlmsDatablock*> damageOriginalDatablocks;

        luabind::object crumbledClosureFunction;

        Variant* activated;
        Variant* energy;
        Variant* pieceCount;
        Variant* pieceDensity;
        Variant* burstSpeed;
        Variant* pieceLifeTime;
        Variant* fadeTime;
        Variant* gravity;
        Variant* innerDatablock;
        Variant* damageTextures;
        Variant* seed;
    };

}; // namespace end

#endif
