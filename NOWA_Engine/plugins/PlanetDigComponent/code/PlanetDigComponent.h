/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef PLANET_DIG_COMPONENT_H
#define PLANET_DIG_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"

#include <memory>
#include <unordered_map>
#include <vector>

namespace NOWA
{
    class PlanetTerraComponent;

    /**
     * @class PlanetDigComponent
     * @brief Digging and filling the ground of a PlanetTerra planet (holes, pits, tunnels, craters of explosions, piles).
     *
     * The terrain of PlanetTerra is a height field and cannot have holes or overhangs. Where something is dug, the ground is replaced by
     * local voxel COLUMNS: 'Voxel Size' cells, 16 x 16 cells wide, from 6 m above the highest terrain point of the column down to
     * 'Max Dig Depth' below the lowest. Fill builds ground up to about 5 m above the original terrain. Each sample holds the signed distance to the ground (negative = solid), first taken from the height
     * function of PlanetTerra (the LOD surface) and the caves (PlanetTerraComponent::getUndergroundCarveDistance), then every dig or fill
     * sphere is applied. The surface is built with Surface Nets (one vertex per cell, one quad per edge with a sign change).
     *
     * SITES: columns lie on the grid of a site: a tangent frame at the first dig point. Digs within 150 m use the same site, so neighbouring
     * columns share their samples exactly (no cracks). The voxel surface lies 5 cm below the untouched terrain, so where both overlap at the
     * border the terrain wins.
     *
     * TERRAIN: per column PlanetTerra leaves out the terrain quads in the footprint (setSurfaceHole, no chunk skirts), foliage there is
     * generated again without it, and the base hull is lowered below the column.
     *
     * COLLISION: per column a static tree collision of PlanetTerra (setUndergroundCollision). A new column gets its body in the same frame,
     * before the terrain disappears, so nothing standing there drops through. Changed columns are rebuilt in update ('Rebuilds Per Frame').
     *
     * Nothing is stored: the dug ground is gone when the simulation stops or the scene is loaded again. Digging works only while simulating
     * (it needs the LOD surface). Logic thread only; meshes are created and destroyed in render commands.
     */
    class EXPORTED PlanetDigComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<PlanetDigComponent> PlanetDigComponentPtr;

        /**
         * @brief Ogre objects of one column. Created, used and destroyed ONLY on the render thread.
         */
        struct ColumnRender
        {
            Ogre::SceneNode* node = nullptr;
            Ogre::Item* item = nullptr;
            Ogre::String meshName;
        };

    public:
        PlanetDigComponent();

        virtual ~PlanetDigComponent();

        /**
         * @see Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see Ogre::Plugin::initialise
         */
        virtual void initialise() override;

        /**
         * @see Ogre::Plugin::shutdown
         */
        virtual void shutdown() override;

        /**
         * @see Ogre::Plugin::uninstall
         */
        virtual void uninstall() override;

        /**
         * @see Ogre::Plugin::getName
         */
        virtual const Ogre::String& getName() const override;

        /**
         * @see Ogre::Plugin::getAbiCookie
         */
        virtual void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;

        /**
         * @see GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see GameObjectComponent::onCloned
         */
        virtual bool onCloned(void) override;

        /**
         * @see GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void) override;

        /**
         * @see GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        /**
         * @see GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        /**
         * @see GameObjectComponent::isActivated
         */
        virtual bool isActivated(void) const override;

        virtual Ogre::String getClassName(void) const override
        {
            return "PlanetDigComponent";
        }

        virtual Ogre::String getParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("PlanetDigComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "PlanetDigComponent";
        }

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Digging and filling the ground of a planet (PlanetTerraComponent on the same game object) from Lua: dig(position, radius), "
                   "fill(position, radius). The ground there becomes voxel columns with holes, overhangs and tunnels, with collision. "
                   "Only while simulating, nothing is stored.";
        }

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        static bool canStaticAddComponent(GameObject* gameObject);

        // ========== Digging ==========

        /**
         * @brief Removes the ground in a sphere (world position, radius in metres). Returns false if nothing could be dug
         *        (not simulating, LOD not active, 'Max Columns' reached).
         */
        bool dig(const Ogre::Vector3& worldPosition, Ogre::Real radius);

        /**
         * @brief Adds ground in a sphere (world position, radius in metres). Only where columns exist or can be created.
         */
        bool fill(const Ogre::Vector3& worldPosition, Ogre::Real radius);

        /**
         * @brief Removes all dug columns, the original terrain comes back. With 'Save Digging' the saved digging is deleted as well.
         */
        void reset(void);

        /**
         * @brief Writes the digging now (otherwise it is written 2 s after the last change and when the simulation stops), e.g. at a save point.
         */
        void saveNow(void);

        /**
         * @brief Number of dig and fill operations remembered (and saved with 'Save Digging').
         */
        unsigned int getOperationCount(void) const;

        /**
         * @brief Number of voxel columns that exist right now.
         */
        unsigned int getColumnCount(void) const;

        // ========== Settings ==========

        void setVoxelSize(Ogre::Real voxelSize);
        Ogre::Real getVoxelSize(void) const;

        void setMaxDigDepth(Ogre::Real maxDigDepth);
        Ogre::Real getMaxDigDepth(void) const;

        void setMaxColumns(unsigned int maxColumns);
        unsigned int getMaxColumns(void) const;

        void setRebuildsPerFrame(unsigned int rebuildsPerFrame);
        unsigned int getRebuildsPerFrame(void) const;

        /**
         * @brief If true, the dug ground uses the material and texture coordinates of the planet terrain (it looks like the ground around it).
         *        If false, 'Datablock' with box mapping is used.
         */
        void setUsePlanetMaterial(bool usePlanetMaterial);
        bool getUsePlanetMaterial(void) const;

        void setDatablockName(const Ogre::String& datablockName);
        Ogre::String getDatablockName(void) const;

        void setTextureScale(Ogre::Real scale);
        Ogre::Real getTextureScale(void) const;

        void setCastShadows(bool castShadows);
        bool getCastShadows(void) const;

        /**
         * @brief If true, every dig and fill is remembered and saved next to the scene (<game object>_PlanetDig_<id>.dig).
         *        The next time the simulation starts the dug ground comes back.
         */
        void setSaveDigging(bool saveDigging);
        bool getSaveDigging(void) const;

    public:
        static Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static Ogre::String AttrVoxelSize(void)
        {
            return "Voxel Size";
        }
        static Ogre::String AttrMaxDigDepth(void)
        {
            return "Max Dig Depth";
        }
        static Ogre::String AttrMaxColumns(void)
        {
            return "Max Columns";
        }
        static Ogre::String AttrRebuildsPerFrame(void)
        {
            return "Rebuilds Per Frame";
        }
        static Ogre::String AttrUsePlanetMaterial(void)
        {
            return "Use Planet Material";
        }
        static Ogre::String AttrDatablock(void)
        {
            return "Datablock";
        }
        static Ogre::String AttrTextureScale(void)
        {
            return "Texture Scale";
        }
        static Ogre::String AttrCastShadows(void)
        {
            return "Cast Shadows";
        }
        static Ogre::String AttrSaveDigging(void)
        {
            return "Save Digging";
        }

    private:
        /**
         * @brief Tangent frame of a group of columns, planet-local.
         */
        struct Site
        {
            Ogre::Vector3 origin = Ogre::Vector3::ZERO;
            Ogre::Vector3 up = Ogre::Vector3::UNIT_Y;
            Ogre::Vector3 axisX = Ogre::Vector3::UNIT_X;
            Ogre::Vector3 axisY = Ogre::Vector3::UNIT_Z;
            Ogre::Real voxelSize = 0.5f;
        };

        /**
         * @brief One voxel column. Samples (CELLS + 3)^2 x (cellsZ + 3): sample s lies at (s - 1) * voxel size from the column corner,
         *        so the column has one sample of padding below and two above in every axis (for the cells at its border).
         */
        struct Column
        {
            unsigned long id = 0ul;
            unsigned int site = 0u;
            int cellX = 0;
            int cellY = 0;
            int baseZ = 0; ///< Lowest sample layer (index 1) in voxels on the site's up axis
            int cellsZ = 0;
            std::vector<float> density;
            std::vector<bool> locked;                   ///< Samples deeper than 'Max Dig Depth' below the terrain (radially): always solid
            Ogre::Vector3 centre = Ogre::Vector3::ZERO; ///< Planet-local centre of the footprint on the terrain (render origin)
            bool dirty = false;
            std::shared_ptr<ColumnRender> render;
        };

        struct Mesh
        {
            std::vector<float> vertices;          ///< position (relative to the column centre), normal, tangent + w, uv0, uv1
            std::vector<float> collisionVertices; ///< planet-local positions
            std::vector<Ogre::uint32> indices;
            Ogre::Vector3 aabbMin = Ogre::Vector3::ZERO;
            Ogre::Vector3 aabbMax = Ogre::Vector3::ZERO;
        };

        PlanetTerraComponent* findPlanetTerraComponent(void) const;

        bool applySphere(const Ogre::Vector3& worldPosition, Ogre::Real radius, bool dig);

        // The sphere in planet-local coordinates; also used to replay the saved operations
        bool applySphereLocal(PlanetTerraComponent* planetTerraComponent, const Ogre::Vector3& local, Ogre::Real radius, bool dig);

        // Removes all columns (mesh, collision, holes); the remembered operations stay
        void clearColumns(void);

        // Applies the saved operations that are not applied yet (at most maxCount, 0 = all)
        void replayOperations(PlanetTerraComponent* planetTerraComponent, size_t maxCount);

        Ogre::String getDigFilePath(void) const;

        void loadOperations(void);

        void saveOperations(void);

        unsigned int findOrCreateSite(PlanetTerraComponent* planetTerraComponent, const Ogre::Vector3& localPosition);

        uint64_t columnKey(unsigned int site, int cellX, int cellY) const;

        Column* createColumn(PlanetTerraComponent* planetTerraComponent, unsigned int site, int columnX, int columnY);

        void buildColumnMesh(PlanetTerraComponent* planetTerraComponent, const Column& column, Mesh& outMesh) const;

        void rebuildColumn(PlanetTerraComponent* planetTerraComponent, Column& column, bool first);

        void createColumnRender(PlanetTerraComponent* planetTerraComponent, Column& column, Mesh& mesh);

        void destroyColumnRender(const std::shared_ptr<ColumnRender>& columnRender);

        void ensureRootNode(void);

        void destroyRootNode(void);

        Ogre::Vector3 samplePosition(const Column& column, int s, int t, int u) const;

        size_t sampleIndex(const Column& column, int s, int t, int u) const;

    private:
        Ogre::String name;

        Variant* activated;
        Variant* voxelSize;
        Variant* maxDigDepth;
        Variant* maxColumns;
        Variant* rebuildsPerFrame;
        Variant* usePlanetMaterial;
        Variant* datablock;
        Variant* textureScale;
        Variant* castShadows;
        Variant* saveDigging;

        // Render thread only
        Ogre::SceneNode* rootNode;

        // Logic thread only
        std::vector<Site> sites;
        std::unordered_map<uint64_t, Column> columns;
        unsigned long nextColumnId;
        unsigned int meshCounter;

        // Logic thread only: every dig / fill in planet-local coordinates, in order. Replaying them in the same order gives the same sites
        // and columns again (the columns depend only on the planet and the attributes).
        struct DigOperation
        {
            Ogre::Vector3 local = Ogre::Vector3::ZERO;
            Ogre::Real radius = 0.0f;
            bool dig = true;
        };
        std::vector<DigOperation> operations;
        // Operations already applied to the columns (the rest is replayed over the next frames)
        size_t appliedOperations = 0u;
        // The file was read for this simulation run
        bool operationsLoaded = false;
        // Changed since the last write, written when the timer runs out
        bool operationsDirty = false;
        Ogre::Real saveTimer = 0.0f;
    };

} // namespace NOWA

#endif
