/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef PROCEDURAL_BLOCK_COMPONENT_H
#define PROCEDURAL_BLOCK_COMPONENT_H

#include "OgrePlugin.h"

#include "gameobject/GameObjectComponent.h"
#include <array>
#include <vector>

namespace NOWA
{
    class PhysicsArtifactComponent;

    /**
     * @class ProceduralBlockComponent
     * @brief A single solid rectangular block, sized in exact meters, for building straight
     *        platforms.
     *
     * The simplest of the procedural mesh components - even simpler than
     * ProceduralThornComponent. There is no Segment Mode, no mouse-driven editing, no undo/redo:
     * every dimension is a typed-in property, and changing one throws the block away and
     * regenerates it. 'Datablock' covers the block's body; an optional 'Top Datablock' covers
     * its top surface and top chamfers, an optional 'Cap Datablock' a 'Top Cap Height' strip at
     * the top of every wall (e.g. grass on top, a grass edge on the strip, rock on the sides).
     * Each of them is its own submesh. 'Use Grass' and 'Use Trees' grow swaying grass and trees on
     * the walkable top, exactly like ProceduralPlatformComponent does.
     *
     * SIZE
     *
     * Length and Height are given as whole-meter counts rather than arbitrary Reals - 'Columns'
     * (length, along X) and 'Rows' (height, along Y), one meter each - so a platform built from
     * several of these blocks lines up on exact meter boundaries by construction, the same way a
     * tile-based level would. 'Depth' (along Z) is a plain Real in meters, not row/column based -
     * matching how ProceduralPlatformBoundaryComponent's own Depth is also the one dimension that
     * is never divided into cells.
     *
     * The block is built in the GameObject's local space, with its lower-left-front corner at
     * the origin:
     *
     *   x: 0 .. Columns (meters)
     *   y: 0 .. Rows (meters)
     *   z: -Depth/2 .. +Depth/2 (centred, matching every other component's depth convention)
     *
     * GEOMETRY
     *
     * An axis-aligned box whose top edges are chamfered by 'Bevel Size' (0 = sharp box; the
     * left and right ends can be excluded), or a ramp when 'Use Gradient' is set, whose slope
     * edges are chamfered the same way. Winding for each face is derived from
     * its intended outward normal via the same self-correcting cross-product check
     * ProceduralPlatformBoundaryComponent::addBoundaryQuad already uses, rather than working out
     * winding order by hand per face - that already-proven approach is reused here on purpose,
     * instead of repeating the manual-winding approach that needed several rounds of fixing on
     * ProceduralThornComponent's cones.
     */
    class EXPORTED ProceduralBlockComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<ProceduralBlockComponent> ProceduralBlockCompPtr;

    public:
        ProceduralBlockComponent();

        virtual ~ProceduralBlockComponent();

        // Ogre::Plugin
        virtual const Ogre::String& getName() const override;

        virtual void install(const Ogre::NameValuePairList* options) override;

        virtual void shutdown() override;

        virtual void uninstall() override;

        virtual void initialise() override;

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
         * @see GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void) override;

        /**
         * @see GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating) override;

        /**
         * @see GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see GameObjectComponent::isProcedural
         */
        virtual bool isProcedural(void) const override
        {
            return true;
        }

        /**
         * @see GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        virtual Ogre::String getClassName(void) const override
        {
            return "ProceduralBlockComponent";
        }

        virtual Ogre::String getParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("ProceduralBlockComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "ProceduralBlockComponent";
        }

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Creates a single solid rectangular block, sized in exact meters, for building straight platforms.\n\n"

                   "SIZE:\n"
                   "- 'Columns' is the block's length in whole meters, along the direction of travel (1 column = 1 meter).\n"
                   "- 'Rows' is the block's height in whole meters (1 row = 1 meter).\n"
                   "- 'Depth' is the block's depth in meters, a plain value rather than row/column based.\n"
                   "- Changing any of these regenerates the whole block from scratch. There is no mouse-driven editing\n"
                   "  and no undo/redo for this component - every dimension is typed in.\n\n"

                   "SHAPE:\n"
                   "- 'Bevel Size' chamfers the top edges in meters. 0 = no bevel at all.\n"
                   "- 'Bevel Left' / 'Bevel Right' include the block's ends. Switch them off where blocks join seamlessly.\n"
                   "- 'Use Gradient' builds a ramp instead of a box. Its slope's front and back edges are chamfered.\n\n"

                   "MATERIAL:\n"
                   "- 'Datablock' is the material of the block's body.\n"
                   "- 'Top Datablock' (optional) is the material of the top surface and the top chamfers, e.g. grass.\n"
                   "  Empty = 'Datablock' everywhere.\n"
                   "- 'Cap Datablock' (optional) is the material of the 'Top Cap Height' strip at the top of every wall.\n"
                   "  Empty = 'Top Datablock'. With a cap, cap and body share one mapping measured down from the top edge\n"
                   "  (v = 0 there), so a cap texture that is the body texture with grass over its upper rows runs on seamlessly.\n"
                   "- 'UV Tiling' scales the texture in meters per repeat.\n\n"

                   "GRASS AND TREES:\n"
                   "- 'Use Grass' scatters swaying cross-quad grass blades over the walkable top (on a ramp: the slope).\n"
                   "  Same blades as ProceduralPlatformComponent: 'Grass Material' is a Wind HLMS datablock, 'Grass Density'\n"
                   "  is blades per square meter, 'Grass Blade Width' / 'Grass Blade Height' size one blade.\n"
                   "- 'Use Trees' places 'Tree Mesh' every 'Tree Spacing' meters, upright, only BEHIND 'Tree Z Start' (distance\n"
                   "  from the middle towards the back), so the running lane stays clear. Leaves sway with a matching\n"
                   "  '<LeavesDatablock>Swaying' datablock and a WindComponent in the scene.\n"
                   "- Grass and trees are regenerated from the block and never saved, only their settings are.\n\n"

                   "COLLISION:\n"
                   "- Add a PhysicsArtifactComponent to the same game object and the block is rebuilt as a collision\n"
                   "  hull automatically whenever its geometry changes.\n\n"

                   "LUA API:\n"
                   "- getProceduralBlockComponent() on a GameObject returns this component.\n"
                   "- setColumns(c), setRows(r), setDepth(d) set the size.\n"
                   "- setDatablock(name), setTopDatablock(name), setCapDatablock(name) set the materials.\n"
                   "- setBevelSize(size), setBevelLeft(b), setBevelRight(b), setTopCapHeight(height) set the edge chamfer and the cap strip.\n";
        }

        static std::optional<NOWA::GameObjectTypeDescriptor> getStaticTypeDescriptor()
        {
            NOWA::GameObjectTypeDescriptor desc;
            desc.type = eType::ITEM;
            desc.displayName = "Platform Block";
            desc.meshToDisplay = "Node.mesh";
            desc.needsMeshItem = false;
            desc.enterMeshModifyMode = false;
            desc.autoComponents = {"ProceduralBlockComponent"};
            desc.guardWithPluginCheck = true;
            return desc;
        }

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrColumns(void)
        {
            return "Columns";
        }
        static const Ogre::String AttrRows(void)
        {
            return "Rows";
        }
        static const Ogre::String AttrDepth(void)
        {
            return "Depth";
        }
        static const Ogre::String AttrDatablock(void)
        {
            return "Datablock";
        }
        static const Ogre::String AttrUVTiling(void)
        {
            return "UV Tiling";
        }
        static const Ogre::String AttrUseGradient(void)
        {
            return "Use Gradient";
        }
        static const Ogre::String AttrUseBevel(void)
        {
            // Legacy: no attribute anymore, only skipped when reading older scenes. The bevel is
            // driven by 'Bevel Size' alone (0 = off).
            return "Use Bevel";
        }
        static const Ogre::String AttrBevelSize(void)
        {
            return "Bevel Size";
        }
        static const Ogre::String AttrTopDatablock(void)
        {
            return "Top Datablock";
        }
        static const Ogre::String AttrTopCapHeight(void)
        {
            return "Top Cap Height";
        }
        static const Ogre::String AttrCapDatablock(void)
        {
            return "Cap Datablock";
        }
        static const Ogre::String AttrBevelLeft(void)
        {
            return "Bevel Left";
        }
        static const Ogre::String AttrBevelRight(void)
        {
            return "Bevel Right";
        }
        static const Ogre::String AttrUseGrass(void)
        {
            return "Use Grass";
        }
        static const Ogre::String AttrGrassMaterialName(void)
        {
            return "Grass Material";
        }
        static const Ogre::String AttrGrassDensity(void)
        {
            return "Grass Density";
        }
        static const Ogre::String AttrGrassBladeWidth(void)
        {
            return "Grass Blade Width";
        }
        static const Ogre::String AttrGrassBladeHeight(void)
        {
            return "Grass Blade Height";
        }
        static const Ogre::String AttrUseTrees(void)
        {
            return "Use Trees";
        }
        static const Ogre::String AttrTreeMeshName(void)
        {
            return "Tree Mesh";
        }
        static const Ogre::String AttrTreeSpacing(void)
        {
            return "Tree Spacing";
        }
        static const Ogre::String AttrTreeZStart(void)
        {
            return "Tree Z Start";
        }
        static const Ogre::String AttrTreeScale(void)
        {
            return "Tree Scale";
        }
        static const Ogre::String AttrTreeBranchClusterCount(void)
        {
            return "Tree Branch Clusters";
        }
        static const Ogre::String AttrSeeThrough(void)
        {
            return "See Through";
        }
        static const Ogre::String AttrSeeThroughTransparency(void)
        {
            return "See Through Transparency";
        }
        static const Ogre::String AttrSeeThroughCategories(void)
        {
            return "See Through Categories";
        }
        static const Ogre::String AttrSeeThroughFadeTime(void)
        {
            return "See Through Fade Time";
        }

    public:
        virtual void setActivated(bool activated) override;

        virtual bool isActivated(void) const override;

        void setColumns(int columns);

        int getColumns(void) const;

        void setRows(int rows);

        int getRows(void) const;

        void setDepth(Ogre::Real depth);

        Ogre::Real getDepth(void) const;

        /**
         * @return The block's actual length in meters, i.e. getColumns() * 1.0.
         */
        Ogre::Real getLength(void) const;

        /**
         * @return The block's actual height in meters, i.e. getRows() * 1.0.
         */
        Ogre::Real getHeight(void) const;

        void setDatablock(const Ogre::String& datablock);

        Ogre::String getDatablock(void) const;

        void setUVTiling(const Ogre::Vector2& tiling);

        Ogre::Vector2 getUVTiling(void) const;

        /**
         * @brief Sets whether the block is built as a sloped ramp instead of a straight box.
         * @note	The slope is not a separate angle to configure - it is exactly Rows / Columns
         *			(Height / Length), rising from y = 0 at x = 0 to y = Height at x = Length. Takes
         *			priority over the bevel: a ramp's own sloped top edge is not chamfered by this
         *			component.
         */
        void setUseGradient(bool useGradient);

        bool getUseGradient(void) const;

        /**
         * @brief Sets how far the top edges are chamfered, in meters, along both axes each chamfer
         *        touches: front and back always, the ends depending on setBevelLeft() /
         *        setBevelRight(). On a ramp the slope's front and back edges. 0 = no bevel at all.
         * @note	Clamped at build time to 45% of the block's smallest dimension.
         */
        void setBevelSize(Ogre::Real bevelSize);

        Ogre::Real getBevelSize(void) const;

        /**
         * @brief Sets the datablock for the top surface, the top chamfers and the top cap strip.
         *        Empty uses 'Datablock' for the whole block.
         */
        void setTopDatablock(const Ogre::String& topDatablock);

        Ogre::String getTopDatablock(void) const;

        /**
         * @brief Sets the height in meters of the strip at the top of every wall that uses the
         *        top datablock. 0 = only the top surface and chamfers use it.
         */
        void setTopCapHeight(Ogre::Real topCapHeight);

        Ogre::Real getTopCapHeight(void) const;

        /**
         * @brief Sets the datablock for the top cap strip only. Empty uses the top datablock.
         */
        void setCapDatablock(const Ogre::String& capDatablock);

        Ogre::String getCapDatablock(void) const;

        /**
         * @brief Sets whether the left end (local x = 0) is chamfered too. Off where the block
         *        joins another block seamlessly.
         */
        void setBevelLeft(bool bevelLeft);

        bool getBevelLeft(void) const;

        /**
         * @brief Sets whether the right end (local x = Length) is chamfered too. Off where the
         *        block joins another block seamlessly.
         */
        void setBevelRight(bool bevelRight);

        bool getBevelRight(void) const;

        /**
         * @brief Scatters swaying grass blades over the walkable top (on a ramp: the slope).
         */
        void setUseGrass(bool useGrass);

        bool getUseGrass(void) const;

        void setGrassMaterialName(const Ogre::String& materialName);

        Ogre::String getGrassMaterialName(void) const;

        void setGrassDensity(Ogre::Real density);

        Ogre::Real getGrassDensity(void) const;

        void setGrassBladeWidth(Ogre::Real width);

        Ogre::Real getGrassBladeWidth(void) const;

        void setGrassBladeHeight(Ogre::Real height);

        Ogre::Real getGrassBladeHeight(void) const;

        /**
         * @brief Places upright instances of the tree mesh along the top, behind 'Tree Z Start'.
         */
        void setUseTrees(bool useTrees);

        bool getUseTrees(void) const;

        void setTreeMeshName(const Ogre::String& meshName);

        Ogre::String getTreeMeshName(void) const;

        void setTreeSpacing(Ogre::Real spacing);

        Ogre::Real getTreeSpacing(void) const;

        void setTreeZStart(Ogre::Real zStart);

        Ogre::Real getTreeZStart(void) const;

        void setTreeScale(Ogre::Real scale);

        Ogre::Real getTreeScale(void) const;

        void setTreeBranchClusterCount(int clusterCount);

        int getTreeBranchClusterCount(void) const;

        void setSeeThrough(bool seeThrough);

        bool getSeeThrough(void) const;

        void setSeeThroughTransparency(Ogre::Real transparency);

        Ogre::Real getSeeThroughTransparency(void) const;

        void setSeeThroughCategories(const Ogre::String& categories);

        Ogre::String getSeeThroughCategories(void) const;

        void setSeeThroughFadeTime(Ogre::Real fadeTime);

        Ogre::Real getSeeThroughFadeTime(void) const;

        /**
         * @brief	Gets whether the block is see through right now (a game object of 'See Through Categories' is inside it).
         */
        bool isSeeThroughActive(void) const;

    private:
        // ── See through (secret passages) ────────────────────────────────────────────────
        /**
         * @brief	Whether a game object of 'See Through Categories' is inside the block (local X/Y, Z is ignored: 2.5D, the camera looks along -Z).
         */
        bool isSeeThroughTargetInside(void) const;

        /**
         * @brief	Hands the current fade amount (0 = opaque, 1 = full 'See Through Transparency') to the render thread.
         */
        void applySeeThroughAmount(Ogre::Real amount);

        /**
         * @brief	RENDER-THREAD ONLY. Puts own clones of the datablocks onto the block and makes them transparent (amount > 0), or restores the
         *			original datablocks (amount 0). The datablocks are shared by many blocks, so they are never changed themselves.
         */
        void applySeeThroughInternal(Ogre::Real amount, Ogre::Real transparency);

        /**
         * @brief	RENDER-THREAD ONLY. Restores the original datablocks. The clones are only destroyed with destroyClones (disconnect, new mesh, remove):
         *			creating them again and their shaders each time the player walks into the block let the whole game hang a moment.
         */
        void restoreSeeThroughInternal(bool destroyClones);

        /**
         * @brief	RENDER-THREAD ONLY. Puts the original local AABB back after the shader warm up.
         */
        void endSeeThroughWarmupInternal(void);

        // ── Mesh generation ──────────────────────────────────────────────────────────────
        struct MeshPart
        {
            std::vector<float> vertices;
            std::vector<Ogre::uint32> indices;
            Ogre::uint32 currentVertexIndex = 0;
        };

        // Which surface a face belongs to. Values are the indices into meshParts.
        enum class BlockPart
        {
            BODY = 0,
            TOP = 1,
            CAP = 2
        };

        void rebuildMesh(void);

        /**
         * @brief Returns the meshParts index a surface really goes into: a part without its own
         *        datablock falls back (cap -> top -> body).
         */
        int resolvePart(BlockPart blockPart) const;

        /**
         * @brief Emits one planar triangle (count 3) or quad (count 4) with explicit per-vertex
         *        UVs. Winding and tangent are derived from the outward normal and the UVs.
         */
        void addBlockFace(BlockPart blockPart, const Ogre::Vector3* positions, const Ogre::Vector2* uvs, int count, const Ogre::Vector3& normal);

        /**
         * @brief Emits a planar convex polygon as a fan, after dropping repeated corners.
         */
        void addBlockPolygon(BlockPart blockPart, const std::vector<Ogre::Vector3>& positions, const std::vector<Ogre::Vector2>& uvs, const Ogre::Vector3& normal);

        /**
         * @brief Emits a box whose top edges are chamfered by 'bevel' (0 = plain box): front and
         *        back always, the ends per 'Bevel Left' / 'Bevel Right'. The top 'capHeight' of
         *        every wall becomes the cap part.
         */
        void addBlockBeveledBox(Ogre::Real length, Ogre::Real height, Ogre::Real halfDepth, Ogre::Real bevel, Ogre::Real capHeight);

        /**
         * @brief Emits a right-triangular wedge: flat base, vertical back wall at x = length,
         *        and a sloped top surface from (0, 0) to (length, height) - extruded through
         *        the full depth, with the slope's front and back edges chamfered by 'bevel'.
         */
        void addBlockWedge(Ogre::Real length, Ogre::Real height, Ogre::Real halfDepth, Ogre::Real bevel);

        void createBlockMesh(void);

        void createBlockMeshInternal(const std::array<MeshPart, 3>& parts, const std::array<Ogre::String, 3>& datablockNames);

        void destroyBlockMesh(void);

        void updatePhysicsCollision(void);

        // ── Swaying grass and trees ──────────────────────────────────────────────────────
        // Ported from ProceduralPlatformComponent, see there for the full reasoning. The only
        // block specific part is where the frames come from: the flat top rectangle (or the
        // ramp's slope), cut into one frame per meter. Nothing here is saved - grass and trees
        // are regenerated from the block and the attributes.
        struct BlockSurfaceFrame
        {
            Ogre::Vector3 position;       // Surface point, mesh-local
            Ogre::Vector3 normal;         // Outward surface normal, mesh-local (blade "up")
            Ogre::Vector3 tangent;        // Along the block, mesh-local
            Ogre::Real spanAlong = 0.0f;  // Length of surface this frame represents
            Ogre::Real spanAcross = 0.0f; // Width of surface across the depth axis
        };

        void collectSurfaceFrames(Ogre::Real length, Ogre::Real height, Ogre::Real halfDepth, Ogre::Real bevel);

        void createGrassItems(void);

        void destroyGrassItems(void);

        void regenerateGrass(void);

        bool isLeavesSubMesh(Ogre::HlmsDatablock* datablock) const;

        void clusterLeafVerticesIntoBranches(const std::vector<Ogre::Vector3>& positions, int clusterCount, std::vector<int>& outBranchIds) const;

        Ogre::HlmsDatablock* resolveSwayingLeavesDatablock(Ogre::HlmsDatablock* originalDatablock) const;

        bool prepareSwayingTreeMesh(void);

        void createTreeItems(void);

        void destroyTreeItems(void);

        void regenerateTrees(void);

    private:
        Ogre::String name;

        Variant* activated;
        Variant* columns;
        Variant* rows;
        Variant* depth;
        Variant* useGradient;
        Variant* bevelSize;
        Variant* datablock;
        Variant* uvTiling;
        Variant* topDatablock;
        Variant* topCapHeight;
        Variant* capDatablock;
        Variant* bevelLeft;
        Variant* bevelRight;
        Variant* useGrass;
        Variant* grassMaterialName;
        Variant* grassDensity;
        Variant* grassBladeWidth;
        Variant* grassBladeHeight;
        Variant* useTrees;
        Variant* treeMeshName;
        Variant* treeSpacing;
        Variant* treeZStart;
        Variant* treeScale;
        Variant* treeBranchClusterCount;
        Variant* seeThrough;
        Variant* seeThroughTransparency;
        Variant* seeThroughCategories;
        Variant* seeThroughFadeTime;

        // Interleaved layout: pos.xyz, normal.xyz, tangent.xyzw, uv.xy = 12 floats per vertex -
        // the tangent is included from the start, exactly like ProceduralThornComponent, so a
        // normal-mapped datablock does not fail with "Renderable can't use normal maps but
        // datablock wants normal maps". Body, top and cap are separate parts (see BlockPart),
        // because each becomes its own submesh with its own vertex buffer.
        std::array<MeshPart, 3> meshParts;

        Ogre::Item* blockItem;
        Ogre::String blockMeshName;

        bool isCloning;

        std::vector<BlockSurfaceFrame> surfaceFrames;
        std::vector<Ogre::Item*> grassItems;
        std::vector<Ogre::SceneNode*> grassNodes;
        std::vector<Ogre::Item*> treeItems;
        std::vector<Ogre::SceneNode*> treeNodes;
        Ogre::String preparedTreeMeshName;

        PhysicsArtifactComponent* physicsArtifactComponent;

        // See through: logic thread
        unsigned int seeThroughCategoryId;
        Ogre::Real seeThroughAmount;
        // See through: render thread only
        std::vector<Ogre::HlmsDatablock*> seeThroughOriginalDatablocks;
        std::vector<Ogre::String> seeThroughCloneNames;
        // Whether the clones are on the sub items right now (they stay alive while the block is opaque)
        bool seeThroughClonesApplied;
        // Shader warm up after connect: logic frames left, in which the block is drawn faded (alpha 0.999, nobody sees it). Logic thread.
        int seeThroughWarmupFrames;
        // Render thread: the local AABB is enlarged while warming up (never culled), this is the original one
        bool seeThroughWarmupAabbChanged;
        Ogre::Aabb seeThroughWarmupOriginalAabb;
    };

}; // namespace end

#endif
