/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef PROCEDURAL_PLATFORM_COMPONENT_H
#define PROCEDURAL_PLATFORM_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/PlatformComponentBase.h"
#include "main/Events.h"

#include <map>
#include <set>
#include <utility>
#include <vector>

namespace NOWA
{
    class PhysicsArtifactComponent;

    /**
     * @class ProceduralPlatformComponent
     * @brief Interactive platform building component for 2.5D Metroidvania levels -
     *        click and drag to create platform chains on a fixed depth plane.
     *
     * Features:
     * - Click and drag to draw platforms in real-time, on a fixed local Z plane
     * - Support for straight and curved (Catmull-Rom) platform paths
     * - Dual material system (surface top + ground body)
     * - Height smoothing between connected segments, with authored corners kept sharp
     * - Configurable platform depth (Z thickness) and height (downward slab thickness)
     * - Support for different platform styles (grass, wood, stone, ice, metal)
     * - Platform junctions where 3+ segments meet, so chains can branch/combine (the arms
     *   simply interpenetrate - no patch geometry is generated, see generateJunctionPatch)
     * - Export generated mesh to file
     * - Undo/Redo support for platform segments
     * - Segment mode to select, extend and remove individual segments
     * - Snap-to-existing-endpoint indicator while dragging, both within this component's own
     *   network and across to a SEPARATE ProceduralPlatformComponent
     *   GameObject, which gets merged into this one and removed - mirrors
     *   ProceduralRoadComponent's findOtherRoadNearby/mergeOtherRoadIntoThis exactly.
     *
     * Persistence: the authored path (segments + control points + origin) is stored as a
     * base64 "Path Data" property inside the scene XML itself - see serializePathData. There
     * is no .platformdata side car file any more; the mesh is regenerated from the path on
     * scene load (handleSceneParsed), which also guarantees grass and trees get their
     * surface frames instead of silently disappearing after a save/load round trip.
     *
     * Derives from PlatformComponentBase (not GameObjectComponent directly) so that other
     * code - and other ProceduralPlatformComponent instances performing a cross-network
     * merge - can reference a platform component through its data-level interface
     * (setPlatformData/getPlatformData/getNearestPointOnPlatform) without linking against
     * this plugin, exactly mirroring RoadComponentBase's role for roads.
     */
    class EXPORTED ProceduralPlatformComponent : public PlatformComponentBase, public Ogre::Plugin, public OIS::MouseListener, public OIS::KeyListener
    {
    public:
        typedef boost::shared_ptr<ProceduralPlatformComponent> ProceduralPlatformComponentPtr;

        enum class PlatformStyle
        {
            GRASS = 0, // Grass top, striped dirt/earth body (chunky block look)
            WOOD = 1,  // Bamboo/wood plank top and body
            STONE = 2, // Carved stone block
            ICE = 3,   // Slippery ice block
            METAL = 4  // Riveted metal platform
        };

        enum class BuildState
        {
            IDLE = 0,
            DRAGGING,
            CONFIRMING
        };

        enum class EditMode
        {
            OBJECT,
            SEGMENT
        };

        // Two structural buffers: surface = top walkable face, ground = body/side/bottom
        // faces. There used to be a third, JUNCTION, carried over from
        // ProceduralRoadComponent's CENTER/EDGE/JUNCTION split - but a road junction is
        // genuinely separate geometry with its own datablock, whereas a platform junction is
        // just more arm surface. Nothing ever passed it to addPlatformQuad, so it produced an
        // empty dummy submesh on every rebuild until it was removed along with its buffers,
        // its cached copies and its slots in the undo/redo blob format.
        enum class PlatformMeshBuffer
        {
            SURFACE,
            GROUND
        };

        struct PlatformControlPoint
        {
            // x = horizontal position along the platform plane.
            // y = 0 (placeholder, the real height is kept separately below).
            // z = this point's offset along the DEPTH axis. Normally the platform's own base
            //     plane constant for every point, i.e. a single flat layer. Segment mode's
            //     U / SHIFT+U nudge shifts a whole segment's points off it, so a loop's
            //     entry and exit lanes can pass in front of / behind each other instead of
            //     intersecting (the Sonic crossover). Only the values at a CHAIN'S TWO ENDS
            //     are read: rebuildMesh ramps linearly by arc length between them and gives
            //     every path point its own offset, which generatePlatformBox sweeps per point.
            //     The surface therefore drifts across in depth over the whole chain and stays
            //     continuous - no step, nothing to fall through. Both serialisation paths (the
            //     "Path Data" scene property and the undo/redo blob) already wrote and read
            //     this field before it meant anything, so neither needed a version bump.
            Ogre::Vector3 position;
            Ogre::Real rawHeight = 0.0f;      // Vertical position exactly as placed by the user drag (no raycast involved - there is no terrain to sample)
            Ogre::Real smoothedHeight = 0.0f; // Vertical position after gradient smoothing between segments
            Ogre::Real distFromStart = 0.0f;  // Accumulated distance from chain start (for UV)
            // DERIVED, never serialized: the depth offset this point is actually DRAWN at,
            // recomputed by every rebuildMesh. position.z above is the authored value the
            // U / SHIFT+U nudge writes; what gets drawn is the ramp between a chain's two
            // ends, so the two differ everywhere in between. Anything that has to line up
            // with the visible geometry - the segment overlay, Segment-mode picking, the
            // snap indicator - must read renderZ, not position.z.
            Ogre::Real renderZ = 0.0f;
        };

        struct PlatformSegment
        {
            std::vector<PlatformControlPoint> controlPoints;
            bool isCurved;
            Ogre::Real curvature; // 0.0 = straight, 1.0 = maximum curve
            // Set by rebuildMesh when this run continues into the next one at a hairpin
            // reversal cut - generatePlatformBox then skips the end-cap there, because the
            // previous run's own back cap already closes that seam and two coincident caps
            // z-fight. A junction end is NOT a skip case any more: nothing fills that
            // opening since junctions build no geometry, so the cap has to be drawn.
            bool skipFrontCap = false;
            bool skipBackCap = false;
        };

        // A junction generates NO geometry - see generateJunctionPatch in the .cpp for the
        // full reasoning. All that survives here is enough to (a) know that a chain end sits
        // on a junction, so its endpoint can be snapped onto the junction centre and pushed
        // slightly past it, and (b) emit a useful [JUNCTION-DEBUG] line. The per-arm trim
        // distances that used to drive a fan/hub patch are gone with the trimming itself.
        struct JunctionPoint
        {
            Ogre::Vector3 worldPos;
            std::vector<size_t> segIndices;
            std::vector<Ogre::Vector3> armDirs; // Per-arm outward direction, in the platform plane (x/height), z always 0 - logging only
            // Per-arm connection point (x, height), z always 0 - one point per arm. Recorded
            // by rebuildMesh after each arm's endpoint has been snapped and overshot, and
            // read only by the [JUNCTION-DEBUG] log.
            std::vector<Ogre::Vector3> patchCorners;
            std::vector<Ogre::Real> armDepths;
        };

    public:
        ProceduralPlatformComponent();
        virtual ~ProceduralPlatformComponent();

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
         * @see		GameObjectComponent::onAddComponent
         */
        virtual void onAddComponent(void) override;

        /**
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void);

        /**
         * @see		GameObjectComponent::onOtherComponentRemoved
         */
        virtual void onOtherComponentRemoved(unsigned int index) override;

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

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("ProceduralPlatformComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "ProceduralPlatformComponent";
        }

        static bool canStaticAddComponent(GameObject* gameObject);

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Creates procedural 2.5D platform chains on a fixed depth plane, for Metroidvania-style levels.\n"
                   "A chain can also be ramped across depth in Segment Mode (see U / SHIFT+U below).\n\n"
                   "PLATFORM BUILDING (Object Mode):\n"
                   "- Left-click anywhere to start a new platform segment. The first click of the whole\n"
                   "  chain fixes the local Z (depth) plane every further segment will be drawn on.\n"
                   "- Move the mouse to preview the segment, then left-click again to confirm it.\n"
                   "- Hold SHIFT while confirming to automatically chain the next segment from the endpoint.\n"
                   "- Hold CTRL to constrain the segment direction to horizontal or vertical.\n"
                   "- Right-click or press ESC to cancel the current segment.\n"
                   "- Press CTRL+Z to undo the last confirmed segment.\n\n"
                   "SEGMENT MODE:\n"
                   "- Set the 'Edit Mode' property to 'Segment' to enter segment editing.\n"
                   "- Left-click near any platform segment to select it. The selected segment is highlighted.\n"
                   "- Press X to delete the selected segment. The remaining platform rebuilds automatically.\n"
                   "- Press U to shift the selected segment one Platform Depth along the depth axis,\n"
                   "  SHIFT+U to shift it back. Repeat for a larger offset. Use this where a loop\n"
                   "  crosses itself, so the two lanes pass in front of / behind each other instead\n"
                   "  of intersecting.\n"
                   "- The whole chain then ramps smoothly from the offset at its first endpoint to the\n"
                   "  one at its last, so the surface stays continuous all the way round - a loop\n"
                   "  becomes a gentle helix rather than gaining a step to fall through.\n"
                   "- Because only the two chain ENDS are read, select the FIRST or LAST segment of a\n"
                   "  chain. Nudging a segment in the middle changes nothing visible.\n"
                   "- Extending a chain with E after nudging makes the ramp span the new, longer\n"
                   "  chain, so earlier parts drift back toward the start offset. Nudge once the\n"
                   "  chain is complete if you want the depths to stay put.\n"
                   "- Press E to extend a new segment from the tail endpoint of the selected segment.\n"
                   "  Drag the mouse to preview the extension, then left-click to confirm.\n"
                   "  Press ESC to cancel the extension.\n"
                   "- Press ESC (without extending) to deselect the current segment.\n"
                   "- When building or extending near an existing segment endpoint, a green snap circle\n"
                   "  appears. Release at that point to snap exactly to the endpoint, closing the chain\n"
                   "  or connecting to an existing junction.\n\n"
                   "JUNCTIONS:\n"
                   "- When three or more segments share an endpoint they form a junction - this is how\n"
                   "  segments combine into more complex, branching platform shapes.\n"
                   "- No extra junction geometry is built. Each arm runs all the way into the junction\n"
                   "  and the arms simply share solid volume, which for a slab extruded through a fixed\n"
                   "  depth is already the correct shape - the player can walk through it in any\n"
                   "  direction, and the wedge between two arms stays correctly empty.\n"
                   "- Junction matching only looks at where a chain ends in (x, height) - it does not\n"
                   "  take a segment's depth-nudge offset into account, so two arms nudged to different\n"
                   "  depths still register as one junction if their (x, height) endpoint coincides.\n\n"
                   "PLATFORM STYLES:\n"
                   "- Grass: grass surface top, striped dirt/earth body.\n"
                   "- Wood: bamboo/wood plank surface and body.\n"
                   "- Stone: carved stone block.\n"
                   "- Ice: slippery ice block.\n"
                   "- Metal: riveted metal platform.\n\n"
                   "DEPTH / HEIGHT:\n"
                   "- 'Platform Depth' is the Z-thickness of the block (how far it extends front-to-back\n"
                   "  at whatever depth the segment sits at) - the same role roadWidth plays for roads,\n"
                   "  just on the third axis instead of sideways, since the path itself already IS the\n"
                   "  width. It also sets the step size for the U / SHIFT+U depth nudge.\n"
                   "- 'Platform Height' is the slab's thickness, measured PERPENDICULAR to the path -\n"
                   "  so it is the downward thickness of a flat platform and the sideways thickness of\n"
                   "  a vertical wall. Segments can be drawn at any angle, vertical included.\n"
                   "- 'Smoothing Factor' controls how much height changes between connected segments are\n"
                   "  blended. Waypoints turning by more than ~60 degrees are treated as deliberate\n"
                   "  corners and stay sharp; gentler turns are curved through.\n"
                   "- 'Curve Subdivisions' controls how many interpolated points are used per segment.\n\n"

                   "GRASS:\n"
                   "- 'Use Grass' scatters procedural cross-quad blades over the walkable surface,\n"
                   "  everywhere the platform goes - up walls and around the inside of loops included.\n"
                   "- Blades are built in the SURFACE's own frame, so they stand off the platform at\n"
                   "  whatever angle that piece of platform faces, rather than always pointing up.\n"
                   "- 'Grass Material' is a Wind HLMS datablock (HLMS_USER0); blades sway when a\n"
                   "  WindComponent exists in the scene. A PBS datablock of the same name is used as a\n"
                   "  fallback, in which case the grass is static.\n"
                   "- 'Grass Density' is blades per square meter, so it stays stable when Curve\n"
                   "  Subdivisions changes. 'Grass Blade Width' is a blade's half-width; 'Grass Blade\n"
                   "  Height' is measured along the surface normal.\n"
                   "- Blades are never saved with the platform data - they are regenerated from the\n"
                   "  path, and only the settings above are stored.\n\n"

                   "TREES:\n"
                   "- 'Use Trees' places instances of 'Tree Mesh' along the platform, one every\n"
                   "  'Tree Spacing' meters. Unlike the grass, a tree always stands upright in world\n"
                   "  space, so it never grows sideways out of a wall or hangs off a loop.\n"
                   "- 'Tree Z Start' keeps the running lane clear: trees are only placed BEHIND that\n"
                   "  line, away from the camera. The value is the distance from the middle of the\n"
                   "  platform towards the back - 0 fills the whole back half, larger values push the\n"
                   "  trees further back. At Platform Depth / 2 no trees are placed at all.\n"
                   "- Leaves sway in the wind automatically. Submeshes whose datablock name contains\n"
                   "  leaf, leaves or twig are clustered into 'Tree Branch Clusters' pseudo-branches,\n"
                   "  each swaying with its own phase; bark, trunk, branch and wood submeshes stay\n"
                   "  rigid. This needs a datablock named '<LeavesDatablock>Swaying' in the Wind HLMS\n"
                   "  and a WindComponent in the scene - without either, the tree renders rigid and a\n"
                   "  note is written to the log.\n"
                   "- Like the grass, tree instances are regenerated from the path and never saved.\n\n"
                   "CONVERT TO MESH:\n"
                   "- 'Convert To Mesh' exports the current platform geometry as a static .mesh file\n"
                   "  and replaces this component with a standard mesh item for optimal performance.\n"
                   "- This operation is permanent and cannot be undone procedurally.\n\n"
                   "LUA API:\n"
                   "- getProceduralPlatformComponent() on a GameObject returns this component.\n"
                   "- addPlatformSegment(start, end) adds a segment between two local positions.\n"
                   "- getSegmentCount() returns the current number of segments.\n"
                   "- setPlatformDepth(d), setPlatformHeight(h) adjust geometry dimensions.\n"
                   "- setPlatformStyle(s) sets the style string: Grass, Wood, Stone, Ice, Metal.\n";
        }

        static std::optional<NOWA::GameObjectTypeDescriptor> getStaticTypeDescriptor()
        {
            NOWA::GameObjectTypeDescriptor desc;
            desc.type = eType::ITEM;
            desc.displayName = "Platform";
            desc.meshToDisplay = "Node.mesh";
            desc.needsMeshItem = false;
            desc.enterMeshModifyMode = true;
            desc.autoComponents = {"ProceduralPlatformComponent"};
            desc.guardWithPluginCheck = true;
            return desc;
        }

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        virtual Ogre::String getClassName(void) const override
        {
            return "ProceduralPlatformComponent";
        }

        virtual Ogre::String getParentClassName(void) const override
        {
            return "PlatformComponentBase";
        }

        virtual Ogre::String getParentParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        // Platform building API
        void startPlatformPlacement(const Ogre::Vector3& worldPosition);

        void updatePlatformPreview(const Ogre::Vector3& worldPosition);

        void confirmPlatform(void);

        void updateContinuationPoint(void);

        void cancelPlatform(void);

        void removeLastSegment(void);

        void clearAllSegments(void);

        // Mesh operations
        void rebuildMesh(void);

        /**
         * @brief Intersects the mouse ray with the fixed local depth plane. There is no
         *        terrain to raycast against - the plane itself IS the ground truth for
         *        cursor positioning (equivalent to ProceduralRoadComponent's raycastGround
         *        FALLBACK branch, promoted here to the only branch for THIS purpose).
         *        Cross-network lookup of an existing, separate platform GameObject still
         *        uses a scene query - see findOtherPlatformNearby() / otherPlatformQuery.
         */
        // localZOffset slides the working plane along its own normal, so a caller can
        // intersect the plane a particular segment is actually DRAWN on rather than the
        // platform's base plane. Defaults to the base plane.
        bool raycastFixedPlane(Ogre::Real screenX, Ogre::Real screenY, Ogre::Vector3& hitPosition, Ogre::Real localZOffset = 0.0f);

        // Parallax-correct segment picking: tests every segment against a plane at that
        // segment's own drawn depth (renderZ), instead of comparing everything in one shared
        // plane. Needed once a chain can ramp along the depth axis - see the call site.
        int findNearestSegmentOnScreen(Ogre::Real screenX, Ogre::Real screenY, Ogre::Real radius);

        // Attribute access
        void setActivated(bool activated);

        bool isActivated(void) const;

        void setPlatformDepth(Ogre::Real depth);

        Ogre::Real getPlatformDepth(void) const;

        void setPlatformHeight(Ogre::Real height);

        Ogre::Real getPlatformHeight(void) const;

        /**
         * @brief Keep Ground: the body is not Platform Height thick, it reaches straight down from the top surface to the
         *        level's bottom border (the floor top of the ProceduralPlatformBoundaryComponent in the scene, else the lower
         *        scene bound). A platform pulled up from the floor stays filled below, without gaps.
         */
        void setKeepGround(bool keepGround);

        bool getKeepGround(void) const;

        void setPlatformStyle(const Ogre::String& style);

        Ogre::String getPlatformStyle(void) const;

        void setSnapToGrid(bool snap);

        bool getSnapToGrid(void) const;

        void setGridSize(Ogre::Real size);

        Ogre::Real getGridSize(void) const;

        /**
         * @brief Announces that this component is now the one editing its GameObject.
         *
         * Queues an EventDataEditorMode built with its CLAIMING constructor (mode plus
         * GameObject id plus this component's class name). Every editing component already
         * listens for that event, so the claim reaches all of them through the handler they
         * already have - no second event type, no second listener, and no compile-time
         * dependency between the components involved.
         *
         * Called from this component's own modify-setters, so that touching a component's
         * settings is what makes it the active editing tool.
         */
        void claimEditFocus(void);

        /**
         * @return True if this component may act on editing input: either it holds the claim
         *         for its GameObject, or nobody has claimed one at all.
         */
        bool isEditFocusOwner(void) const;

        void setSmoothingFactor(Ogre::Real factor);

        Ogre::Real getSmoothingFactor(void) const;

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

        /**
         * @brief Sets the random size variation of the trees. 0 = every tree has exactly Tree Scale, 0.3 = each tree gets Tree Scale * (0.7 .. 1.3).
         *        The value per tree is deterministic, so a rebuild or a streamed reload shows the identical tree again.
         */
        void setTreeScaleVariation(Ogre::Real scaleVariation);

        Ogre::Real getTreeScaleVariation(void) const;

        /**
         * @brief Sets the stream distance in meters. 0 = off, every grass cell and tree always exists.
         *        Greater 0 = while the game runs (or the simulation in the editor), only the 10 m cells whose bounds are within this distance (x/y) of the active camera exist.
         *        Cells are loaded when the camera comes closer than the distance and unloaded only when it is 8 m further away, so set it a bit larger
         *        than half the visible width, then loading happens outside the view.
         */
        void setStreamDistance(Ogre::Real streamDistance);

        Ogre::Real getStreamDistance(void) const;

        /**
         * @brief Sets the x ranges in world space where no tree of the platform is placed, e.g. "80:95" or "80:95;120:130".
         *        Useful where something has to pass through the forest behind the lane (a character leaving to -z).
         *        Empty = trees everywhere.
         */
        void setTreeGapsX(const Ogre::String& treeGapsX);

        Ogre::String getTreeGapsX(void) const;

        void setCurveSubdivisions(int subdivisions);

        int getCurveSubdivisions(void) const;

        void setSurfaceDatablock(const Ogre::String& datablock);

        Ogre::String getSurfaceDatablock(void) const;

        void setGroundDatablock(const Ogre::String& datablock);

        Ogre::String getGroundDatablock(void) const;

        void setSurfaceUVTiling(const Ogre::Vector2& tiling);

        Ogre::Vector2 getSurfaceUVTiling(void) const;

        void setGroundUVTiling(const Ogre::Vector2& tiling);

        Ogre::Vector2 getGroundUVTiling(void) const;

        void setEditMode(const Ogre::String& editMode);

        EditMode getEditModeEnum(void) const;

        void deleteSelectedSegment(void);

        void createSegmentOverlay(void);

        void destroySegmentOverlay(void);

        void scheduleSegmentOverlayUpdate(void);

        virtual void setPlatformData(const std::vector<unsigned char>& data) override;

        virtual std::vector<unsigned char> getPlatformData(void) const override;

        virtual bool getNearestPointOnPlatform(const Ogre::Vector3& worldPos, Ogre::Real maxRadius, Ogre::Vector3& outPoint) const override;

        void addPlatformSegment(const Ogre::Vector3& start, const Ogre::Vector3& end);

        int getSegmentCount(void) const;

        Ogre::Vector3 getPlatformConnectionPoint(bool atStart) const;

        Ogre::Vector3 getPlatformApproachDirection(bool atStart) const;

        void addPlatformSegmentBatch(const Ogre::Vector3& start, const Ogre::Vector3& end);

        void finalizeBatch(void);

        void beginBatch(void);

        void endBatch(void);

    public:
        // Static attribute names
        static Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static Ogre::String AttrPlatformDepth(void)
        {
            return "Platform Depth";
        }
        static Ogre::String AttrPlatformHeight(void)
        {
            return "Platform Height";
        }
        static Ogre::String AttrPlatformStyle(void)
        {
            return "Platform Style";
        }
        static Ogre::String AttrKeepGround(void)
        {
            return "Keep Ground";
        }
        static Ogre::String AttrSnapToGrid(void)
        {
            return "Snap To Grid";
        }
        static Ogre::String AttrGridSize(void)
        {
            return "Grid Size";
        }
        static Ogre::String AttrSmoothingFactor(void)
        {
            return "Smoothing Factor";
        }
        static Ogre::String AttrUseGrass(void)
        {
            return "Use Grass";
        }
        static Ogre::String AttrGrassMaterialName(void)
        {
            return "Grass Material";
        }
        static Ogre::String AttrGrassDensity(void)
        {
            return "Grass Density";
        }
        static Ogre::String AttrGrassBladeWidth(void)
        {
            return "Grass Blade Width";
        }
        static Ogre::String AttrGrassBladeHeight(void)
        {
            return "Grass Blade Height";
        }
        static Ogre::String AttrUseTrees(void)
        {
            return "Use Trees";
        }
        static Ogre::String AttrTreeMeshName(void)
        {
            return "Tree Mesh";
        }
        static Ogre::String AttrTreeSpacing(void)
        {
            return "Tree Spacing";
        }
        static Ogre::String AttrTreeZStart(void)
        {
            return "Tree Z Start";
        }
        static Ogre::String AttrTreeScale(void)
        {
            return "Tree Scale";
        }
        static Ogre::String AttrTreeBranchClusterCount(void)
        {
            return "Tree Branch Clusters";
        }
        static Ogre::String AttrTreeScaleVariation(void)
        {
            return "Tree Scale Variation";
        }
        static Ogre::String AttrStreamDistance(void)
        {
            return "Stream Distance";
        }
        static Ogre::String AttrTreeGapsX(void)
        {
            return "Tree Gaps X";
        }
        static Ogre::String AttrCurveSubdivisions(void)
        {
            return "Curve Subdivisions";
        }
        static Ogre::String AttrSurfaceDatablock(void)
        {
            return "Surface Datablock";
        }
        static Ogre::String AttrGroundDatablock(void)
        {
            return "Ground Datablock";
        }
        static Ogre::String AttrSurfaceUVTiling(void)
        {
            return "Surface UV Tiling";
        }
        static Ogre::String AttrGroundUVTiling(void)
        {
            return "Ground UV Tiling";
        }
        // The authored path, base64 encoded, stored directly inside the scene's own XML
        // instead of in a side car file. This is NOT an editor attribute (no Variant, it
        // never shows up in the properties panel) - it is pure serialisation state, written
        // by writeXML and consumed by init() at exactly the same position in the property
        // order, which is all init()'s strictly sequential reader needs.
        static Ogre::String AttrPathData(void)
        {
            return "Path Data";
        }
        static Ogre::String AttrEditMode()
        {
            return "Edit Mode";
        }
        static const Ogre::String AttrConvertToMesh(void)
        {
            return "Convert To Mesh";
        }

    protected:
        // Mouse handling for interactive platform building
        virtual bool mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

        virtual bool mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

        virtual bool mouseMoved(const OIS::MouseEvent& evt) override;

        virtual bool keyPressed(const OIS::KeyEvent& evt) override;

        virtual bool keyReleased(const OIS::KeyEvent& evt) override;

        virtual bool executeAction(const Ogre::String& actionId, NOWA::Variant* attribute) override;

    private:
        void createPlatformMesh(void);

        // Diagnostic-only: scans every generated triangle across all three mesh buffers
        // (surface, ground, junction) for pairs whose centroid is nearly identical AND
        // whose normal is nearly parallel (same or opposite direction) - the actual
        // geometric signature of z-fighting, rather than guessing from screenshots or
        // hand-checking a handful of coordinates. Logs full details only for suspected
        // pairs, tagged "[ZFIGHT-DEBUG]". O(n^2) over triangle count - fine for the size of
        // meshes involved in testing, not meant to run outside debugging.
        void logSuspectedZFightingPairs(void);

        // Diagnostic-only: catches area overlap between DIFFERENTLY-shaped coplanar
        // triangles (which the centroid-distance heuristic in logSuspectedZFightingPairs
        // can miss - e.g. a small triangle sitting entirely inside a larger coplanar one,
        // where the centroids don't coincide but the surfaces still genuinely z-fight).
        // Tagged "[COPLANAR-DEBUG]".
        void logSuspectedCoplanarOverlaps(void);

        // Diagnostic-only: dumps every single vertex position (and which triangle/buffer it
        // belongs to) from all three buffers after a rebuild, tagged "[VERTEXDUMP]" - for
        // hand-inspection when the automated z-fight/overlap heuristics come back clean but
        // the user still sees a viewing-angle-dependent flicker (the classic signature of
        // true z-fighting), to rule out anything the heuristics might be missing.
        void logAllVertexPositions(void);

        // Two submeshes only: SURFACE and GROUND. The junction buffers are no longer passed -
        // nothing ever wrote to the old JUNCTION buffer, so the third submesh was always
        // an empty dummy VAO. See the comment where submesh 2 used to be built.
        void createPlatformMeshInternal(const std::vector<float>& surfaceVerts, const std::vector<Ogre::uint32>& surfaceInds, size_t numSurfaceVerts, const std::vector<float>& groundVerts, const std::vector<Ogre::uint32>& groundInds,
            size_t numGroundVerts, const Ogre::Vector3& origin);

        void destroyPlatformMesh(void);

        void destroyPreviewMesh(void);

        void updatePreviewMesh(void);

        // Geometry generation helpers
        void generatePlatformSegment(const PlatformSegment& segment);

        void generateStraightPlatform(const std::vector<PlatformControlPoint>& points, bool skipFrontCap = false, bool skipBackCap = false);

        void generateCurvedPlatform(const std::vector<PlatformControlPoint>& points, Ogre::Real curvature, bool skipFrontCap = false, bool skipBackCap = false);

        // Spline interpolation for curves
        // Returns (x, height) - unlike ProceduralRoadComponent's Vector3 (x,z world-plane
        // position), platform's curve lives entirely in these two axes; there is no third
        // component worth carrying since depth is a uniform extrusion applied later, not
        // part of the path itself.
        Ogre::Vector2 evaluateCatmullRom(const std::vector<PlatformControlPoint>& points, Ogre::Real t);

        std::vector<Ogre::Vector2> generateCurvePoints(const std::vector<PlatformControlPoint>& controlPoints, int subdivisions);

        std::vector<PlatformControlPoint> subdivideWithHeightInterpolation(const std::vector<PlatformControlPoint>& points);

        std::vector<PlatformControlPoint> resamplePathUniformly(const std::vector<PlatformControlPoint>& densePath, Ogre::Real stepMeters);

        // Height smoothing for realistic gradients between connected segments
        void smoothHeightTransitions(std::vector<PlatformControlPoint>& points);

        void addPlatformQuad(const Ogre::Vector3& v0, const Ogre::Vector3& v1, const Ogre::Vector3& v2, const Ogre::Vector3& v3, const Ogre::Vector3& normal, Ogre::Real u0, Ogre::Real u1, Ogre::Real v0Val, Ogre::Real v1Val,
            PlatformMeshBuffer targetBuffer);

        // Same as addPlatformQuad, but every corner has its own uv (Keep Ground walls: u along the path, v down from the top).
        void addPlatformQuadUV(const Ogre::Vector3& v0, const Ogre::Vector3& v1, const Ogre::Vector3& v2, const Ogre::Vector3& v3, const Ogre::Vector3& normal, const Ogre::Vector2& uv0, const Ogre::Vector2& uv1, const Ogre::Vector2& uv2,
            const Ogre::Vector2& uv3, PlatformMeshBuffer targetBuffer);

        // Finds the world y of the level's bottom border for Keep Ground (see setKeepGround). Sets hasKeepGroundY.
        void updateKeepGroundY(void);

        Ogre::Vector3 snapToGridFunc(const Ogre::Vector3& position);

        PlatformStyle getPlatformStyleEnum(void) const;

        // Style-specific geometry generators
        /**
         * @brief Shared box-extrusion core all 5 style generators build on: top surface
         *        (SURFACE buffer) + bottom/front/back/end-caps (GROUND buffer). topBevel
         *        adds a 45-degree chamfer strip along the top front/back edges (used by
         *        Grass, for the rounded grass-over-dirt look); rimHeight adds a thin raised
         *        lip around the top perimeter instead (used by Metal). Both default to 0 for
         *        the plain sharp-edged box the remaining styles use - those styles rely on
         *        their assigned datablock texture for visual distinction rather than a
         *        structurally different mesh, same as most simple block-style platformers.
         */
        void generatePlatformBox(const std::vector<PlatformControlPoint>& points, Ogre::Real topBevel, Ogre::Real rimHeight, bool skipFrontCap = false, bool skipBackCap = false);

        void generateGrassPlatform(const std::vector<PlatformControlPoint>& points, bool skipFrontCap = false, bool skipBackCap = false);

        void generateWoodPlatform(const std::vector<PlatformControlPoint>& points, bool skipFrontCap = false, bool skipBackCap = false);

        void generateStonePlatform(const std::vector<PlatformControlPoint>& points, bool skipFrontCap = false, bool skipBackCap = false);

        void generateIcePlatform(const std::vector<PlatformControlPoint>& points, bool skipFrontCap = false, bool skipBackCap = false);

        void generateMetalPlatform(const std::vector<PlatformControlPoint>& points, bool skipFrontCap = false, bool skipBackCap = false);

        void generateJunctionPatch(const JunctionPoint& jp, const Ogre::Vector3& origin);

        /**
         * @brief Cross-network lookup - is there a SEPARATE ProceduralPlatformComponent
         *        GameObject whose path passes near worldPos? Mirrors
         *        ProceduralRoadComponent::findOtherRoadNearby exactly: raycasts along the
         *        fixed plane's normal (this component's depth axis) via otherPlatformQuery
         *        (ALL_CATEGORIES_ID) to find a candidate GameObject, then confirms/refines
         *        via that GameObject's PlatformComponentBase::getNearestPointOnPlatform.
         */
        PlatformComponentBase* findOtherPlatformNearby(const Ogre::Vector3& worldPos, Ogre::Real maxRadius, Ogre::Vector3& outSnapPoint) const;

        /**
         * @brief Absorbs otherPlatform's segments into this component (as new segments,
         *        transformed through this component's own platformFrame/platformOrigin),
         *        then deletes otherPlatform's GameObject. Mirrors
         *        ProceduralRoadComponent::mergeOtherRoadIntoThis exactly.
         */
        void mergeOtherPlatformIntoThis(ProceduralPlatformComponent* otherPlatform);

        bool detectSnapToOwnPlatform(const Ogre::Vector3& worldPos, Ogre::Real radius);

        void splitSegmentAtPoint(int segIdx, float t, const Ogre::Vector3& splitWorldPos);

        void scheduleSnapIndicatorUpdate(void);

        // ── Path persistence ─────────────────────────────────────────────────────────
        // Replaces the former "Platform_<id>.platformdata" side car file entirely. A level
        // with 30 platforms used to drop 30 binary files next to the scene; the path is now
        // just another property inside the scene XML.
        //
        // Only the AUTHORED PATH is serialised here - segments, control points and the
        // platform origin. The vertex/index buffers the old file also carried were a pure
        // load-time optimisation, and caching them turned out to cost more than it saved:
        // restoring geometry from cache skips the sweep, and the sweep is what produces the
        // surface frames grass and trees are scattered on. So the mesh is simply rebuilt
        // from the path on scene load, which is the one code path that is guaranteed to be
        // consistent with whatever the current attributes say.

        /**
         * @brief Serialises segments + origin into the base64 blob stored as the "Path Data"
         *        property. Returns an empty string when there is no path at all, in which
         *        case writeXML still writes the (empty) property so the property order
         *        init() walks stays stable.
         */
        Ogre::String serializePathData(void) const;

        /**
         * @brief Rebuilds platformSegments/platformOrigin from a "Path Data" blob. Does NOT
         *        touch any Ogre object - it is called from init(), long before postInit has
         *        run, so the actual mesh generation is deferred to handleSceneParsed.
         * @return True if the blob was decoded completely, false on any malformed input
         *         (in which case the segments are left cleared rather than half-filled).
         */
        bool deserializePathData(const Ogre::String& encodedData);

        /**
         * @brief One-way migration path for scenes written before "Path Data" existed:
         *        builds the file name the old build used, "Platform_<id>.platformdata".
         */
        Ogre::String getLegacyPlatformDataFilePath(void) const;

        /**
         * @brief Reads segments + origin out of a legacy .platformdata file. ONLY the path is
         *        taken - the cached vertex/index blocks at the end of the file are skipped
         *        without even being read, since the mesh is swept from the path anyway.
         *        Never writes and never deletes the file; the migration completes when the
         *        user saves the scene, which then contains the path as a "Path Data" property.
         * @return True if a file existed and its path could be read.
         */
        bool loadLegacyPlatformDataFile(void);

        /**
         * @brief Exports the platform mesh and converts the GameObject to use the static mesh file.
         *        This is a one-way operation - the procedural data will be removed.
         * @return True if conversion succeeded
         */
        bool convertToMeshApply(void);

        /**
         * @brief Exports the current platform mesh to a file.
         * @param[in] filename Full path to export location
         * @return True if export succeeded
         */
        bool exportMesh(const Ogre::String& filename);

        void handleMeshModifyMode(NOWA::EventDataPtr eventData);

        void handleGameObjectSelected(NOWA::EventDataPtr eventData);

        void handleComponentManuallyDeleted(NOWA::EventDataPtr eventData);

        /**
         * @brief Deferred load after all postInits have run.
         */
        void handleSceneParsed(NOWA::EventDataPtr eventData);

        void addInputListener(void);

        void removeInputListener(void);

        void updateModificationState(void);

    private:
        // In-memory blob format used ONLY by getPlatformData/setPlatformData (undo/redo).
        // It still carries the mesh buffers, which is fine and in fact wanted there: an undo
        // step is restored into a live component within the same session, so the cached
        // geometry is guaranteed to match, and restoring it is cheaper than a full sweep.
        // Nothing of this ever reaches a file any more.
        static const uint32_t PLATFORMDATA_MAGIC = 0x504C4154; // "PLAT" in hex
        // 2: the junction vertex/index arrays and their two header counts were removed.
        // Nothing ever wrote to that buffer, so the data was always empty - but the header
        // shrank from 49 to 41 bytes, which makes v1 buffers unreadable rather than merely
        // wasteful. They are rejected by the version check with a clear log line.
        static const uint32_t PLATFORMDATA_VERSION = 2;

        // On-disk (scene XML) format of the "Path Data" property. Deliberately a SEPARATE
        // version counter from PLATFORMDATA_VERSION above: the two formats have nothing in
        // common any more except the per-control-point layout, and tying them together would
        // mean an undo/redo change forces a scene format bump and vice versa.
        // 1: version, numSegments, then the segments.
        // 2: adds platformOrigin (3 floats) right after numSegments. Version 1 is still
        //    readable - its origin is reconstructed from the first control point, which is
        //    exactly where the origin is taken from when a path is first placed.
        static const uint32_t PATHDATA_VERSION = 2;

    private:
        Ogre::String name;

        // Attributes
        Variant* activated;
        Variant* platformDepth;
        Variant* platformHeight;
        Variant* keepGround;
        Variant* platformStyle;
        Variant* snapToGrid;
        Variant* gridSize;
        Variant* smoothingFactor;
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
        Variant* treeScaleVariation;
        Variant* streamDistance;
        Variant* treeGapsX;
        // Parsed 'Tree Gaps X': pairs of world x (min, max).
        std::vector<std::pair<Ogre::Real, Ogre::Real>> treeGapRanges;
        Variant* curveSubdivisions;
        Variant* surfaceDatablock;
        Variant* groundDatablock;
        Variant* surfaceUVTiling;
        Variant* groundUVTiling;
        Variant* editMode;
        Variant* convertToMesh;

        // Platform segments
        std::vector<PlatformSegment> platformSegments;
        PlatformSegment currentSegment;
        BuildState buildState;
        bool isEditorMeshModifyMode;
        bool isSelected;

        // Mesh data - separated for surface (top) and ground (body/sides/bottom)
        std::vector<float> surfaceVertices;
        std::vector<Ogre::uint32> surfaceIndices;
        Ogre::uint32 currentSurfaceVertexIndex;

        std::vector<float> groundVertices;
        std::vector<Ogre::uint32> groundIndices;
        Ogre::uint32 currentGroundVertexIndex;

        // Ogre objects
        Ogre::MeshPtr platformMesh;
        Ogre::Item* platformItem;
        Ogre::MeshPtr previewMesh;
        Ogre::Item* previewItem;
        Ogre::SceneNode* previewNode;

        // ── Procedural swaying grass ─────────────────────────────────────────────────
        // Cross-quad blades generated on the CPU and scattered over the platform's walkable
        // surface, adapted from ProceduralFoliageVolumeComponent::createGrassItems. Two
        // things differ from that component and both matter:
        //
        //   - Orientation. Foliage builds every blade around world Y. A platform surface can
        //     face any direction (that is the whole point of the mitered extrusion), so a
        //     blade is built in the SURFACE's own frame instead: up = the per-point mitered
        //     normal, tangent = path direction, binormal = depth axis. Grass on a ramp leans
        //     with the ramp and grass inside a loop points inward, for free.
        //   - Ownership. Foliage cells hang off the static root node in world space. These
        //     hang off the GameObject's own node in mesh-local space, so grass travels with
        //     the platform when it is moved or reoriented in the editor.
        //
        // Nothing here is serialized: the blades are a pure function of the path (already
        // stored as control points) plus the attributes above, so they are regenerated
        // rather than saved.
        struct PlatformSurfaceFrame
        {
            Ogre::Vector3 position;       // Surface point, mesh-local
            Ogre::Vector3 normal;         // Outward surface normal, mesh-local (blade "up")
            Ogre::Vector3 tangent;        // Along the path, mesh-local
            Ogre::Real spanAlong = 0.0f;  // Length of surface this frame represents, along the path
            Ogre::Real spanAcross = 0.0f; // Width of surface across the depth axis
        };

        std::vector<PlatformSurfaceFrame> surfaceFrames;
        std::vector<Ogre::Item*> grassItems;
        std::vector<Ogre::SceneNode*> grassNodes;
        // Parallel to grassItems: the 10 m cell (along the path) each grass Item belongs to. Render thread only.
        std::vector<int> grassCellKeys;

        // No WindComponent pointer is kept here, deliberately. Your own note in
        // ProceduralFoliageVolumeComponent::createGrassItems says it: the Wind HLMS datablock
        // is searched first regardless of whether a WindComponent exists, and the component's
        // presence only determines whether the sway animation actually runs. So the blades
        // need the datablock, not the component - and not depending on it keeps this file
        // free of an include it would otherwise need only to write a log line.

        void collectSurfaceFrames(const std::vector<PlatformControlPoint>& points, const std::vector<Ogre::Vector2>& topPoints, const std::vector<Ogre::Vector2>& downDirs, Ogre::Real depth);

        // RENDER THREAD: builds one grass Item per given cell (frames are copies, see buildStreamCells).
        void createGrassCells(const std::map<int, std::vector<PlatformSurfaceFrame>>& cells);

        // RENDER THREAD: destroys the grass Items of the given cells.
        void destroyGrassCells(const std::vector<int>& cellKeys);

        void destroyGrassItems(void);

        void regenerateGrass(void);

        // ── Trees ────────────────────────────────────────────────────────────────────────
        // Trees are placed on the same surface frames the grass uses, but they are NOT
        // procedurally generated geometry: an authored tree mesh is loaded and rewritten once,
        // then instanced. The rewrite is what makes the leaves sway - see
        // prepareSwayingTreeMesh - and it mirrors what ProceduralFoliageVolumeComponent does
        // with useProceduralTree, deliberately using the same vertex encoding and the same
        // "<name>Swaying" datablock convention so both feed the identical HlmsWind shader path.
        //
        // Unlike the foliage component, instances are NOT merged into cell meshes. A platform
        // carries tens of trees, not thousands, so one Item per tree is simpler, keeps each
        // tree individually cullable, and avoids duplicating the entire merge machinery.
        std::vector<Ogre::Item*> treeItems;
        std::vector<Ogre::SceneNode*> treeNodes;
        // Parallel to treeItems: the 10 m cell each tree belongs to. Render thread only.
        std::vector<int> treeCellKeys;
        // One prepared (swaying) mesh per entry of the Tree Mesh list ("a.mesh;b.mesh"). An empty name = that source could not be prepared.
        std::vector<Ogre::String> preparedTreeMeshNames;

        // ── Streaming (Stream Distance) ────────────────────────────────────────────────
        // The logic thread decides which 10 m cells must exist and hands COPIES of their data to an asynchronous render command,
        // so the render thread never reads surfaceFrames while the logic thread may rebuild them.
        struct TreePlacement
        {
            Ogre::Vector3 position; // Mesh-local
            Ogre::Real yaw = 0.0f;  // Radians about Y
            Ogre::Real scale = 1.0f;
            size_t meshIndex = 0u; // Index into the Tree Mesh list
            size_t treeIndex = 0u; // Stable index, used for the Item name
        };

        struct CellBounds
        {
            Ogre::Vector2 minimum; // Mesh-local x/y
            Ogre::Vector2 maximum;
        };

        // Logic thread data, rebuilt by buildStreamCells
        std::map<int, std::vector<PlatformSurfaceFrame>> grassCellFrames;
        std::map<int, std::vector<TreePlacement>> treePlacements;
        std::map<int, CellBounds> cellBounds;
        // Logic thread bookkeeping of what has been handed to the render thread
        std::set<int> grassLoadedKeys;
        std::set<int> treeLoadedKeys;
        Ogre::Real streamTimer;
        bool streamingActive;

        std::vector<Ogre::String> getTreeMeshNames(void) const;

        void buildStreamCells(void);

        bool isStreaming(void) const;

        void collectWantedCells(std::set<int>& outWanted, Ogre::Real extraDistance) const;

        void updateStreaming(Ogre::Real dt);

        bool isLeavesSubMesh(Ogre::HlmsDatablock* datablock) const;

        void clusterLeafVerticesIntoBranches(const std::vector<Ogre::Vector3>& positions, int clusterCount, std::vector<int>& outBranchIds) const;

        Ogre::HlmsDatablock* resolveSwayingLeavesDatablock(Ogre::HlmsDatablock* originalDatablock) const;

        bool prepareSwayingTreeMesh(const Ogre::String& sourceMeshName, const Ogre::String& targetMeshName);

        bool prepareSwayingTreeMeshes(void);

        // RENDER THREAD: creates the trees of the given cells.
        void createTreeCells(const std::map<int, std::vector<TreePlacement>>& cells);

        // RENDER THREAD: destroys the trees of the given cells (prepared meshes stay).
        void destroyTreeCells(const std::vector<int>& cellKeys);

        // RENDER THREAD: destroys all trees and the prepared meshes.
        void destroyTreeItems(void);

        void regenerateTrees(void);

        // Fills treeGapRanges from the 'Tree Gaps X' string.
        void parseTreeGapsX(void);

        // Input state
        // NOTE isShiftPressed is a misnomer kept for compatibility: it is the AUTO-CHAIN
        // flag, initialised true and force-set by the E-extend handler and confirmPlatform,
        // so it does not reliably reflect the physical key. isShiftKeyDown does - it is
        // touched only by keyPressed/keyReleased - and is what the Z depth nudge uses to pick
        // a direction.
        bool isShiftPressed;
        bool isShiftKeyDown;
        bool isCtrlPressed;
        // Class name of the component currently holding editing on this GameObject, learned
        // from claiming EventDataEditorMode events. Empty means nobody has claimed - see
        // isEditFocusOwner for why that has to mean "allowed", not "denied".
        Ogre::String editFocusOwner;
        Ogre::Vector3 lastValidPosition;

        // For continuous platform building
        Ogre::Vector3 platformOrigin;
        bool hasPlatformOrigin;

        // Mirrors ProceduralRoadComponent's roadFrame/roadOrigin pair exactly, so
        // local<->world conversion (getPlatformConnectionPoint, getNearestPointOnPlatform,
        // mergeOtherPlatformIntoThis, ...) is the same rotate-by-frame pattern throughout
        // the file. Unlike roadFrame (derived from a terrain-hit normal / planet surface),
        // platformFrame is simply read from the GameObject's own node orientation once in
        // postInit() - there is no bootstrapping wait for a first click, since "fixed
        // -Z-axis" means the depth layer is already decided by where the (empty) GameObject
        // was placed before this component was added.
        Ogre::Quaternion platformFrame;
        // Keep Ground: world y of the level's bottom border, valid when hasKeepGroundY (see updateKeepGroundY).
        Ogre::Real keepGroundWorldY;
        bool hasKeepGroundY;
        // World-space point the fixed depth plane passes through - the GameObject's own
        // world position at postInit time. Combined with platformFrame * Ogre::Vector3::UNIT_Z
        // (the plane's normal) this fully defines the plane raycastFixedPlane() intersects.
        Ogre::Vector3 platformPlaneAnchor;

        // Separate RaySceneQuery, ALL_CATEGORIES_ID, so it can see ANY other GameObject's
        // platform item regardless of category - used only by findOtherPlatformNearby().
        // Mirrors ProceduralRoadComponent's otherRoadQuery exactly.
        Ogre::RaySceneQuery* otherPlatformQuery;
        bool pendingCrossNetworkSnap;
        ProceduralPlatformComponent* pendingMergeOtherPlatform;

        // Cached data for save/load
        std::vector<float> cachedSurfaceVertices;
        std::vector<Ogre::uint32> cachedSurfaceIndices;
        size_t cachedNumSurfaceVertices;

        std::vector<float> cachedGroundVertices;
        std::vector<Ogre::uint32> cachedGroundIndices;
        size_t cachedNumGroundVertices;

        Ogre::Vector3 cachedPlatformOrigin;
        bool originPositionSet;

        bool hasLoadedPlatformEndpoint;
        Ogre::Vector3 loadedPlatformEndpoint;
        Ogre::Real loadedPlatformEndpointHeight;

        // Segment selection state
        int selectedSegmentIndex; // -1 = nothing selected

        Ogre::SceneNode* segOverlayNode;
        Ogre::ManualObject* segOverlayObject;
        bool isExtendingFromSegment;

        // Own-network endpoint snapping (see item: "snapping system/overlay like in roads")
        bool isSnapToOwnPlatform;
        Ogre::Vector3 snapToPlatformPoint;
        int snapToPlatformSegmentIdx;
        Ogre::Real snapRadius; // = platformDepth * 1.5f, set in postInit

        bool bBatchMode;
        bool platformLoadedFromScene;

        // Set by init() when the scene's property block has NO "Path Data" property at all,
        // which can only mean the scene was written by a build that still used the
        // "Platform_<id>.platformdata" side car file. handleSceneParsed then makes one
        // attempt to read that file. An EMPTY Path Data property does not set this: that is
        // a platform saved by the current build which genuinely has no path, and reviving it
        // from a stale leftover file would be wrong.
        bool legacyPathDataMigrationPending;

        // Set by clone() when it copied a non-empty path. postInit() does the single rebuild
        // and clears it again. A clone cannot use either of the other two build triggers:
        // init() never runs for it (there is no XML to read) and EventDataSceneParsed has
        // long since fired by the time the user presses the clone key.
        bool platformClonedNeedsRebuild;
        bool isCloning;

        PhysicsArtifactComponent* physicsArtifactComponent;
    };

} // namespace NOWA

#endif // PROCEDURAL_PLATFORM_COMPONENT_H