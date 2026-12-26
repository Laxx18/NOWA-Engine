/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef CRASHDEFORMCOMPONENT_H
#define CRASHDEFORMCOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

namespace Ogre
{
    class VertexBufferPacked;
}

namespace NOWA
{
    /**
     * @brief	Crash deformation for vehicles and other bodies (destruction derby, scrap press).
     *
     *			The mesh is bound once to a coarse lattice (e.g. 6 x 4 x 8 points) around its bounding box. Impacts and press planes only move lattice points,
     *			the vertices follow trilinearly. This gives smooth dents without spikes, independent of the mesh resolution, and is cheap: an impact touches
     *			a few lattice points, the vertex update is one trilinear lookup per vertex.
     *			Normals and tangents are transformed with the lattice Jacobian, so hard edges and UV seams of the original mesh are kept.
     *
     *			The physics collision is NOT rebuilt, so the driving behavior stays stable. Only the visual mesh is deformed.
     *			Everything runs on the main thread (Lua, update), the GPU upload is a fire and forget render command with a copy of the vertex data.
     *
     *			Usage from Lua: call applyImpact in a contact once function of a PhysicsMaterialComponent (vehicle <-> wall),
     *			call crushWithGameObject(wall) every frame for a scrap press.
     */
    class EXPORTED CrashDeformComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<CrashDeformComponent> CrashDeformComponentPtr;

        enum class Zone : unsigned char
        {
            FRONT = 0,
            REAR = 1,
            LEFT = 2,
            RIGHT = 3,
            ROOF = 4,
            COUNT = 5
        };

    private:
        /// One submesh of the deformable copy of the mesh
        struct SubMeshData
        {
            unsigned int originalSubMeshIndex = 0; ///< Index of the submesh in the original mesh, for the datablock
            size_t vertexOffset = 0;               ///< Start in the flat vertex arrays
            size_t vertexCount = 0;
            bool hasTangent = false;
            size_t floatsPerVertex = 8; ///< 8 = position, normal, uv. 12 = with tangent
            std::vector<Ogre::uint32> localIndices;
            Ogre::VertexBufferPacked* vertexBuffer = nullptr;
        };

        /// Lattice cell and trilinear weights of one vertex
        struct VertexBinding
        {
            int ix = 0;
            int iy = 0;
            int iz = 0;
            Ogre::Real u = 0.0f;
            Ogre::Real v = 0.0f;
            Ogre::Real w = 0.0f;
        };

        /// Impact collected from Lua, applied once per frame in update
        struct PendingImpact
        {
            Ogre::Vector3 localPosition;
            Ogre::Vector3 localNormal;
            Ogre::Real impactSpeed = 0.0f;
        };

    public:
        CrashDeformComponent();

        virtual ~CrashDeformComponent();

        /**
         * @see		Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see		Ogre::Plugin::initialise
         * @note	Do nothing here, because its called far to early and nothing is there of NOWA-Engine yet!
         */
        virtual void initialise() override {};

        /**
         * @see		Ogre::Plugin::shutdown
         * @note	Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
         */
        virtual void shutdown() override {};

        /**
         * @see		Ogre::Plugin::uninstall
         * @note	Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
         */
        virtual void uninstall() override {};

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
        virtual void onRemoveComponent(void) override;

        /**
         * @see		GameObjectComponent::onOtherComponentRemoved
         */
        virtual void onOtherComponentRemoved(unsigned int index) override;

        /**
         * @see		GameObjectComponent::onOtherComponentAdded
         */
        virtual void onOtherComponentAdded(unsigned int index) override;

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
         */
        virtual void setActivated(bool activated) override;

        /**
         * @see		GameObjectComponent::isActivated
         */
        virtual bool isActivated(void) const override;

        void setLatticeResolution(const Ogre::Vector3& latticeResolution);

        Ogre::Vector3 getLatticeResolution(void) const;

        void setImpactRadius(Ogre::Real impactRadius);

        Ogre::Real getImpactRadius(void) const;

        void setMaxDentDepth(Ogre::Real maxDentDepth);

        Ogre::Real getMaxDentDepth(void) const;

        void setMinImpactSpeed(Ogre::Real minImpactSpeed);

        Ogre::Real getMinImpactSpeed(void) const;

        void setFullDentSpeed(Ogre::Real fullDentSpeed);

        Ogre::Real getFullDentSpeed(void) const;

        void setStiffnessFront(Ogre::Real stiffness);

        Ogre::Real getStiffnessFront(void) const;

        void setStiffnessRear(Ogre::Real stiffness);

        Ogre::Real getStiffnessRear(void) const;

        void setStiffnessSide(Ogre::Real stiffness);

        Ogre::Real getStiffnessSide(void) const;

        void setStiffnessRoof(Ogre::Real stiffness);

        Ogre::Real getStiffnessRoof(void) const;

        void setOnDamageFunctionName(const Ogre::String& onDamageFunctionName);

        Ogre::String getOnDamageFunctionName(void) const;

        /**
         * @brief	Dents the body at a world contact point. The dent goes into the body, the sign of the normal does not matter.
         *			The depth depends on the impact speed (Min Impact Speed .. Full Dent Speed), divided by the stiffness of the hit zone and capped by Max Dent Depth.
         *			Collected and applied once per frame in update.
         * @param	worldPosition	The contact point in world space, e.g. contact:getPositionAndNormal()[0]
         * @param	worldNormal		The contact normal in world space, e.g. contact:getPositionAndNormal()[1]
         * @param	impactSpeed		The impact speed, e.g. contact:getNormalSpeed()
         */
        void applyImpact(const Ogre::Vector3& worldPosition, const Ogre::Vector3& worldNormal, Ogre::Real impactSpeed);

        /**
         * @brief	Presses the body against a plane: every part of the body that lies behind the plane is moved onto it. Not capped by Max Dent Depth.
         * @param	worldPoint		A point on the plane in world space
         * @param	worldNormal		The plane normal in world space. It is turned so that it points into the body.
         */
        void crushWithPlane(const Ogre::Vector3& worldPoint, const Ogre::Vector3& worldNormal);

        /**
         * @brief	Presses the body against the face of another game object (e.g. a scrap press wall), which faces this body. Call it every frame while pressing.
         *			The face is taken from the mesh bounding box of the other game object.
         * @param	otherGameObject	The pressing game object
         */
        void crushWithGameObject(GameObject* otherGameObject);

        /**
         * @brief	Gets the overall damage 0 .. 1 (average deformation of all lattice points, relative to Max Dent Depth).
         */
        Ogre::Real getDamage(void) const;

        /**
         * @brief	Gets the damage 0 .. 1 of a zone: "Front", "Rear", "Left", "Right" or "Roof".
         */
        Ogre::Real getZoneDamage(const Ogre::String& zoneName) const;

        /**
         * @brief	Removes all dents and crushes.
         */
        void repair(void);

    public:
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("CrashDeformComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "CrashDeformComponent";
        }

        static bool canStaticAddComponent(GameObject* gameObject);

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Crash deformation for vehicles (destruction derby) and scrap presses. The mesh is bound to a coarse lattice, impacts and press planes move the lattice, "
                   "the mesh follows smoothly. The physics collision is not changed. Call applyImpact(contact position, contact normal, contact:getNormalSpeed()) from a contact once function, "
                   "or crushWithGameObject(wall) every frame for a press.";
        }

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrLatticeResolution(void)
        {
            return "Lattice Resolution";
        }
        static const Ogre::String AttrImpactRadius(void)
        {
            return "Impact Radius";
        }
        static const Ogre::String AttrMaxDentDepth(void)
        {
            return "Max Dent Depth";
        }
        static const Ogre::String AttrMinImpactSpeed(void)
        {
            return "Min Impact Speed";
        }
        static const Ogre::String AttrFullDentSpeed(void)
        {
            return "Full Dent Speed";
        }
        static const Ogre::String AttrStiffnessFront(void)
        {
            return "Stiffness Front";
        }
        static const Ogre::String AttrStiffnessRear(void)
        {
            return "Stiffness Rear";
        }
        static const Ogre::String AttrStiffnessSide(void)
        {
            return "Stiffness Side";
        }
        static const Ogre::String AttrStiffnessRoof(void)
        {
            return "Stiffness Roof";
        }
        static const Ogre::String AttrOnDamageFunctionName(void)
        {
            return "On Damage Function Name";
        }

    private:
        /**
         * @brief	Creates the deformable copy of the mesh with dynamic vertex buffers and swaps it in. Main thread.
         */
        bool createDeformMesh(void);

        /**
         * @brief	Swaps the original item back and destroys the deformable copy. Main thread.
         */
        void destroyDeformMesh(void);

        /**
         * @brief	Reads positions, normals, tangents, uvs and indices of the original mesh. Render thread.
         */
        bool extractMeshData(Ogre::Item* originalItem);

        /**
         * @brief	Generates tangents from the uvs for one submesh, if its datablock uses a normal map but the mesh has no tangents.
         */
        void generateTangents(const SubMeshData& subMeshData);

        /**
         * @brief	Creates the dynamic buffers, the mesh and the item. Render thread.
         */
        bool createBuffers(Ogre::Item* originalItem);

        /**
         * @brief	Builds the lattice around the rest positions and binds every vertex to its cell.
         */
        void buildLattice(void);

        /**
         * @brief	Applies the collected impacts to the lattice.
         */
        void processPendingImpacts(void);

        /**
         * @brief	Moves all vertices with the lattice and transforms normals and tangents with the lattice Jacobian.
         */
        void deformVertices(void);

        /**
         * @brief	Copies the deformed vertex data and enqueues the GPU upload.
         */
        void uploadVertices(void);

        Zone getZone(const Ogre::Vector3& localPosition) const;

        Ogre::Real getZoneStiffness(Zone zone) const;

        Ogre::String getZoneName(Zone zone) const;

        size_t getLatticeIndex(int ix, int iy, int iz) const;

        Ogre::Vector3 getLatticeRestPosition(int ix, int iy, int iz) const;

        Ogre::Vector3 worldToLocalPosition(const Ogre::Vector3& worldPosition) const;

        Ogre::Vector3 worldToLocalNormal(const Ogre::Vector3& worldNormal) const;

        Ogre::Real getAverageScale(void) const;

    private:
        Ogre::String name;

        Ogre::Item* originalItem;
        Ogre::Item* deformItem;
        Ogre::MeshPtr deformMesh;
        std::vector<SubMeshData> subMeshDataList;

        // Rest data (original mesh)
        std::vector<Ogre::Vector3> restPositions;
        std::vector<Ogre::Vector3> restNormals;
        std::vector<Ogre::Vector4> restTangents;
        std::vector<Ogre::Vector2> uvCoordinates;

        // Deformed data
        std::vector<Ogre::Vector3> positions;
        std::vector<Ogre::Vector3> normals;
        std::vector<Ogre::Vector4> tangents;

        // Lattice
        std::vector<VertexBinding> vertexBindings;
        std::vector<Ogre::Vector3> dentOffsets;  ///< Impact displacement per lattice point, capped by Max Dent Depth
        std::vector<Ogre::Vector3> crushOffsets; ///< Press displacement per lattice point, not capped
        std::vector<Zone> latticeZones;
        int latticeCountX;
        int latticeCountY;
        int latticeCountZ;
        Ogre::Vector3 latticeMin;
        Ogre::Vector3 latticeCellSize;
        Ogre::Vector3 meshCenter;
        Ogre::Vector3 meshHalfSize;
        Ogre::Vector3 localForward;
        Ogre::Vector3 localLeft;

        std::vector<PendingImpact> pendingImpacts;
        bool latticeDirty;
        bool deformMeshCreated;

        Variant* activated;
        Variant* latticeResolution;
        Variant* impactRadius;
        Variant* maxDentDepth;
        Variant* minImpactSpeed;
        Variant* fullDentSpeed;
        Variant* stiffnessFront;
        Variant* stiffnessRear;
        Variant* stiffnessSide;
        Variant* stiffnessRoof;
        Variant* onDamageFunctionName;
    };

}; // namespace end

#endif
