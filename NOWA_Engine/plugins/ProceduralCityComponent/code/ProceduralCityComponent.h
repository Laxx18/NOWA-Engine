/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef PROCEDURAL_CITY_COMPONENT_H
#define PROCEDURAL_CITY_COMPONENT_H

#include "CityFaceExtractor.h"
#include "CityLotSubdivider.h"
#include "CityRoadGraph.h"
#include "CityTensorField.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"
#include "utilities/XMLConverter.h"

#include <OISKeyboard.h>
#include <OISMouse.h>

#include "OgreIdString.h"
#include "OgreItem.h"
#include "OgreMesh2.h"
#include "OgreQuaternion.h"
#include "OgreSceneNode.h"
#include "OgreVector2.h"
#include "OgreVector3.h"
#include "OgreVector4.h"

#include "OgreAbiUtils.h"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace OgreNewt
{
    class Body;
}

namespace NOWA
{
    class PhysicsArtifactComponent;
    class ProceduralRoadComponent;
    class PlanetTerraComponent;

    /**
     * @brief Procedural city generator.
     *
     * Fully self-contained: generates road strips, courtyard walls, and multi-
     * storey buildings all from its own internal geometry code.  No external
     * ProceduralRoadComponent or ProceduralWallComponent needs to exist before
     * this component is used.
     *
     * --- External road connection (v1 feature) --------------------------------
     *
     * An optional ProceduralRoadComponent may be referenced by @p roadComponentId
     * to connect a hand-drawn road (e.g. a highway through the forest) to the
     * city grid.  When set, ONE connecting road segment is added to that external
     * road component via addRoadSegment() at generation time, running from the
     * road's chosen endpoint (controlled by @p roadConnectionAtStart) to the
     * nearest city grid boundary intersection.  The external road component owns
     * that segment; the city component owns everything inside the grid.
     *
     * ProceduralRoadComponent needs two public getters added for this to compile:
     *
     *   Ogre::Vector3 getRoadConnectionPoint(bool atStart) const;
     *     // atStart=true  -> roadOrigin (first click, first control point)
     *     // atStart=false -> loadedRoadEndpoint (last control point, last segment)
     *
     *   Ogre::Vector3 getRoadApproachDirection(bool atStart) const;
     *     // Direction pointing AWAY from the city at the chosen endpoint so the
     *     // city can find the boundary entry nearest to the road.
     *
     * These getters expose already-existing private members (roadOrigin,
     * loadedRoadEndpoint, and the first/last segment control points) — no new
     * data, just access.
     *
     * --- Geometry ------------------------------------------------------------
     *
     * Internal road strips: 4 quads per road segment (left curb, left lane,
     * right lane, right curb).  Intersections: one flat square quad.
     * Courtyard walls: solid box strips matching ProceduralWallComponent's
     * generateSolidWall() geometry but produced inline, no external component.
     * Buildings: box extrusion for walls (4 side faces + parapet cap), roof
     * (flat / gabled / hip), window grid (separate glass submesh per face),
     * ground-level trim strip (doors / storefronts).
     *
     * --- Normal convention (CRITICAL — read before touching pushQuad) ---------
     *
     * ALL quads are passed to pushQuad() with vertices in CCW winding order
     * as seen from OUTSIDE (the side the normal points toward).  The normal is
     * ALWAYS passed as an EXPLICIT parameter — it is NEVER computed from a cross
     * product inside pushQuad() itself.  Every call site knows exactly which
     * direction the face points.
     *
     * Per-face normals for a building whose long axis runs along +Z (wallDir):
     *
     *   right = wallDir.crossProduct(Ogre::Vector3::UNIT_Y)  // always this order
     *
     *   front face   normal = -right        (faces street, -X side)
     *   back  face   normal = +right        (faces courtyard, +X side)
     *   left  face   normal = -wallDir      (faces -Z)
     *   right face   normal = +wallDir      (faces +Z)
     *   flat roof    normal = UNIT_Y
     *   gable slopes normal = computed once per slope as
     *                         Ogre::Vector3(0, roofPitch, ±1).normalisedCopy()
     *
     * The cross product direction wallDir.crossProduct(UNIT_Y) is chosen to
     * match ProceduralWallComponent::generateSolidWall() exactly — it uses
     * dir.crossProduct(UNIT_Y) for its perpendicular.  Never swap the operands.
     *
     * --- Caching (ProceduralFoliageVolumeComponent pattern) ------------------
     *
     * A 64-bit checksum of all generation parameters is embedded in the
     * .citydata header.  On scene load, if the stored checksum matches
     * computeChecksum(), the cache is used (fast: geometry regenerated from
     * saved BuildingInstance placement data, no terrain queries).  If it
     * mismatches (any parameter changed), the city is fully regenerated and a
     * fresh cache is written.
     *
     * Cache file NOT deleted on onRemoveComponent() — that fires on every clean
     * scene teardown, not only on explicit deletion.  The cache is deleted only
     * on the explicit "Clear" button and at the start of generateCity().
     */

    // =========================================================================
    // Data structures
    // =========================================================================

    /**
     * @brief One placed building — the unit stored in the .citydata cache.
     *        Geometry is regenerated from this on load (cheap math, no GPU
     *        round-trips), so the file stores placement only, not baked vertices.
     */
    struct BuildingInstance
    {
        Ogre::Vector3 position;           ///< World-space lot centre (XYZ)
        Ogre::Quaternion orientation;     ///< Yaw only (random per lot, seeded)
        Ogre::Vector3 footprint;          ///< X=width (local), Y=wallHeight, Z=depth (local)
        unsigned int archetypeIdx;        ///< Which district produced this building
        unsigned int variantSeed;         ///< Per-building RNG seed for datablock selection
        unsigned int roofType;            ///< 0 = flat, 1 = gabled, 2 = hip
        float roofPitch;                  ///< Normalized pitch [0..1] (0=gentle, 1=steep)
        float groundHeight;               ///< World Y of the lot's ground surface
        float lotHalfRight;               ///< Half-width of the lot in the building's 'right' direction
                                          ///  (used by garage generation to avoid extending into the road)
        Ogre::Real extraSinkDepth = 0.0f; /// < user-adjustable extra sink, meters
        mutable bool hasFrontTerrainCache = false;
        mutable Ogre::Real cachedFrontTerrainY = 0.0f;
        /// Planet layout: the building stands on its highest footprint corner (foundationLift above groundHeight) and a foundation
        /// reaches down to the lowest corner (foundationDepth below the lifted base). Measured once per building, see computePlanetFoundation.
        mutable bool hasFoundationCache = false;
        mutable Ogre::Real foundationLift = 0.0f;
        mutable Ogre::Real foundationDepth = 0.0f;
    };

    /**
     * @brief One material-slot batch.  All BuildingInstances in this batch share
     *        the same material slot (wall=0, roof=1, window=2, trim=3).
     *        On the render thread, raw vertex data is split into 10m spatial
     *        cells and each cell becomes one BT_IMMUTABLE SCENE_STATIC Item —
     *        same cell-merge strategy as ProceduralFoliageVolumeComponent.
     */
    struct CityBatch
    {
        unsigned int materialSlot; ///< 0=wall 1=roof 2=window 3=trim
        size_t districtIdx;
        std::vector<BuildingInstance> instances;

        // Accumulated on the logic thread (8 floats/vertex: pos.xyz+normal.xyz+uv.xy)
        std::vector<float> rawVertices;
        std::vector<Ogre::uint32> rawIndices;
        size_t numVertices;

        // Render-thread results: one Item+Node per 10m cell
        std::vector<Ogre::Item*> items;
        std::vector<Ogre::SceneNode*> nodes;

        CityBatch() : materialSlot(0), districtIdx(0), numVertices(0)
        {
        }
    };

    // =========================================================================
    // Component
    // =========================================================================

    class EXPORTED ProceduralCityComponent : public GameObjectComponent, public Ogre::Plugin, public OIS::KeyListener, public OIS::MouseListener
    {
    public:
        typedef boost::shared_ptr<ProceduralCityComponent> ProceduralCityComponentPtr;

        // ---- Plugin lifecycle -----------------------------------------------

        void install(const Ogre::NameValuePairList* options) override;
        void initialise() override;
        void shutdown() override;
        void uninstall() override;
        void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;
        const Ogre::String& getName() const override;

        // ---- Component lifecycle ------------------------------------------

        ProceduralCityComponent();

        virtual ~ProceduralCityComponent();

        GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        bool init(rapidxml::xml_node<>*& propertyElement) override;

        bool postInit(void) override;

        bool connect(void) override;

        bool disconnect(void) override;

        bool onCloned(void) override;

        void onAddComponent(void) override;

        void onRemoveComponent(void) override;

        /**
         * @see GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        virtual void onOtherComponentRemoved(unsigned int index) override;

        virtual void onOtherComponentAdded(unsigned int index) override;

        virtual void update(Ogre::Real dt, bool notSimulating) override;

        virtual void actualizeValue(Variant* attribute) override;

        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see GameObjectComponent::isProcedural
         */
        virtual bool isProcedural(void) const override
        {
            return true;
        }

        bool executeAction(const Ogre::String& actionId, NOWA::Variant* attribute) override;

        // ---- Static identifiers --------------------------------------------

        /**
         * @see GameObjectComponent::getStaticClassId
         */
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("ProceduralCityComponent");
        }

        /**
         * @see GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "ProceduralCityComponent";
        }

        /**
         * @see GameObjectComponent::canStaticAddComponent
         */
        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @see GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Procedural city generator. Fully self-contained: generates road strips, "
                   "courtyard walls, and buildings from internal geometry code — no external "
                   "road or wall components required. Optionally connects to an existing "
                   "ProceduralRoadComponent (e.g. a highway) via RoadComponentId. "
                   "Press 'Generate Now' to build or rebuild the city at the current "
                   "GameObject position. Results are cached to .citydata; cache is "
                   "auto-invalidated when any parameter changes. "
                   "In Segment edit mode, select a building and press 'T' to toggle "
                   "sink-adjust mode, then use Up/Down arrows to nudge it deeper into or "
                   "out of the terrain ('T' or Escape exits sink-adjust mode). "
                   "Press 'X' with a building selected to delete it.";
        }

        static std::optional<NOWA::GameObjectTypeDescriptor> getStaticTypeDescriptor();

        // ---- Attribute name accessors --------------------------------------
    public:
        static Ogre::String AttrCityBounds(void)
        {
            return "City Bounds";
        }
        static Ogre::String AttrMasterSeed(void)
        {
            return "Master Seed";
        }
        static Ogre::String AttrBlockSize(void)
        {
            return "Block Size";
        }
        // Roads (internal geometry)
        static Ogre::String AttrRoadWidth(void)
        {
            return "Road Width";
        }
        static Ogre::String AttrRoadVariance(void)
        {
            return "Road Variance";
        }
        static Ogre::String AttrSidewalkWidth(void)
        {
            return "Sidewalk Width";
        }
        static Ogre::String AttrCurbHeight(void)
        {
            return "Curb Height";
        }
        static Ogre::String AttrGenerateRoads(void)
        {
            return "Generate Roads";
        }
        static Ogre::String AttrRoadDatablock(void)
        {
            return "Road Datablock";
        }
        static Ogre::String AttrCurbDatablock(void)
        {
            return "Curb Datablock";
        }
        // Courtyard walls (internal geometry)
        // Wall feature removed — see changelog
        // Door (global, shared by all buildings)
        static Ogre::String AttrDoorDatablock(void)
        {
            return "Door Datablock";
        }
        static Ogre::String AttrGarageDatablock(void)
        {
            return "Garage Datablock";
        }
        static Ogre::String AttrGenerateGarage(void)
        {
            return "Generate Garage";
        }
        /// When enabled, each building is tilted so its local Y aligns with
        /// the planet surface normal — makes buildings "stand up" on a sphere.
        static Ogre::String AttrGradientAlignment(void)
        {
            return "Gradient Alignment";
        }
        static Ogre::String AttrBuildingCollision(void)
        {
            return "Building Collision";
        }
        static Ogre::String AttrCoverageAngle(void)
        {
            return "Coverage Angle";
        }
        static Ogre::String AttrBuildLayerMask(void)
        {
            return "Build Layer Mask";
        }
        static Ogre::String AttrMaxBuildSlope(void)
        {
            return "Max Build Slope";
        }
        static Ogre::String AttrMaxRoadSlope(void)
        {
            return "Max Road Slope";
        }
        static Ogre::String AttrAvoidWater(void)
        {
            return "Avoid Water";
        }
        static Ogre::String AttrTileSize(void)
        {
            return "Tile Size";
        }
        static Ogre::String AttrLod0Distance(void)
        {
            return "Lod0 Distance";
        }
        static Ogre::String AttrLod1Distance(void)
        {
            return "Lod1 Distance";
        }
        static Ogre::String AttrTilesPerFrame(void)
        {
            return "Tiles Per Frame";
        }
        static Ogre::String AttrMaxVisibleDistance(void)
        {
            return "Max Visible Distance";
        }
        static Ogre::String AttrRoadStyle(void)
        {
            return "Road Style";
        }
        static Ogre::String AttrFlattenTerrain(void)
        {
            return "Flatten Terrain";
        }
        static Ogre::String AttrFlattenFalloff(void)
        {
            return "Flatten Falloff";
        }
        static Ogre::String AttrCollisionDistance(void)
        {
            return "Collision Distance";
        }
        /// World-space XYZ of the planet centre.  Used for gradient alignment.
        /// Default (0,0,0) = flat world (no tilt).  Set to planet centre if on a planet.
        // External road connection (optional)
        static Ogre::String AttrRoadComponentId(void)
        {
            return "Road GameObject Id";
        }
        static Ogre::String AttrRoadConnectionAtStart(void)
        {
            return "Road Connection At Start";
        }
        // Districts
        static Ogre::String AttrDistrictCount(void)
        {
            return "District Count";
        }
        // Action buttons
        static Ogre::String AttrGenerate(void)
        {
            return "Generate";
        }
        static Ogre::String AttrClear(void)
        {
            return "Clear";
        }
        /// Regenerate ONLY buildings — roads stay as the designer left them.
        static Ogre::String AttrGenerateBuildings(void)
        {
            return "Generate Buildings";
        }
        /// Edit mode: "Object" = normal, "Segment" = click-select buildings, X=delete.
        static Ogre::String AttrEditMode(void)
        {
            return "Edit Mode";
        }

        // Per-district names (index appended at runtime, e.g. "DistrictName0")
        static Ogre::String AttrDistrictName(void)
        {
            return "District Name";
        }
        static Ogre::String AttrDistrictType(void)
        {
            return "District Type";
        }
        static Ogre::String AttrDistrictMinHeight(void)
        {
            return "DistrictMinHeight";
        }
        static Ogre::String AttrDistrictMaxHeight(void)
        {
            return "District Max Height";
        }
        static Ogre::String AttrDistrictMinFootprint(void)
        {
            return "District Min Footprint";
        }
        static Ogre::String AttrDistrictMaxFootprint(void)
        {
            return "District Max Footprint";
        }
        static Ogre::String AttrDistrictDensity(void)
        {
            return "District Density";
        }
        static Ogre::String AttrDistrictCourtyardProb(void)
        {
            return "DistrictCourtyardProb";
        }
        static Ogre::String AttrDistrictFaceDatablock(void)
        {
            return "District Face Datablock";
        }
        static Ogre::String AttrDistrictRoofDatablock(void)
        {
            return "District Roof Datablock";
        }
        static Ogre::String AttrDistrictWindowDatablock(void)
        {
            return "District Window Datablock";
        }
        static Ogre::String AttrDistrictTrimDatablock(void)
        {
            return "District Trim Datablock";
        }

        // ---- Action IDs ---------------------------------------------------

        static Ogre::String ActionGenerate(void)
        {
            return "ProceduralCityComponent.Generate";
        }
        static Ogre::String ActionClear(void)
        {
            return "ProceduralCityComponent.Clear";
        }
        static Ogre::String ActionGenerateBuildings(void)
        {
            return "ProceduralCityComponent.GenerateBuildings";
        }

    public:
        // ---- Global parameters --------------------------------------------

        /**
         * @brief World-space XZ footprint (minX, minZ, maxX, maxZ).
         *        Same Vector4 convention as ProceduralFoliageVolumeComponent::
         *        volumeBounds.  The city's centre is implicitly
         *        ((minX+maxX)*0.5, 0, (minZ+maxZ)*0.5); the gameObject node
         *        is placed there by the designer.
         */
        void setCityBounds(const Ogre::Vector4& bounds);
        Ogre::Vector4 getCityBounds(void) const;

        /**
         * @brief Master RNG seed.  Same seed + same parameters = identical city.
         */
        void setMasterSeed(unsigned int seed);
        unsigned int getMasterSeed(void) const;

        /**
         * @brief Road-centre-to-road-centre distance (block pitch) in meters.
         *        Controls how many blocks fit inside cityBounds.  Typical: 30-80m.
         */
        void setBlockSize(Ogre::Real size);
        Ogre::Real getBlockSize(void) const;

        // ---- Internal road geometry ----------------------------------------

        /**
         * @brief Width of the drivable road surface in meters (per direction).
         *        Default 4m. Also propagated to the external road component's
         *        connecting segment (if roadComponentId is set) via setRoadWidth().
         */
        void setRoadWidth(Ogre::Real width);
        Ogre::Real getRoadWidth(void) const;

        /**
         * @brief Setback between road edge and building face in meters.
         *        Buildings are inset by this amount from each block edge.
         */
        void setSidewalkWidth(Ogre::Real width);
        Ogre::Real getSidewalkWidth(void) const;

        /**
         * @brief Height of the kerb strip in meters (0 = flat, no kerb).
         */
        void setCurbHeight(Ogre::Real height);
        Ogre::Real getCurbHeight(void) const;

        /**
         * @brief Whether to generate internal road-strip geometry.
         *        If false, only buildings (and optional courtyard walls) are created.
         */
        void setGenerateRoads(bool generate);
        bool getGenerateRoads(void) const;

        /**
         * @brief Planet mode (Gradient Alignment on and a PlanetTerraComponent found): angle in degrees around the city node direction that the
         *        city covers on the sphere. 180 = the whole globe. 0 = the old flat grid on the tangent plane with City Bounds.
         */
        void setCoverageAngle(Ogre::Real coverageAngle);
        Ogre::Real getCoverageAngle(void) const;

        /**
         * @brief Planet mode: build rule per blend layer (x = R earth, y = G grass, z = B sand, w = A rock).
         *        Value > 0: at least this weight of the layer is needed. Value < 0: at most 1 + value of the layer is allowed (-1 = forbidden).
         *        0 = the layer does not matter.
         */
        void setBuildLayerMask(const Ogre::Vector4& buildLayerMask);
        Ogre::Vector4 getBuildLayerMask(void) const;

        /**
         * @brief Planet mode: no building on ground steeper than this (degrees).
         */
        void setMaxBuildSlope(Ogre::Real maxBuildSlope);
        Ogre::Real getMaxBuildSlope(void) const;

        /**
         * @brief Planet mode: streets are interrupted where the ground is steeper than this (degrees).
         */
        void setMaxRoadSlope(Ogre::Real maxRoadSlope);
        Ogre::Real getMaxRoadSlope(void) const;

        /**
         * @brief Planet mode: no buildings and no streets below the sea level of an activated PlanetOceanComponent.
         */
        void setAvoidWater(bool avoidWater);
        bool getAvoidWater(void) const;

        /**
         * @brief Planet mode: edge length of one streamed city tile in metres. Each tile has its own node under the planet node.
         */
        void setTileSize(Ogre::Real tileSize);
        Ogre::Real getTileSize(void) const;

        /**
         * @brief Planet mode: tiles closer than this (metres) are shown in full detail (windows, doors, garages, sidewalks) and cast shadows.
         */
        void setLod0Distance(Ogre::Real lod0Distance);
        Ogre::Real getLod0Distance(void) const;

        /**
         * @brief Planet mode: tiles closer than this (metres) are shown as boxes with roofs and streets, farther ones up to the horizon as plain boxes.
         */
        void setLod1Distance(Ogre::Real lod1Distance);
        Ogre::Real getLod1Distance(void) const;

        /**
         * @brief Planet mode: at most this many tiles are built per frame (the nearest first).
         */
        void setTilesPerFrame(unsigned int tilesPerFrame);
        unsigned int getTilesPerFrame(void) const;

        /**
         * @brief Planet mode: tiles farther from the camera than this (metres) are removed, so the city disappears when flying away
         *        from the planet and streams in again on approach. 0 = only the planet horizon limits the city.
         */
        void setMaxVisibleDistance(Ogre::Real maxVisibleDistance);
        Ogre::Real getMaxVisibleDistance(void) const;

        /**
         * @brief Planet mode street cross-section: Urban (road, kerbs, sidewalks), Boulevard (two carriageways with a raised median,
         *        wider sidewalks), Rural (no kerbs, flat shoulders at road level). Changes the layout: press Generate Now afterwards.
         */
        void setRoadStyle(const Ogre::String& roadStyle);
        Ogre::String getRoadStyle(void) const;

        /**
         * @brief Planet mode: levels the planet LOD terrain under streets, plazas and buildings to the editor surface the city was built on
         *        (no detail noise, no craters there), so the terrain never covers streets in the game. Takes effect immediately.
         */
        void setFlattenTerrain(bool flattenTerrain);
        bool getFlattenTerrain(void) const;

        /**
         * @brief Metres beyond the city areas over which the levelled ground blends back into the natural terrain.
         */
        void setFlattenFalloff(Ogre::Real flattenFalloff);
        Ogre::Real getFlattenFalloff(void) const;

        /**
         * @brief Planet mode, while the game runs: tiles closer to the camera than this (metres) get a static collision of their buildings
         *        (box + roof) and streets. Built while the planet stands still (landed), removed when it moves. 0 = no collision.
         *        Needs Building Collision.
         */
        void setCollisionDistance(Ogre::Real collisionDistance);
        Ogre::Real getCollisionDistance(void) const;

        /**
         * @brief Planet mode: open street ends of the city (dead ends, mostly at the city border) where a road to another city can dock.
         *        first = world position on the ground, second = world direction pointing away from the city street. Follows the planet transform.
         */
        std::vector<std::pair<Ogre::Vector3, Ogre::Vector3>> getPlanetDockPoints(void) const;

        /**
         * @brief PBS datablock for the road surface (asphalt / cobble / gravel).
         *        Placeholder default: "city_road_01"
         */
        void setRoadDatablock(const Ogre::String& name);
        Ogre::String getRoadDatablock(void) const;

        /**
         * @brief PBS datablock for the kerb / curb strip.
         *        Placeholder default: "city_curb_01"
         */
        void setCurbDatablock(const Ogre::String& name);
        Ogre::String getCurbDatablock(void) const;

        // ---- Internal courtyard wall geometry ------------------------------

        /**
         * @brief Whether to generate solid courtyard walls around block perimeters.
         *        Uses the same geometry as ProceduralWallComponent::generateSolidWall()
         *        but produced inline — no external wall component needed.
         */

        /**
         * @brief Height of the courtyard perimeter wall in meters.  Default 2m.
         */

        /**
         * @brief PBS datablock for the courtyard wall surface.
         *        Placeholder default: "city_courtyard_wall_01"
         */

        /**
         * @brief PBS datablock for house doors — one inset quad per building on
         *        the front face, centred in the trim band at ground level.
         *        Shared by all buildings in the city (global, not per-district).
         *        Placeholder default: "city_door_01"
         */
        void setDoorDatablock(const Ogre::String& name);
        Ogre::String getDoorDatablock(void) const;

        /**
         * @brief PBS datablock for garage doors. ~30 % of Residential buildings get
         *        an attached garage box on their right face.  Placeholder: "city_garage_01".
         */
        void setGarageDatablock(const Ogre::String& name);
        Ogre::String getGarageDatablock(void) const;

        // ---- External road connection (optional) ---------------------------

        /**
         * @brief GameObject ID carrying the ProceduralRoadComponent this city
         *        should connect to.  0 = no external road connection.
         *
         *        When non-zero, generateCity() locates the road component,
         *        determines its connection endpoint (see roadConnectionAtStart),
         *        finds the nearest city grid boundary intersection, and calls
         *        ProceduralRoadComponent::addRoadSegment(roadEndpoint,
         *        cityBoundaryEntry) once.  The external road component owns
         *        that segment; the city owns everything inside the grid.
         *
         *        Requires ProceduralRoadComponent to expose two new getters
         *        (no new data — just public access to existing private members):
         *
         *          Ogre::Vector3 getRoadConnectionPoint(bool atStart) const;
         *            // true  -> roadOrigin + roadOrigin.y height (first segment start)
         *            // false -> loadedRoadEndpoint + loadedRoadEndpointHeight (last end)
         *
         *          Ogre::Vector3 getRoadApproachDirection(bool atStart) const;
         *            // Direction pointing AWAY from the city at the endpoint,
         *            // used to find the nearest city boundary face to connect to.
         *            // true  -> first segment's forward direction, reversed
         *            // false -> last segment's forward direction (already points away)
         */
        void setRoadComponentId(unsigned long id);
        unsigned long getRoadComponentId(void) const;

        /**
         * @brief Which end of the external road to connect to.
         *        true  = connect at the road's start point (first click, roadOrigin).
         *                Use when the designer drew the road FROM the city outward.
         *        false = connect at the road's end point (last segment endpoint).
         *                Use when the designer drew the road TOWARD the city.
         *        Default: false (connect at road end — the more natural case when
         *        a highway is drawn toward the city location).
         */
        void setRoadConnectionAtStart(bool atStart);
        bool getRoadConnectionAtStart(void) const;

        // ---- District management ------------------------------------------

        void setDistrictCount(unsigned int count);
        unsigned int getDistrictCount(void) const;

        void setDistrictName(unsigned int index, const Ogre::String& name);
        Ogre::String getDistrictName(unsigned int index) const;

        /**
         * @brief Building type for district i.
         *        Values: "Residential_Low", "Residential_Mid", "Commercial",
         *                "Tower", "Industrial", "Mixed".
         *        Controls default height range and footprint proportions.
         *        Per-type height defaults:
         *          Residential_Low  minH=4  maxH=9
         *          Residential_Mid  minH=8  maxH=18
         *          Commercial       minH=6  maxH=15
         *          Tower            minH=20 maxH=60
         *          Industrial       minH=5  maxH=12
         *          Mixed            minH=4  maxH=15
         */
        void setDistrictType(unsigned int index, const Ogre::String& type);
        Ogre::String getDistrictType(unsigned int index) const;

        void setDistrictMinHeight(unsigned int index, Ogre::Real height);
        Ogre::Real getDistrictMinHeight(unsigned int index) const;

        /**
         * @brief Maximum building height for district i.
         *        AAA variance: every building picks a random height in
         *        [minHeight, maxHeight] from BuildingInstance::variantSeed.
         */
        void setDistrictMaxHeight(unsigned int index, Ogre::Real height);
        Ogre::Real getDistrictMaxHeight(unsigned int index) const;

        void setDistrictMinFootprint(unsigned int index, const Ogre::Vector2& fp);
        Ogre::Vector2 getDistrictMinFootprint(unsigned int index) const;

        void setDistrictMaxFootprint(unsigned int index, const Ogre::Vector2& fp);
        Ogre::Vector2 getDistrictMaxFootprint(unsigned int index) const;

        /**
         * @brief Fraction [0..1] of lots in district i that contain a building.
         *        Default 0.85.
         */
        void setDistrictDensity(unsigned int index, Ogre::Real density);
        Ogre::Real getDistrictDensity(unsigned int index) const;

        void setDistrictFaceDatablock(unsigned int districtIdx, unsigned int variantIdx, const Ogre::String& name);
        Ogre::String getDistrictFaceDatablock(unsigned int districtIdx, unsigned int variantIdx) const;

        /**
         * @brief Roof datablock for district i, variant v (0..2).
         *        Placeholder defaults:
         *          v=0  "city_roof_01"
         *          v=1  "city_roof_02"
         *          v=2  "city_roof_03"
         */
        void setDistrictRoofDatablock(unsigned int districtIdx, unsigned int variantIdx, const Ogre::String& name);
        Ogre::String getDistrictRoofDatablock(unsigned int districtIdx, unsigned int variantIdx) const;

        /**
         * @brief Window / glass datablock for district i, variant v (0..2).
         *        Placeholder defaults:
         *          v=0  "city_window_01"
         *          v=1  "city_window_02"
         *          v=2  "city_window_03"
         */
        void setDistrictWindowDatablock(unsigned int districtIdx, unsigned int variantIdx, const Ogre::String& name);
        Ogre::String getDistrictWindowDatablock(unsigned int districtIdx, unsigned int variantIdx) const;

        /**
         * @brief Ground-level trim datablock (doors, storefronts, signage zone —
         *        the bottom ~1m strip of each wall face), variant v (0..1).
         *        Placeholder defaults:
         *          v=0  "city_trim_01"
         *          v=1  "city_trim_02"
         */
        void setDistrictTrimDatablock(unsigned int districtIdx, unsigned int variantIdx, const Ogre::String& name);
        Ogre::String getDistrictTrimDatablock(unsigned int districtIdx, unsigned int variantIdx) const;

        // ---- Generation API -----------------------------------------------

        /**
         * @brief Full (re)generation entry point.
         *        1. clearCity(true)  — destroy existing, delete cache
         *        2. generateCityLayout() — logic thread, parallelisable
         *        3. connectExternalRoad() — optional, drives external road comp
         *        4. saveCityDataToFile()
         *        5. createCityOnRenderThread()
         */
        void generateCity(void);

        /**
         * @brief Regenerate ONLY building geometry, leaving roads completely untouched.
         *        Intended for the designer workflow:
         *          1. Use ProceduralRoadComponent interactively to draw custom roads.
         *          2. Press "Generate Buildings" to populate the city around those roads.
         *        Captures cityOrigin from the road component's current SceneNode position
         *        so buildings are placed in the same coordinate space as the roads.
         */
        void generateBuildingsOnly(void);

        // ---- Edit Mode (Segment) ----------------------------------------
        bool mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;
        bool mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;
        bool mouseMoved(const OIS::MouseEvent& evt) override;
        bool keyPressed(const OIS::KeyEvent& evt) override;
        bool keyReleased(const OIS::KeyEvent& evt) override;

        void addInputListener(void);
        void removeInputListener(void);
        void updateModificationState(void);
        void deleteSelectedBuilding(void);
        void rebuildBatchesFromStoredBuildings(void);
        int findBuildingAtScreenPos(int screenX, int screenY);
        void createSelectionOverlay(void);
        void destroySelectionOverlay(void);
        void updateSelectionOverlay(void);

        /**
         * @brief Destroy all Items + SceneNodes.
         *        deleteCacheFile=false in onRemoveComponent() (scene teardown),
         *        deleteCacheFile=true on "Clear" button and at start of generateCity().
         */
        void clearCity(bool deleteCacheFile = false);

    private:
        // ---- Internal structs ----------------------------------------------

        /**
         * @brief Per-district configuration.
         *        Note: `roofDatablocks[0]` is always used.  Slots [1..3] expand
         *        variance only when non-empty — the RNG picks from however many
         *        non-empty slots exist.
         */
        struct CityDistrict
        {
            Ogre::String name = "District";
            Ogre::String type = "Residential_Low";
            Ogre::Real minHeight = 4.0f;
            Ogre::Real maxHeight = 9.0f;
            Ogre::Vector2 minFootprint = Ogre::Vector2(6.0f, 6.0f);
            Ogre::Vector2 maxFootprint = Ogre::Vector2(12.0f, 12.0f);
            Ogre::Real density = 0.85f;
            Ogre::Real courtyardProb = 0.3f;

            // Variance: multiple datablocks per material slot.
            // One is selected per building from BuildingInstance::variantSeed.

            Ogre::String faceDatablocks[6];
            Ogre::String roofDatablocks[3];
            Ogre::String windowDatablocks[4];
            Ogre::String trimDatablocks[2];
        };

        /**
         * @brief One lot within a block — temporary, not stored in cache.
         */
        struct CityLot
        {
            Ogre::Vector3 centre;    ///< World-space XYZ lot centre
            Ogre::Vector2 size;      ///< XZ footprint in meters
            Ogre::Real groundHeight; ///< Terrain Y at lot centre
            unsigned int districtIdx;
            bool occupied;
        };

        /**
         * @brief One rectangular city block (between four road strips).
         */
        struct CityBlock
        {
            Ogre::Vector3 centre; ///< World-space block centre
            Ogre::Vector2 size;   ///< XZ footprint (road-to-road)
            Ogre::Real groundHeight;
            unsigned int districtIdx;
            bool hasCourtyardWall;
            std::vector<CityLot> lots;
        };

        // ---- Generation pipeline ------------------------------------------

        /**
         * @brief Logic-thread entry point.  Subdivides cityBounds into a block
         *        grid, assigns districts via Voronoi seeding (masterSeed), splits
         *        each block into lots, places BuildingInstances.  Returns one
         *        CityBatch per material slot (wall/roof/window/trim), each batch
         *        containing all BuildingInstances for that slot across all districts.
         *        Geometry accumulation (rawVertices/rawIndices) happens inside
         *        this call via generateBuildingGeometry().
         */
        /// @param skipRoads When true (used by generateBuildingsOnly), skips road generation
        ///                  and uses the current SceneNode position as cityOrigin.
        std::vector<CityBatch> generateCityLayout(bool skipRoads = false);

        /**
         * @brief Assign districts to blocks via Voronoi seeding.
         *        Seed points are distributed pseudo-randomly inside cityBounds
         *        using masterSeed so the same seed always gives the same district
         *        map.
         */
        void assignDistricts(std::vector<CityBlock>& blocks);

        /**
         * @brief Subdivide block into CityLots using a jittered grid.
         *        Lot sizes drawn from [district.minFootprint, maxFootprint] with
         *        jitter from masterSeed + blockIdx + lotIdx.
         *        Samples terrain height at each lot centre via a downward ray
         *        (same getGroundHeight() pattern as the wall/road components).
         */
        void subdivideBlock(CityBlock& block, unsigned int blockIdx);

        /**
         * @brief Generate geometry for one BuildingInstance into the four
         *        per-slot accumulation buffers.
         *
         *        Building coordinate system:
         *          wallDir = building's forward axis (derived from orientation)
         *          right   = wallDir.crossProduct(Ogre::Vector3::UNIT_Y)
         *          NEVER swap the cross product operands — see class doc.
         *
         *        Geometry produced:
         *          Walls (slot 0):   4 side faces + 1 parapet cap quad
         *          Roof  (slot 1):   flat=1 quad / gabled=2 slope + 2 gable tris /
         *                            hip=4 slope quads
         *          Windows (slot 2): NxM grid of inset quads per face, skipped on
         *                            Industrial type and on faces < 3m wide
         *          Trim (slot 3):    one horizontal strip quad per face at ground level,
         *                            height = min(1.5m, wallHeight * 0.2)
         *
         *        All positions are in WORLD space — no local-origin subtraction.
         *        The cell-merge step in createCityOnRenderThread() handles spatial
         *        grouping; there is no per-building local origin.
         */
        void generateBuildingGeometry(const BuildingInstance& building, const CityDistrict& district, const Ogre::Vector3& localOrigin, std::vector<float>& wallV, std::vector<Ogre::uint32>& wallI, size_t& wallN, std::vector<float>& roofV,
            std::vector<Ogre::uint32>& roofI, size_t& roofN, std::vector<float>& windowV, std::vector<Ogre::uint32>& windowI, size_t& windowN, std::vector<float>& trimV, std::vector<Ogre::uint32>& trimI, size_t& trimN, std::vector<float>& doorV,
            std::vector<Ogre::uint32>& doorI, size_t& doorN, std::vector<float>& garageV, std::vector<Ogre::uint32>& garageI, size_t& garageN);

        /**
         * @brief Drive the auto-created ProceduralRoadComponent to lay out the road grid
         *        between blocks. Called from generateCityLayout() when generateRoads is true.
         *        Replaces the old generateRoadGeometry() approach — ProceduralRoadComponent
         *        already handles terrain following, junction patches, miter joins, smoothing.
         */
        void buildCityRoadNetwork(const std::vector<CityBlock>& blocks);

        /**
         * @brief Phase 1 organic road generation using CityTensorField + CityRoadGraph.
         *        Called by buildCityRoadNetwork when RoadVariance >= 0.3.
         *        Major arteries grow in the tensor-field major direction; minor streets
         *        branch perpendicular from them every ~minorSpacing metres.
         *        @param roadComp  The ProceduralRoadComponent to feed segments to.
         *        @param variance  The current RoadVariance attribute value [0.3..1.0].
         */
        void buildOrganicRoadNetwork(std::vector<std::pair<Ogre::Vector2, Ogre::Vector2>>& allRoadSegs, Ogre::Real variance);

        /**
         * @brief Connect city to external ProceduralRoadComponent (optional).
         *        Called after generateCityLayout() if roadComponentId != 0.
         *        Finds the road component, reads its connection endpoint via
         *        getRoadConnectionPoint(roadConnectionAtStart) and approach
         *        direction via getRoadApproachDirection(roadConnectionAtStart),
         *        then locates the nearest city grid boundary intersection and
         *        calls roadComp->addRoadSegment(roadEndpoint, boundaryEntry).
         *
         *        Also calls roadComp->setRoadWidth(roadWidth) before adding
         *        the segment so the connecting segment matches the city's internal
         *        road width.
         */
        void connectExternalRoad(const std::vector<CityBlock>& blocks);

        // ---- Core geometry helper ------------------------------------------

        /**
         * @brief Emit one quad (4 vertices, 6 indices) into verts/idx.
         *
         *        WINDING: v0, v1, v2, v3 must be in CCW order as seen from
         *        the direction the normal points.  The normal is ALWAYS passed
         *        explicitly — it is NEVER computed here from a cross product.
         *
         *        UV assignment:
         *          v0 -> (0,    0   )
         *          v1 -> (uLen, 0   )
         *          v2 -> (uLen, vLen)
         *          v3 -> (0,    vLen)
         *
         *        Output format: 8 floats/vertex (pos.xyz + normal.xyz + uv.xy).
         *        On the render thread this is expanded to 12 floats (adding a
         *        normal-derived tangent), identical to ProceduralRoad/Wall.
         */
        void pushQuad(std::vector<float>& verts, std::vector<Ogre::uint32>& idx, size_t& vertCount, const Ogre::Vector3& v0, const Ogre::Vector3& v1, const Ogre::Vector3& v2, const Ogre::Vector3& v3, const Ogre::Vector3& normal, Ogre::Real uLen,
            Ogre::Real vLen);

        // ---- Render-thread operations -------------------------------------

        /**
         * @brief Create all SCENE_STATIC Items and SceneNodes on the render thread.
         *        Same 10m cell-merge strategy as ProceduralFoliageVolumeComponent:
         *        raw vertex data per material slot is split by cell, each
         *        (cell, slot) pair becomes one BT_IMMUTABLE Item.
         *        Calls notifyStaticAabbDirty(item) + notifyStaticDirty(rootStatic)
         *        after all items are created — required to avoid the invisible-on-
         *        first-frame bug documented in ProceduralFoliageVolumeComponent.
         *        Also calls vaoManager->_update() before creating buffers.
         */
        void createCityOnRenderThread(std::vector<CityBatch>&& batches, bool skipCollisionRebuild = false);

        /**
         * @brief Destroy all Items and SceneNodes.  Must run on the render thread
         *        (wrapped in enqueueAndWait by clearCity()).
         *        For each batch item: detach from node, destroyItem(), remove
         *        the "CityCell_*" mesh from MeshManager, destroySceneNode().
         *        Calls notifyStaticDirty(rootStatic) at the end.
         */
        void destroyCityOnRenderThread(void);

        /**
         * @brief Planet layout: the city has no unified mesh, the tiles hang under the planet node. A hidden Node.mesh item on the city node is
         *        the movable object of the game object, so the scene export writes the city with all its components. Render thread.
         */
        void ensurePlanetPlaceholderOnRenderThread(void);

        /**
         * @brief Destroys the hidden placeholder item of the planet layout. Render thread.
         */
        void destroyPlanetPlaceholderOnRenderThread(void);

        // ---- Cache (ProceduralFoliageVolumeComponent pattern) -------------

        /**
         * @brief 64-bit checksum of every generation parameter.
         *        Uses the same foliageHashCombine / foliageHashReal helpers as
         *        ProceduralFoliageVolumeComponent (Reals quantised to 3 decimal
         *        places before hashing to avoid false invalidation from float jitter).
         *        Covers: cityBounds, masterSeed, blockSize, roadWidth, sidewalkWidth,
         *        curbHeight, wallHeight, district count, and all per-district fields.
         */
        uint64_t computeChecksum(void) const;

        /**
         * @brief Path: projectPath/sceneName/City_{gameObjectId}.citydata
         *        (projectPath/City_{gameObjectId}.citydata for global objects).
         */
        Ogre::String getCityDataFilePath(void) const;

        /**
         * @brief Write header: magic('CITY'), version(uint32), checksum(uint64),
         *        batchCount(uint32).
         *        Per batch: materialSlot(uint32), districtIdx(uint64),
         *        instanceCount(uint64).
         *        Per instance: position(3 floats), orientation(4 floats quat wxyz),
         *        footprint(3 floats), archetypeIdx(uint32), variantSeed(uint32),
         *        roofType(uint32), roofPitch(float), groundHeight(float).
         */
        bool saveCityDataToFile(const std::vector<CityBatch>& batches);

        /**
         * @brief Read header, validate magic + version + checksum.
         *        Checksum mismatch means stale cache (parameters changed) →
         *        return false so generateCityLayout() runs instead.
         *        On success populate outBatches.instances only; geometry is
         *        regenerated from these in createCityOnRenderThread().
         */
        bool loadCityDataFromFile(std::vector<CityBatch>& outBatches);

        /**
         * @brief std::remove on the .citydata file.  Safe if file is missing.
         */
        void deleteCityDataFile(void);

        /**
         * @brief Called from handleSceneParsed().  Tries cache first, falls
         *        back to full generateCity() if missing / corrupt / stale.
         */
        void loadOrGenerateCity(void);

        // ---- Ground height ------------------------------------------------

        /**
         * @brief Fire a downward ray from (pos.x, pos.y+1000, pos.z) and return
         *        the hit Y + heightOffset.  Falls back to groundPlane intersection.
         *        Identical pattern to ProceduralRoadComponent::getGroundHeight().
         *        Used during lot subdivision to sample terrain height at each lot
         *        centre before the geometry pass.
         */
        Ogre::Real getGroundHeight(const Ogre::Vector3& position) const;

        /**
         * @brief Like getGroundHeight, but reports whether real ground was found.
         *        On a planet the height comes directly from the PlanetTerraComponent surface (no raycast). The vertical line through a
         *        point beyond the planet horizon misses the planet: then false is returned and nothing may be built there.
         */
        bool tryGetGroundHeight(const Ogre::Vector3& position, Ogre::Real& outHeight) const;

        /**
         * @brief Planet mode: finds the planet the city stands on (the PlanetTerraComponent whose surface is nearest to the city origin)
         *        and stores its centre, orientation and scale. Must be called on the logic thread before the city frame is derived.
         */
        void updatePlanetInfo(void);

        /**
         * @brief Planet mode: surface point in world space along the vertical line origin + up * t (t in local city units).
         *        Returns false if the line misses the planet.
         */
        bool samplePlanetAlongLine(const Ogre::Vector3& linePoint, const Ogre::Vector3& up, Ogre::Vector3& outWorldSurface) const;

        /**
         * @brief Planet mode: registers the streets and building lots of this city at the planet (PlanetTerraComponent::setCityOccupiedAreas),
         *        so planet foliage keeps away from them. Uses the planet found by updatePlanetInfo.
         */
        void updatePlanetOccupancy(void);

        /**
         * @brief Logs a warning for every CityRoads game object that no city in the scene references anymore (e.g. left over from a
         *        deleted or regenerated city). Its cached road mesh would otherwise stay visible, and on a planet it cuts through the terrain.
         */
        void reportOrphanCityRoads(void) const;

        // ---- Planet layout (cube sphere) -------------------------------------

        /**
         * @brief Area on the sphere a street, junction or plaza of the planet layout covers (planet-local, like PlanetTerraComponent::OccupiedArea).
         */
        struct PlanetLayoutArea
        {
            Ogre::Vector3 centreDir;
            Ogre::Vector3 axisU;
            Ogre::Real halfU;
            Ogre::Real halfV;
        };

        /**
         * @brief One cell of the equal-angle cube sphere grid: a block between four great circle streets.
         */
        struct PlanetBlock
        {
            int face = 0;
            int i = 0;
            int j = 0;
            Ogre::Real a0 = 0.0f;
            Ogre::Real a1 = 0.0f;
            Ogre::Real b0 = 0.0f;
            Ogre::Real b1 = 0.0f;
            Ogre::Vector3 corners[4];
            Ogre::Vector3 centreDir = Ogre::Vector3::UNIT_Y;
            unsigned int districtIdx = 0u;
            bool plaza = false;
            bool built = false;
        };

        /**
         * @brief One end of a street at a junction (city-local), collected to close the junction with a patch.
         */
        struct PlanetStreetEnd
        {
            Ogre::Vector3 dir; ///< Planet-local direction of the last cross-section before the junction
        };

        /**
         * @brief Planet mode street cross-section in metres from the centre line, from the Road Style.
         */
        struct PlanetStreetProfile
        {
            Ogre::Real roadInner = 0.0f;    ///< Half width of the median (0 = none)
            Ogre::Real roadOuter = 4.0f;    ///< Distance of the road edge (kerb) from the centre line
            Ogre::Real streetHalf = 6.0f;   ///< Distance of the outer sidewalk border from the centre line
            Ogre::Real sidewalk = 2.0f;     ///< Sidewalk / shoulder width
            Ogre::Real curbHeight = 0.15f;  ///< Kerb height (0 for rural streets)
            Ogre::Real cornerRadius = 2.0f; ///< Radius of the rounded kerb at junction corners
            bool raised = true;             ///< Sidewalks raised by the kerb height
            bool boulevard = false;         ///< Raised median between two carriageways
        };

        /**
         * @brief Planet mode: open street end where a road to another city can dock (planet-local).
         */
        struct PlanetDockPoint
        {
            Ogre::Vector3 localPosition = Ogre::Vector3::ZERO;
            Ogre::Vector3 localDirection = Ogre::Vector3::UNIT_Z;
        };

        /**
         * @brief Planet mode: street cross-section of the current Road Style, shared by the lots and the street builder.
         */
        PlanetStreetProfile getPlanetStreetProfile(void) const;

        /**
         * @brief True if the city is laid out on the sphere: planet found (updatePlanetInfo) and Coverage Angle > 0.
         */
        bool isPlanetLayout(void) const;

        /**
         * @brief Direction of the equal-angle cube sphere: face 0..5, angles a, b in [-pi/4, pi/4]. Lines of constant a or b are great circles.
         */
        static Ogre::Vector3 planetCubeDirection(int face, Ogre::Real a, Ogre::Real b);

        /**
         * @brief Planet-local position -> city-local position (the space of the city mesh).
         */
        Ogre::Vector3 planetLocalToCity(const Ogre::Vector3& planetLocalPosition) const;

        /**
         * @brief Planet-local direction -> city-local direction.
         */
        Ogre::Vector3 planetDirectionToCity(const Ogre::Vector3& planetLocalDirection) const;

        /**
         * @brief City-local position -> planet-local position.
         */
        Ogre::Vector3 cityToPlanetLocal(const Ogre::Vector3& cityPosition) const;

        /**
         * @brief Checks the build rules (layers, slope, water) of one surface sample.
         */
        bool passesBuildRules(const Ogre::Vector3& dirLocal, Ogre::Real& outRadius) const;

        /**
         * @brief Planet mode layout: cube sphere blocks within the Coverage Angle, lots by the build rules, great circle streets with junction patches,
         *        plazas at the 8 cube corners. With emitBuildings false only the streets/plazas are built again (scene load from .citydata).
         *        The street and plaza geometry and their areas are kept in the planet infrastructure cache.
         */
        std::vector<CityBatch> generatePlanetCityLayout(bool emitBuildings);

        /**
         * @brief Builds street ribbons, sidewalks, junction patches and plazas of the given blocks into the road / curb batches.
         */
        void buildPlanetStreets(const std::vector<PlanetBlock>& blocks, CityBatch& roadBatch, CityBatch& curbBatch);

        /**
         * @brief Planet mode: makes sure the street / plaza geometry cache exists (after a scene load it is built again from the layout).
         */
        void ensurePlanetInfrastructure(void);

        /**
         * @brief One streamed tile of the planet city: its buildings, its street pieces and where its node hangs below the planet node.
         */
        struct CityTile
        {
            uint64_t key = 0u;                                             ///< Cube face and tile row / column
            uint64_t contentHash = 0u;                                     ///< Hash of the tile buildings (an edit rebuilds only the changed tiles)
            bool dirty = false;                                            ///< Shown geometry is outdated, rebuild at the same LOD
            Ogre::Vector3 centreDir = Ogre::Vector3::UNIT_Y;               ///< Planet-local direction of the tile centre
            Ogre::Real angularRadius = 0.0f;                               ///< Angle from the centre to the farthest tile corner (radians)
            Ogre::Vector3 nodePosition = Ogre::Vector3::ZERO;              ///< Node position relative to the planet node (planet-local units)
            Ogre::Quaternion nodeOrientation = Ogre::Quaternion::IDENTITY; ///< Node orientation relative to the planet node
            Ogre::Quaternion cityToTileRotation = Ogre::Quaternion::IDENTITY;
            Ogre::Vector3 cityToTileOffset = Ogre::Vector3::ZERO;
            std::vector<size_t> buildings; ///< Indices into storedBuildings
            CityBatch road;                ///< Street geometry of the tile (city-local)
            CityBatch curb;                ///< Sidewalk / plaza geometry of the tile (city-local)
            int shownLod = -1;
            int wantedLod = -1;
            Ogre::Real distance = 1e30f; ///< Camera distance in metres, set by the streaming scan (far until the first scan)
        };

        /**
         * @brief Render objects of one tile, only touched on the render thread.
         */
        struct CityTileRender
        {
            Ogre::SceneNode* node = nullptr;
            Ogre::Item* item = nullptr;
            Ogre::String meshName;
        };

        /**
         * @brief Planet mode: inverse of planetCubeDirection (face and the two cube angles of a direction).
         */
        static void planetCubeCoordinates(const Ogre::Vector3& dir, int& outFace, Ogre::Real& outA, Ogre::Real& outB);

        /**
         * @brief Planet mode collision of one tile: a static Newton body (TreeCollision of the LOD 1 buildings and the streets).
         */
        struct CityCollisionTile
        {
            OgreNewt::Body* body = nullptr;
            uint64_t contentHash = 0u; ///< Tile content the body was built from (an edit rebuilds it)
        };

        /**
         * @brief Planet mode, every frame while the game runs: static collision for the tiles around the camera (collision ring).
         *        Only while the planet stands still; when it moves all bodies go and come back once it stands still again.
         */
        void updatePlanetCollision(GameObject* planetGameObject);

        /**
         * @brief Static Newton body of one tile at its current world transform, nullptr if the tile has no geometry.
         */
        OgreNewt::Body* createPlanetCollisionBody(const CityTile& tile, GameObject* planetGameObject);

        /**
         * @brief Removes all collision ring bodies.
         */
        void destroyPlanetCollision(void);

        /**
         * @brief Deletes Newton bodies safely (waits once for the running Newton update).
         */
        static void destroyCollisionBodies(std::vector<OgreNewt::Body*>& bodies);

        /**
         * @brief Planet mode: distributes storedBuildings and the cached streets onto tiles and lets the streaming build them around the camera.
         *        Destroys all previous tiles and the unified city mesh first. With keepShown (after an edit) tiles that already exist
         *        stay visible and only tiles whose buildings changed are built again.
         */
        void buildPlanetTiles(bool keepShown = false);

        /**
         * @brief Planet mode, every frame: wanted LOD per tile from the camera distance and the planet horizon, builds / destroys a few tiles per frame.
         */
        void updatePlanetTileStreaming(Ogre::Real dt);

        /**
         * @brief Geometry of one tile for the given LOD (0 full, 1 boxes + roofs + streets, 2 boxes), in tile-local metres.
         */
        std::vector<CityBatch> buildTileGeometry(const CityTile& tile, int lod);

        /**
         * @brief Simplified building (box, with lod 1 also the roof), appended in city-local coordinates.
         */
        void generateBuildingLodGeometry(const BuildingInstance& building, int lod, std::vector<CityBatch>& batches);

        /**
         * @brief Planet layout: samples the planet ground under the centre and the four footprint corners of the building and stores in the
         *        building how far it is lifted (highest corner) and how deep its foundation reaches (lowest corner). Needs the planet (updatePlanetInfo).
         */
        void computePlanetFoundation(const BuildingInstance& building) const;

        /**
         * @brief Datablock name of a material slot (same assignment as the unified city mesh).
         */
        Ogre::String getSlotDatablockName(unsigned int slot) const;

        /**
         * @brief Render thread: builds one SubMesh (pos, normal, tangent, uv) from a batch.
         */
        static void buildCitySubMesh(Ogre::VaoManager* vaoManager, Ogre::MeshPtr& mesh, const CityBatch& batch, Ogre::Vector3& minBounds, Ogre::Vector3& maxBounds);

        /**
         * @brief Render thread: destroys node, item and mesh of one tile.
         */
        void destroyTileObjectsOnRenderThread(size_t tileIndex);

        /**
         * @brief Render thread: destroys the render objects of all tiles.
         */
        void destroyPlanetTilesOnRenderThread(void);

        /**
         * @brief Pushes a quad with explicit vertex normals and uvs; the winding is chosen so the quad faces along its normals.
         */
        void pushSurfaceQuad(CityBatch& batch, const Ogre::Vector3 (&positions)[4], const Ogre::Vector3 (&normals)[4], const Ogre::Vector2 (&uvs)[4]);

        /**
         * @brief Pushes a triangle with explicit vertex normals and uvs; the winding is chosen so the triangle faces along its normals.
         */
        void pushSurfaceTriangle(CityBatch& batch, const Ogre::Vector3 (&positions)[3], const Ogre::Vector3 (&normals)[3], const Ogre::Vector2 (&uvs)[3]);

        /**
         * @brief Appends geometry (8 floats per vertex) rotated by orientation and moved to origin.
         */
        static void appendTransformedGeometry(const std::vector<float>& srcV, const std::vector<Ogre::uint32>& srcI, size_t srcN, const Ogre::Vector3& origin, const Ogre::Quaternion& orientation, std::vector<float>& dstV,
            std::vector<Ogre::uint32>& dstI, size_t& dstN);

        /**
         * @brief Removes the occupied areas of this city from the planet they were registered at.
         */
        void clearPlanetOccupancy(void);

        // ---- Helpers ------------------------------------------------------

        /**
         * @brief Locate the ProceduralRoadComponent on the GameObject whose ID
         *        is roadComponentId.  Returns nullptr if id is 0 or not found.
         */
        ProceduralRoadComponent* findRoadComponent(void) const;

        Ogre::Quaternion deriveCityFrame(const Ogre::Vector3& origin, const Ogre::Quaternion& nodeOrientation) const;

        bool isEditFocusOwner(void) const;

        // ---- Event handlers -----------------------------------------------

        /**
         * @brief Deferred load after all postInits have run.
         */
        void handleSceneParsed(NOWA::EventDataPtr eventData);

        void handleMeshModifyMode(NOWA::EventDataPtr eventData);

        /**
         * @brief Delete .citydata file when this component is explicitly deleted
         *        in the editor (EventDataDeleteComponent fires with our ID).
         *        Does NOT fire on normal scene teardown — only on explicit deletion.
         */
        void handleComponentManuallyDeleted(NOWA::EventDataPtr eventData);

        void handleGameObjectSelected(NOWA::EventDataPtr eventData);

    private:
        // ---- Cache version ------------------------------------------------

        static constexpr uint32_t CITY_CACHE_VERSION = 1u;

        // ---- Variant attributes -------------------------------------------

        Variant* activated;
        Variant* cityBoundsAttr;   // Vector4: minX, minZ, maxX, maxZ
        Variant* masterSeedAttr;   // uint
        Variant* blockSizeAttr;    // Real, meters
        Variant* roadWidthAttr;    // Real
        Variant* roadVarianceAttr; // Real [0..0.5] — organic road curve amount

        std::vector<Ogre::Real> cityGridX; ///< Perturbed X grid lines (road boundaries, world space)
        std::vector<Ogre::Real> cityGridZ; ///< Perturbed Z grid lines (road boundaries, world space)

        /// Flattened road segment list from the organic road graph.
        /// Each pair (a,b) is one road edge in world XZ.
        /// Used during building placement to skip lots that overlap roads.
        struct RoadSegXZ
        {
            Ogre::Vector2 a, b;
        };
        std::vector<RoadSegXZ> organicRoadSegs;
        Variant* sidewalkWidthAttr;   // Real, meters
        Variant* curbHeightAttr;      // Real, meters
        Variant* generateRoadsAttr;   // bool
        Variant* roadDatablockAttr;   // String
        Variant* curbDatablockAttr;   // String
        Variant* doorDatablockAttr;   // String — global door texture for all buildings
        Variant* garageDatablockAttr; // String — garage door datablock (city_garage_01)
        Variant* generateGarageAttr;
        Variant* gradientAlignmentAttr;     ///< bool: tilt buildings to planet surface
        Variant* buildingCollisionAttr;     ///< bool: build the Newton TreeCollision over all buildings
        Variant* coverageAngleAttr;         ///< Real: planet mode, degrees around the node direction (0 = flat grid)
        Variant* buildLayerMaskAttr;        ///< Vector4: planet mode, build rule per blend layer
        Variant* maxBuildSlopeAttr;         ///< Real: planet mode, max ground slope for buildings (degrees)
        Variant* maxRoadSlopeAttr;          ///< Real: planet mode, max ground slope for streets (degrees)
        Variant* avoidWaterAttr;            ///< bool: planet mode, nothing below the sea level
        Variant* tileSizeAttr;              ///< Real: planet mode, edge length of a streamed tile (m)
        Variant* lod0DistanceAttr;          ///< Real: planet mode, full detail distance (m)
        Variant* lod1DistanceAttr;          ///< Real: planet mode, box + roof distance (m)
        Variant* tilesPerFrameAttr;         ///< uint: planet mode, tile build budget per frame
        Variant* maxVisibleDistanceAttr;    ///< Real: planet mode, tiles farther away are removed (0 = horizon only)
        Variant* roadStyleAttr;             ///< List: planet mode street cross-section (Urban, Boulevard, Rural)
        Variant* flattenTerrainAttr;        ///< bool: level the planet terrain under the city
        Variant* flattenFalloffAttr;        ///< Real: blend distance of the levelled terrain (m)
        Variant* collisionDistanceAttr;     ///< Real: planet mode, collision ring radius around the camera (m)
        Variant* roadComponentIdAttr;       // String (large uint stored as string)
        Variant* roadConnectionAtStartAttr; // bool
        Variant* districtCountAttr;         // uint, triggers AttrActionNeedRefresh
        Variant* generateBtn;               // action button: Generate Now
        Variant* clearBtn;                  // action button: Clear
        Variant* generateBuildingsBtn;      // action button: Generate Buildings (keeps roads)
        Variant* editModeAttr;              // "Object" | "Segment"

        // ---- Edit-mode state -------------------------------------------
        int selectedBuildingIdx; ///< -1 = nothing selected in Segment mode
        bool isSelected;         ///< this component/GO is selected in editor

        // Per-building record kept across Generate calls so Segment mode can
        // click-select and delete individual buildings without regenerating.
        std::vector<BuildingInstance> storedBuildings;

        // Selection overlay (ManualObject wireframe box around selected building)
        Ogre::ManualObject* selOverlayObject;
        Ogre::SceneNode* selOverlayNode;

        // Per-district Variant arrays (parallel to this->districts[])
        std::vector<Variant*> districtNameAttrs;
        std::vector<Variant*> districtTypeAttrs;
        std::vector<Variant*> districtMinHeightAttrs;
        std::vector<Variant*> districtMaxHeightAttrs;
        std::vector<Variant*> districtMinFootprintAttrs;
        std::vector<Variant*> districtMaxFootprintAttrs;
        std::vector<Variant*> districtDensityAttrs;
        // [districtIdx][variantIdx]
        std::vector<std::array<Variant*, 6>> districtFaceDbAttrs;
        std::vector<std::array<Variant*, 3>> districtRoofDbAttrs;
        std::vector<std::array<Variant*, 4>> districtWindowDbAttrs;
        std::vector<std::array<Variant*, 2>> districtTrimDbAttrs;

        // ---- Internal runtime state ---------------------------------------

        Ogre::String name;
        std::vector<CityDistrict> districts;
        std::vector<CityBatch> cityBatches;

        PhysicsArtifactComponent* physicsArtifactComponent;

        unsigned long roadComponentId;
        bool roadConnectionAtStart;

        Ogre::RaySceneQuery* groundQuery;
        Ogre::Plane groundPlane;

        Ogre::Vector3 cityOrigin; ///< World-space XYZ origin of the city grid; all geometry is stored relative to this. Set in generateCityLayout(), used in createCityOnRenderThread() to position the SCENE_STATIC nodes.
        Ogre::Quaternion cityFrame;

        // Planet mode: planet the city stands on (found in updatePlanetInfo, only valid during generation/loading)
        PlanetTerraComponent* planetTerraComponent;
        // Planet layout: hidden item on the city node, so the scene export keeps the city (see ensurePlanetPlaceholderOnRenderThread)
        Ogre::Item* planetPlaceholderItem = nullptr;
        Ogre::Vector3 planetCenter;
        Ogre::Quaternion planetOrientation;
        Ogre::Vector3 planetScale;
        Ogre::Real planetRadius;

        // Planet the occupied areas were registered at (game object id, 0 = none) and the road segment count at that time
        unsigned long occupancyPlanetId;
        int occupancyRoadSegmentCount;
        Ogre::Real occupancyCheckTimer;

        // Planet layout: streets / plazas built by generatePlanetCityLayout, kept for rebuilds after edits (buildings are rebuilt from storedBuildings)
        CityBatch planetRoadCache;
        CityBatch planetCurbCache;
        std::vector<PlanetLayoutArea> planetLayoutAreas;
        bool planetInfraValid;
        // Guard: generateBuildingGeometry builds a planet building upright at the origin first, then moves it onto the sphere
        bool buildingCanonicalPass;

        // Planet mode streaming
        std::vector<CityTile> cityTiles;
        std::vector<CityTileRender> cityTileRenders;
        unsigned long tilePlanetId;
        Ogre::Real tileRadiusLocal;
        Ogre::Real tileAverageScale;
        Ogre::Real tileScanTimer;
        unsigned int tileMeshCounter;
        int tilesPerFaceCurrent;
        std::vector<PlanetDockPoint> planetDockPoints;
        std::unordered_map<uint64_t, CityCollisionTile> cityCollisionTiles; ///< Collision ring bodies by tile key
        Ogre::Vector3 collisionPlanetPosition = Ogre::Vector3::ZERO;
        Ogre::Quaternion collisionPlanetOrientation = Ogre::Quaternion::IDENTITY;
        int collisionStationaryFrames = 0;

        bool isDirty;
        bool cityLoadedFromScene;
        bool isTranslatingBuilding;
        Ogre::String editFocusOwner;
        bool isEditorMeshModifyMode;
    };

} // namespace NOWA

#endif // PROCEDURAL_CITY_COMPONENT_H