/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef PROCEDURAL_TREE_COMPONENT_H
#define PROCEDURAL_TREE_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

namespace OgreNewt
{
    class Body;
    class Hinge;
}

namespace NOWA
{
    /**
     * @class ProceduralTreeComponent
     * @brief Procedurally generated trees, from a small bush tree to a giant tree the player climbs branch by branch.
     *
     * The tree is grown from 'Seed': the same seed and the same attributes always give the same tree on every machine.
     * The trunk is a bent, tapering tube of 'Trunk Height' meters along local +Y, starting at the node. Branches sit
     * along it every 'Branch Spacing' meters (randomised by 'Spacing Jitter'), or exactly 'Branch Count' of them when
     * that is above 0. 'Side Mode' decides to which side they grow; 'Play Plane' lets every main branch grow exactly to
     * the left or right, in the plane of the game - the climbing wall of a giant tree. Each branch can carry twigs again
     * ('Branch Levels').
     *
     * Bark (trunk, branches, twigs) and leaves are two Items on the same node. The leaves are clusters of two crossed
     * alpha tested cards. With a 'Swaying' Wind HLMS variant of the datablocks (TreeBarkSwaying, TreeLeavesSwaying) the
     * branches and leaves sway with the WindComponent: every vertex carries a sway weight in uv1.x (0 on the trunk,
     * growing towards the tips), the leaves move with their branch and flutter on top ('Branch Sway').
     *
     * With 'Walkable Branches' (Play Plane only) every main branch becomes its own physics body at simulation start,
     * hinged to the trunk at the z axis with a spring: the player and enemies stand on it, it gives a little under them
     * and swings back. The trunk has no collision, the player passes in front of it. Like the other procedural components nothing but the attributes is serialized: the geometry is built
     * again from them on load.
     */
    class EXPORTED ProceduralTreeComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<ProceduralTreeComponent> ProceduralTreeComponentPtr;

    public:
        ProceduralTreeComponent();

        virtual ~ProceduralTreeComponent();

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
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void);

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
         * @see GameObjectComponent::isProcedural
         */
        virtual bool isProcedural(void) const override
        {
            return true;
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("ProceduralTreeComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "ProceduralTreeComponent";
        }

        static bool canStaticAddComponent(GameObject* gameObject);

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Grows a procedural tree - from a small tree to a giant tree the player climbs branch by branch.\n\n"
                   "LAYOUT:\n"
                   "- The trunk starts at this GameObject's node and grows 'Trunk Height' meters up along local +Y.\n"
                   "- 'Seed' picks the layout. Same seed and same attributes, same tree, on every machine.\n\n"
                   "TRUNK:\n"
                   "- 'Trunk Radius Bottom' / 'Trunk Radius Top': thickness at the foot and at the top.\n"
                   "- 'Trunk Bend': how much the trunk bends sideways (fraction of its height). 'Trunk Noise': bumps in its\n"
                   "  thickness. 'Root Flare': the foot is this many times thicker (1 = none).\n\n"
                   "BRANCHES:\n"
                   "- 'Branch Count' > 0: exactly that many branches, evenly spread. 0: a branch every 'Branch Spacing'\n"
                   "  meters, each gap randomised by 'Spacing Jitter' - the count follows by chance.\n"
                   "- 'Branch Start Height': no branches below this height (meters). 'Branches Per Whorl': branches growing\n"
                   "  at the same height, spread around the trunk.\n"
                   "- 'Side Mode': Random (any side), Alternate (left / right in turn, a little scattered), Spiral (golden\n"
                   "  angle around the trunk), Play Plane (exactly left / right in the plane of the game, for climbing).\n"
                   "- 'Branch Angle': degrees between trunk and branch (90 = horizontal). 'Branch Length' at the bottom,\n"
                   "  'Length Falloff' makes the upper branches shorter (0 = all equal). 'Branch Droop' bends them down.\n"
                   "- 'Branch Radius Factor': branch thickness compared to the trunk where it grows.\n"
                   "- 'Branch Levels': 1 = only branches, 2 = branches with twigs, 3 = twigs with twigs. 'Twigs Per Branch'.\n\n"
                   "MATERIAL:\n"
                   "- 'Bark Datablock': PBS datablock of trunk and branches (e.g. TreeBark). 'Bark UV Tiling': repeats per\n"
                   "  meter around (x) and along (y) the wood; around the trunk it is rounded to whole repeats, so there is\n"
                   "  no seam.\n"
                   "- 'Radial Segments': corners of the trunk ring, branches get fewer. 'Detail' scales rings and segments\n"
                   "  (0.3 for trees far in the background, 1 normal).\n"
                   "- 'Bark Shadows': whether trunk and branches cast shadows.\n\n"
                   "LEAVES:\n"
                   "- 'Leaf Datablock': datablock of the leaf cluster cards (e.g. TreeLeaves). If the Wind HLMS has the same name\n"
                   "  plus 'Swaying' (TreeLeavesSwaying), that one is used: the leaves sway when a WindComponent exists. Empty = no leaves.\n"
                   "- 'Leaf Size': edge of one cluster card in meters. 'Leaf Density': clusters per meter of leafy limb, 0 = none.\n"
                   "- 'Leaf Start': from which fraction of their length the outermost limbs carry leaves. Climbing branches\n"
                   "  (Play Plane) keep their inner 60 % free as walkway, their leaves grow up or behind.\n"
                   "- 'Leaf Shadows': whether the leaves cast shadows. Off by default, it is the most expensive part of a tree.\n\n"
                   "WIND:\n"
                   "- 'Branch Sway': how much the branches sway, 1 = the tips move like a grass blade, 0 = rigid. Needs a WindComponent\n"
                   "  and the Wind datablock '<Bark Datablock>Swaying' (TreeBarkSwaying). The trunk stands still, the leaves move with\n"
                   "  their branch. Walkable branches stay rigid, the physics moves them.\n\n"
                   "WALKABLE BRANCHES (Side Mode 'Play Plane' only):\n"
                   "- 'Walkable Branches': at simulation start every main branch (with its twigs and leaves) becomes a dynamic body\n"
                   "  with a capsule collision, hinged to the trunk around the z axis. It springs back to its rest angle.\n"
                   "- The bodies use this GameObject's Category. Set it to e.g. 'Branch' and add PhysicsMaterialComponents\n"
                   "  Branch/Player and Branch/Enemy with ContactBehavior 'Carrier', and Branch/Branch not collideable.\n"
                   "- 'Branch Mass': heavier = stiffer under the same load. 'Branch Spring': spring of the hinge (higher = stiffer,\n"
                   "  faster swing). 'Branch Damper': how fast the swing dies out. 'Branch Max Bend': hinge limit in degrees.\n"
                   "- 'Branch Min Thickness': minimum collision radius, so even the thin tip can be stood on.\n"
                   "- The trunk has no collision: the player walks in front of it to the other side.\n\n"
                   "LUA API:\n"
                   "- getProceduralTreeComponent() on a GameObject returns this component.\n"
                   "- setSeed(s), setTrunkHeight(h), setBranchCount(c), setBarkDatablock(name), setLeafDatablock(name),\n"
                   "  setLeafShadows(b), regenerate().\n";
        }

        static std::optional<NOWA::GameObjectTypeDescriptor> getStaticTypeDescriptor()
        {
            NOWA::GameObjectTypeDescriptor desc;
            desc.type = eType::ITEM;
            desc.displayName = "Tree";
            desc.meshToDisplay = "Node.mesh";
            desc.needsMeshItem = false;
            desc.enterMeshModifyMode = false;
            desc.autoComponents = {"ProceduralTreeComponent"};
            desc.guardWithPluginCheck = true;
            return desc;
        }

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        virtual Ogre::String getClassName(void) const override
        {
            return "ProceduralTreeComponent";
        }

        virtual Ogre::String getParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        // -- Attribute access --

        void setActivated(bool activated);

        bool isActivated(void) const;

        void setSeed(int seed);

        int getSeed(void) const;

        void setTrunkHeight(Ogre::Real trunkHeight);

        Ogre::Real getTrunkHeight(void) const;

        /**
         * @brief Exactly this many branches along the trunk. 0 = one every 'Branch Spacing' meters, randomised.
         */
        void setBranchCount(int branchCount);

        int getBranchCount(void) const;

        void setSideMode(const Ogre::String& sideMode);

        Ogre::String getSideMode(void) const;

        /**
         * @brief Bark datablock of trunk and branches. Material only, no rebuild.
         */
        void setBarkDatablock(const Ogre::String& datablockName);

        Ogre::String getBarkDatablock(void) const;

        /**
         * @brief Whether trunk and branches cast shadows. No rebuild.
         */
        void setBarkShadows(bool barkShadows);

        bool getBarkShadows(void) const;

        /**
         * @brief Number of triangles of the bark mesh, after the last build.
         */
        unsigned int getBarkTriangleCount(void) const;

        /**
         * @brief Leaf datablock. Its 'Swaying' Wind HLMS variant is used when it exists. Empty = no leaves. Rebuilds.
         */
        void setLeafDatablock(const Ogre::String& datablockName);

        Ogre::String getLeafDatablock(void) const;

        /**
         * @brief Whether the leaves cast shadows. No rebuild.
         */
        void setLeafShadows(bool leafShadows);

        bool getLeafShadows(void) const;

        /**
         * @brief Number of triangles of the leaf mesh, after the last build.
         */
        unsigned int getLeafTriangleCount(void) const;

        /**
         * @brief Walkable branches (Play Plane only): at simulation start every main branch becomes a springy physics body.
         */
        void setWalkableBranches(bool walkableBranches);

        bool getWalkableBranches(void) const;

        /**
         * @brief Number of walkable branch bodies while the simulation runs, else 0.
         */
        unsigned int getWalkableBranchCount(void) const;

        /**
         * @brief Rebuilds the tree. Every attribute change already does this, so it is only needed to collapse several
         *        changes made from Lua into one rebuild.
         */
        void regenerate(void);

    public:
        static Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static Ogre::String AttrSeed(void)
        {
            return "Seed";
        }
        static Ogre::String AttrTrunkHeight(void)
        {
            return "Trunk Height";
        }
        static Ogre::String AttrTrunkRadiusBottom(void)
        {
            return "Trunk Radius Bottom";
        }
        static Ogre::String AttrTrunkRadiusTop(void)
        {
            return "Trunk Radius Top";
        }
        static Ogre::String AttrTrunkBend(void)
        {
            return "Trunk Bend";
        }
        static Ogre::String AttrTrunkNoise(void)
        {
            return "Trunk Noise";
        }
        static Ogre::String AttrRootFlare(void)
        {
            return "Root Flare";
        }
        static Ogre::String AttrBranchCount(void)
        {
            return "Branch Count";
        }
        static Ogre::String AttrBranchSpacing(void)
        {
            return "Branch Spacing";
        }
        static Ogre::String AttrSpacingJitter(void)
        {
            return "Spacing Jitter";
        }
        static Ogre::String AttrBranchStartHeight(void)
        {
            return "Branch Start Height";
        }
        static Ogre::String AttrBranchesPerWhorl(void)
        {
            return "Branches Per Whorl";
        }
        static Ogre::String AttrSideMode(void)
        {
            return "Side Mode";
        }
        static Ogre::String AttrBranchAngle(void)
        {
            return "Branch Angle";
        }
        static Ogre::String AttrBranchLength(void)
        {
            return "Branch Length";
        }
        static Ogre::String AttrLengthFalloff(void)
        {
            return "Length Falloff";
        }
        static Ogre::String AttrBranchDroop(void)
        {
            return "Branch Droop";
        }
        static Ogre::String AttrBranchRadiusFactor(void)
        {
            return "Branch Radius Factor";
        }
        static Ogre::String AttrBranchLevels(void)
        {
            return "Branch Levels";
        }
        static Ogre::String AttrTwigsPerBranch(void)
        {
            return "Twigs Per Branch";
        }
        static Ogre::String AttrBarkDatablock(void)
        {
            return "Bark Datablock";
        }
        static Ogre::String AttrBarkUVTiling(void)
        {
            return "Bark UV Tiling";
        }
        static Ogre::String AttrRadialSegments(void)
        {
            return "Radial Segments";
        }
        static Ogre::String AttrDetail(void)
        {
            return "Detail";
        }
        static Ogre::String AttrBarkShadows(void)
        {
            return "Bark Shadows";
        }
        static Ogre::String AttrLeafDatablock(void)
        {
            return "Leaf Datablock";
        }
        static Ogre::String AttrLeafSize(void)
        {
            return "Leaf Size";
        }
        static Ogre::String AttrLeafDensity(void)
        {
            return "Leaf Density";
        }
        static Ogre::String AttrLeafStart(void)
        {
            return "Leaf Start";
        }
        static Ogre::String AttrLeafShadows(void)
        {
            return "Leaf Shadows";
        }
        static Ogre::String AttrBranchSway(void)
        {
            return "Branch Sway";
        }
        static Ogre::String AttrWalkableBranches(void)
        {
            return "Walkable Branches";
        }
        static Ogre::String AttrBranchMass(void)
        {
            return "Branch Mass";
        }
        static Ogre::String AttrBranchSpring(void)
        {
            return "Branch Spring";
        }
        static Ogre::String AttrBranchDamper(void)
        {
            return "Branch Damper";
        }
        static Ogre::String AttrBranchMaxBend(void)
        {
            return "Branch Max Bend";
        }
        static Ogre::String AttrBranchMinThickness(void)
        {
            return "Branch Min Thickness";
        }
        static Ogre::String AttrPlayPlaneZOffset(void)
        {
            return "Play Plane Z Offset";
        }

    private:
        /**
         * @brief Grows the branch skeleton from the attributes and turns it into the bark vertex and index buffers.
         *        Pure CPU work, safe on the logic thread.
         */
        void buildGeometry(void);

        void createTreeMesh(void);

        void createTreeMeshInternal(const std::vector<float>& vertices, const std::vector<Ogre::uint32>& indices);

        /**
         * @brief Second Item on the node for the leaves. Render thread only, after createTreeMeshInternal.
         */
        void createLeafMeshInternal(const std::vector<float>& vertices, const std::vector<Ogre::uint32>& indices);

        void destroyTreeMesh(void);

        /**
         * @brief Sets the bark datablock on the item. Render thread only.
         */
        void applyBarkDatablock(void);

        /**
         * @brief Sets the leaf datablock on the leaf item, preferring its 'Swaying' Wind variant. Render thread only.
         */
        void applyLeafDatablock(void);

        /**
         * @brief The attributes in the order they are written, for the generic read, write and clone.
         */
        void registerTreeAttribute(Variant* variant, const char* xmlType);

        /**
         * @brief Nodes, items, bodies and hinges of the walkable branches. Logic thread, items via render command.
         */
        void createWalkableBranches(void);

        void destroyWalkableBranches(void);

    private:
        struct WalkableCapsule
        {
            Ogre::Vector3 start;
            Ogre::Vector3 end;
            Ogre::Real radiusStart;
            Ogre::Real radiusEnd;
        };

        // One walkable branch: geometry in branch space (origin = pivot on the trunk axis, tree orientation), and its runtime objects
        struct WalkableBranch
        {
            Ogre::Vector3 pivot = Ogre::Vector3::ZERO;
            Ogre::Real length = 0.0f;
            std::vector<float> barkVertices;
            std::vector<Ogre::uint32> barkIndices;
            std::vector<float> leafVertices;
            std::vector<Ogre::uint32> leafIndices;
            std::vector<WalkableCapsule> capsules;

            OgreNewt::Body* body = nullptr;
            OgreNewt::Hinge* joint = nullptr;
            Ogre::SceneNode* node = nullptr;
            Ogre::Item* barkItem = nullptr;
            Ogre::Item* leafItem = nullptr;
            Ogre::MeshPtr barkMesh;
            Ogre::MeshPtr leafMesh;
        };

        Ogre::String name;

        Variant* activated;
        Variant* seed;
        Variant* trunkHeight;
        Variant* trunkRadiusBottom;
        Variant* trunkRadiusTop;
        Variant* trunkBend;
        Variant* trunkNoise;
        Variant* rootFlare;
        Variant* branchCount;
        Variant* branchSpacing;
        Variant* spacingJitter;
        Variant* branchStartHeight;
        Variant* branchesPerWhorl;
        Variant* sideMode;
        Variant* branchAngle;
        Variant* branchLength;
        Variant* lengthFalloff;
        Variant* branchDroop;
        Variant* branchRadiusFactor;
        Variant* branchLevels;
        Variant* twigsPerBranch;
        Variant* barkDatablock;
        Variant* barkUVTiling;
        Variant* radialSegments;
        Variant* detail;
        Variant* barkShadows;
        Variant* leafDatablock;
        Variant* leafSize;
        Variant* leafDensity;
        Variant* leafStart;
        Variant* leafShadows;
        Variant* branchSway;
        Variant* walkableBranches;
        Variant* branchMass;
        Variant* branchSpring;
        Variant* branchDamper;
        Variant* branchMaxBend;
        Variant* branchMinThickness;
        Variant* playPlaneZOffset;

        // All attributes above with their XML type ("2" int, "6" real, "7" string or list, "8" vector2, "12" bool), in order.
        std::vector<std::pair<Variant*, Ogre::String>> treeAttributes;

        // 14 floats per vertex: position, normal, tangent (xyz + handedness), uv, uv1 = (sway weight, branch phase).
        std::vector<float> barkVertices;
        std::vector<Ogre::uint32> barkIndices;
        unsigned int barkTriangleCount;

        // 14 floats per vertex: position, normal, tangent (xyz + handedness), uv, uv1 = (sway weight, branch phase).
        std::vector<float> leafVertices;
        std::vector<Ogre::uint32> leafIndices;
        unsigned int leafTriangleCount;

        Ogre::MeshPtr treeMesh;
        Ogre::Item* treeItem;
        Ogre::MeshPtr leafMesh;
        Ogre::Item* leafItem;

        std::vector<WalkableBranch> walkableBranchList;
        // Between connect and disconnect: only then the walkable branches exist as bodies
        bool simulating;
    };

} // namespace NOWA

#endif
