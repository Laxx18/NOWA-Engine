/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef PROCEDURAL_ROAD_COMPONENT_H
#define PROCEDURAL_ROAD_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/RoadComponentBase.h"
#include "main/Events.h"

#include <functional>

namespace NOWA
{
    class PhysicsArtifactComponent;

    /**
     * @class ProceduralRoadComponent
     * @brief Interactive road building component - click and drag to create roads dynamically
     *
     * Features:
     * - Click and drag to draw roads in real-time
     * - Support for straight and curved road segments
     * - Dual material system (center road + edge strips)
     * - Realistic terrain adaptation with gradient smoothing
     * - Configurable road dimensions and banking on curves
     * - Support for different road styles (highway, trail, dirt, paved)
     * - Export generated mesh to file
     * - Undo/Redo support for road segments
     * - Smooth transitions between segments
     * - Optional banking on curves for realistic appearance
     */
    class EXPORTED ProceduralRoadComponent : public RoadComponentBase, public Ogre::Plugin, public OIS::MouseListener, public OIS::KeyListener
    {
    public:
        typedef boost::shared_ptr<ProceduralRoadComponent> ProceduralRoadComponentPtr;

        enum class RoadStyle
        {
            PAVED = 0,      // Standard paved road
            HIGHWAY = 1,    // Wide highway with multiple lanes
            TRAIL = 2,      // Narrow dirt trail
            DIRT = 3,       // Unpaved dirt road
            COBBLESTONE = 4 // Historic cobblestone road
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

        enum class RoadMeshBuffer
        {
            CENTER,
            EDGE,
            JUNCTION
        };

        struct RoadControlPoint
        {
            Ogre::Vector3 position;
            Ogre::Real groundHeight;
            Ogre::Real smoothedHeight;       // Height after gradient smoothing
            Ogre::Real bankingAngle = 0.0f;  // Computed banking at this point (radians)
            Ogre::Real distFromStart = 0.0f; // Accumulated distance from chain start (for UV)
        };

        struct RoadSegment
        {
            std::vector<RoadControlPoint> controlPoints;
            bool isCurved;
            Ogre::Real curvature; // 0.0 = straight, 1.0 = maximum curve
        };

        // Miter join data per point (shared across all styles)
        struct PointData
        {
            Ogre::Vector3 direction; // Forward direction at this point
            Ogre::Vector3 miterPerp; // Lateral offset direction (unit length)
            Ogre::Real miterScale;   // Width multiplier for constant-width curves
        };

        struct JunctionPoint
        {
            Ogre::Vector3 worldPos;
            std::vector<size_t> segIndices;
            std::vector<Ogre::Vector3> armDirs;
            std::vector<Ogre::Real> armTrimDists;         // per-arm, computed from adjacent angles
            std::vector<Ogre::Vector3> patchCorners;      // outer corners at totalHalfW
            std::vector<Ogre::Vector3> patchCornersInner; // inner corners at halfW
        };

    public:
        ProceduralRoadComponent();
        virtual ~ProceduralRoadComponent();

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
         * @see		GameObjectComponent::onOtherComponentAdded
         */
        virtual void onOtherComponentAdded(unsigned int index) override;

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
            return NOWA::getIdFromName("ProceduralRoadComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "ProceduralRoadComponent";
        }

        static bool canStaticAddComponent(GameObject* gameObject);

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Creates procedural roads with terrain-following geometry and multiple styles.\n\n"
                   "ROAD BUILDING (Object Mode):\n"
                   "- Left-click on terrain to start a new road segment.\n"
                   "- Move the mouse to preview the segment, then left-click again to confirm it.\n"
                   "- Hold SHIFT while confirming to automatically chain the next segment from the endpoint.\n"
                   "- Hold CTRL to constrain the segment direction to the X or Z axis.\n"
                   "- Right-click or press ESC to cancel the current segment.\n"
                   "- Press CTRL+Z to undo the last confirmed segment.\n\n"
                   "SEGMENT MODE:\n"
                   "- Set the 'Edit Mode' property to 'Segment' to enter segment editing.\n"
                   "- Left-click near any road segment to select it. The selected segment is highlighted in orange.\n"
                   "- Press X to delete the selected segment. The remaining road rebuilds automatically.\n"
                   "- Press E to extend a new segment from the tail endpoint of the selected segment.\n"
                   "  Drag the mouse to preview the extension, then left-click to confirm.\n"
                   "  Press ESC to cancel the extension.\n"
                   "- Press ESC (without extending) to deselect the current segment.\n"
                   "- When building or extending near an existing segment endpoint, a green snap circle\n"
                   "  appears. Release at that point to snap exactly to the endpoint, closing the road loop\n"
                   "  or connecting to an existing junction.\n\n"
                   "JUNCTIONS:\n"
                   "- When three or more segments share an endpoint, a junction patch is generated\n"
                   "  automatically to fill the gap between the road arms.\n"
                   "- The junction patch uses the same center datablock as the road surface.\n"
                   "- Edge strips and curbs are generated on the open boundary of each junction arm.\n"
                   "- For Highway style roads, branches may only depart to the right relative to the\n"
                   "  direction of travel, matching real motorway exit conventions.\n\n"
                   "CONNECTIONS:\n"
                   "- Its also possible to connect one road endpoint for another road segment! But then the latter road will be destroyed, because the roads are then merged."
                   "ROAD STYLES:\n"
                   "- Paved: solid road surface with raised curbs and edge strips.\n"
                   "- Highway: paved road with a center divider strip. Branches exit to the right only.\n"
                   "- Trail: narrow path with flat edge blend, no curbs.\n"
                   "- Dirt: unpaved road with soft edge transition.\n"
                   "- Cobblestone: paved surface with cobblestone material and curbs.\n\n"
                   "TERRAIN FOLLOWING:\n"
                   "- When 'Adapt To Ground' is enabled, the road samples terrain height along each segment\n"
                   "  and applies Gaussian height smoothing to avoid sharp steps.\n"
                   "- 'Max Gradient' limits how steeply the road can climb or descend.\n"
                   "- 'Smoothing Factor' controls how aggressively height transitions are blended.\n"
                   "- 'Enable Banking' tilts the road surface into corners based on curvature.\n"
                   "- 'Curve Subdivisions' controls how many interpolated points are used per segment.\n"
                   "  Higher values produce smoother curves at the cost of more geometry.\n\n"
                   "WAYPOINT GENERATION:\n"
                   "- 'Generate Waypoints' creates one centered waypoint GameObject per road segment\n"
                   "  in chain travel order, suitable for single-lane AI navigation.\n"
                   "- 'Generate Split Waypoints' creates two waypoints per segment, one per lane,\n"
                   "  using right-hand traffic conventions. Forward waypoints run in travel direction\n"
                   "  and reverse waypoints run in the opposite direction.\n"
                   "- 'Invert Waypoints' reverses the travel direction of all generated waypoints.\n"
                   "- Each waypoint GameObject contains a NodeComponent and a GameObjectTitleComponent\n"
                   "  showing its index number above the node.\n\n"
                   "CONVERT TO MESH:\n"
                   "- 'Convert To Mesh' exports the current road geometry as a static .mesh file\n"
                   "  and replaces this component with a standard mesh item for optimal performance.\n"
                   "- This operation is permanent and cannot be undone procedurally.\n\n"
                   "LUA API:\n"
                   "- getProceduralRoadComponent() on a GameObject returns this component.\n"
                   "- addRoadSegment(start, end) adds a segment between two world positions.\n"
                   "- getSegmentCount() returns the current number of segments.\n"
                   "- setRoadWidth(w), setEdgeWidth(w), setCurbHeight(h) adjust geometry dimensions.\n"
                   "- setRoadStyle(s) sets the style string: Paved, Highway, Trail, Dirt, Cobblestone.\n";
        }

        static std::optional<NOWA::GameObjectTypeDescriptor> getStaticTypeDescriptor()
        {
            NOWA::GameObjectTypeDescriptor desc;
            desc.type = eType::ITEM;
            desc.displayName = "Road";
            desc.meshToDisplay = "Node.mesh";
            desc.needsMeshItem = false;
            desc.enterMeshModifyMode = true;
            desc.autoComponents = {"ProceduralRoadComponent"};
            desc.guardWithPluginCheck = true;
            return desc;
        }

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        virtual Ogre::String getClassName(void) const override
        {
            return "ProceduralRoadComponent";
        }

        virtual Ogre::String getParentClassName(void) const override
        {
            return "RoadComponentBase";
        }

        virtual Ogre::String getParentParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        // Road building API
        void startRoadPlacement(const Ogre::Vector3& worldPosition);

        void updateRoadPreview(const Ogre::Vector3& worldPosition);

        void confirmRoad(void);

        void updateContinuationPoint(void);

        void cancelRoad(void);

        void removeLastSegment(void);

        void clearAllSegments(void);

        // Mesh operations
        void rebuildMesh(void);

        // Ground adaptation
        Ogre::Real getGroundHeight(const Ogre::Vector3& position);

        bool raycastGround(Ogre::Real screenX, Ogre::Real screenY, Ogre::Vector3& hitPosition);

        // Attribute access
        void setActivated(bool activated);

        bool isActivated(void) const;

        void setRoadWidth(Ogre::Real width);

        Ogre::Real getRoadWidth(void) const;

        void setEdgeWidth(Ogre::Real width);

        Ogre::Real getEdgeWidth(void) const;

        void setRoadStyle(const Ogre::String& style);

        Ogre::String getRoadStyle(void) const;

        void setSnapToGrid(bool snap);

        bool getSnapToGrid(void) const;

        void setGridSize(Ogre::Real size);

        Ogre::Real getGridSize(void) const;

        void setAdaptToGround(bool adapt);

        bool getAdaptToGround(void) const;

        void setHeightOffset(Ogre::Real offset);

        Ogre::Real getHeightOffset(void) const;

        void setMaxGradient(Ogre::Real gradient);

        Ogre::Real getMaxGradient(void) const;

        void setSmoothingFactor(Ogre::Real factor);

        Ogre::Real getSmoothingFactor(void) const;

        void setEnableBanking(bool enable);

        bool getEnableBanking(void) const;

        void setBankingAngle(Ogre::Real angle);

        Ogre::Real getBankingAngle(void) const;

        void setCurveSubdivisions(int subdivisions);

        int getCurveSubdivisions(void) const;

        void setCenterDatablock(const Ogre::String& datablock);

        Ogre::String getCenterDatablock(void) const;

        void setEdgeDatablock(const Ogre::String& datablock);

        Ogre::String getEdgeDatablock(void) const;

        void setJunctionDatablock(const Ogre::String& datablock);

        Ogre::String getJunctionDatablock(void) const;

        void setCenterUVTiling(const Ogre::Vector2& tiling);

        Ogre::Vector2 getCenterUVTiling(void) const;

        void setEdgeUVTiling(const Ogre::Vector2& tiling);

        Ogre::Vector2 getEdgeUVTiling(void) const;

        void setCurbHeight(Ogre::Real height);

        Ogre::Real getCurbHeight(void) const;

        void setTerrainSampleInterval(Ogre::Real interval);

        Ogre::Real getTerrainSampleInterval(void) const;

        void setSourceTerraLayer(Ogre::uint32 layer);

        Ogre::uint32 getSourceTerraLayer(void) const;

        void setTraceStepMeters(Ogre::Real step);

        Ogre::Real getTraceStepMeters(void) const;

        void setTraceThreshold(Ogre::uint32 threshold);

        Ogre::uint32 getTraceThreshold(void) const;

        void setGenerateFromLayer(const Ogre::String& layer);

        Ogre::String getGenerateFromLayer(void) const;

        void setEditMode(const Ogre::String& editMode);

        EditMode getEditModeEnum(void) const;

        int findNearestSegmentWithinRadius(const Ogre::Vector3& worldPos, Ogre::Real radius) const;

        void deleteSelectedSegment(void);

        void createSegmentOverlay(void);

        void destroySegmentOverlay(void);

        void scheduleSegmentOverlayUpdate(void);

        virtual void setRoadData(const std::vector<unsigned char>& data) override;

        virtual std::vector<unsigned char> getRoadData(void) const override;

        virtual bool getNearestPointOnRoad(const Ogre::Vector3& worldPos, Ogre::Real maxRadius, Ogre::Vector3& outPoint) const override;

        void addRoadSegment(const Ogre::Vector3& start, const Ogre::Vector3& end);

        int getSegmentCount(void) const;

        /**
         * @brief World-space centre lines of all road segments (control points at their ground height), one polyline per segment.
         *        Used for occupancy masks, e.g. the city registers its streets at the planet so foliage keeps away from them.
         */
        void getSegmentWorldPolylines(std::vector<std::vector<Ogre::Vector3>>& outPolylines) const;

        Ogre::Vector3 getRoadConnectionPoint(bool atStart) const;

        Ogre::Vector3 getRoadApproachDirection(bool atStart) const;

        void addRoadSegmentBatch(const Ogre::Vector3& start, const Ogre::Vector3& end);

        void finalizeBatch(void);

        void beginBatch(void);

        void endBatch(void);

        void setRoadFrame(const Ogre::Quaternion& frame);

        /**
         * @brief Optional ground source instead of the downward raycast in getGroundHeight (e.g. a planet surface).
         *        The function gets a point on the vertical line and the frame up axis and returns the ground point in world space,
         *        or false if the line misses the ground (then the frame plane fallback is used). Pass nullptr to use raycasts again.
         *        Used by ProceduralCityComponent while it builds its road network on a planet.
         */
        void setGroundHeightProvider(std::function<bool(const Ogre::Vector3& linePoint, const Ogre::Vector3& up, Ogre::Vector3& outWorldGround)> provider);

        Ogre::Quaternion deriveRoadFrame(const Ogre::Vector3& origin, const Ogre::Quaternion& currentOrientation, bool isPlanet, const Ogre::Vector3& planetCenter) const;

    public:
        // Static attribute names
        static Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static Ogre::String AttrRoadWidth(void)
        {
            return "Road Width";
        }
        static Ogre::String AttrEdgeWidth(void)
        {
            return "Edge Width";
        }

        static Ogre::String AttrRoadStyle(void)
        {
            return "Road Style";
        }
        static Ogre::String AttrSnapToGrid(void)
        {
            return "Snap To Grid";
        }
        static Ogre::String AttrGridSize(void)
        {
            return "Grid Size";
        }
        static Ogre::String AttrAdaptToGround(void)
        {
            return "Adapt To Ground";
        }
        static Ogre::String AttrHeightOffset(void)
        {
            return "Height Offset";
        }
        static Ogre::String AttrMaxGradient(void)
        {
            return "Max Gradient";
        }
        static Ogre::String AttrSmoothingFactor(void)
        {
            return "Smoothing Factor";
        }
        static Ogre::String AttrEnableBanking(void)
        {
            return "Enable Banking";
        }
        static Ogre::String AttrBankingAngle(void)
        {
            return "Banking Angle";
        }
        static Ogre::String AttrCurveSubdivisions(void)
        {
            return "Curve Subdivisions";
        }
        static Ogre::String AttrCenterDatablock(void)
        {
            return "Center Datablock";
        }
        static Ogre::String AttrEdgeDatablock(void)
        {
            return "Edge Datablock";
        }
        static const Ogre::String AttrJunctionDatablock()
        {
            return "Junction Datablock";
        }
        static Ogre::String AttrCenterUVTiling(void)
        {
            return "Center UV Tiling";
        }
        static Ogre::String AttrEdgeUVTiling(void)
        {
            return "Edge UV Tiling";
        }
        static inline Ogre::String AttrCurbHeight(void)
        {
            return "CurbHeight";
        }
        static inline Ogre::String AttrTerrainSampleInterval(void)
        {
            return "TerrainSampleInterval";
        }
        static Ogre::String AttrEditMode()
        {
            return "Edit Mode";
        }
        static const Ogre::String AttrConvertToMesh(void)
        {
            return "Convert To Mesh";
        }
        static const Ogre::String AttrSourceTerraLayer(void)
        {
            return "Source Terra Layer";
        }
        static const Ogre::String AttrTraceStepMeters(void)
        {
            return "Trace Step Meters";
        }
        static const Ogre::String AttrTraceThreshold(void)
        {
            return "Trace Threshold";
        }
        static const Ogre::String AttrGenerateFromLayer(void)
        {
            return "Generate From Layer";
        }
        static Ogre::String AttrGenerateWaypoints(void)
        {
            return "Generate Waypoints";
        }
        static Ogre::String AttrGenerateSplitWaypoints(void)
        {
            return "Generate Split Waypoints";
        }
        static Ogre::String AttrInvertWaypoints(void)
        {
            return "Invert Waypoints";
        }
        static Ogre::String ActionGenerateWaypoints(void)
        {
            return "GenerateWaypoints";
        }
        static Ogre::String ActionGenerateSplitWaypoints(void)
        {
            return "GenerateSplitWaypoints";
        }
        static Ogre::String AttrConformTerrainToRoad(void)
        {
            return "Conform Terrain To Road";
        }
        static Ogre::String AttrTerrainBlendMargin(void)
        {
            return "Terrain Blend Margin";
        }

    protected:
        // Mouse handling for interactive road building
        virtual bool mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

        virtual bool mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

        virtual bool mouseMoved(const OIS::MouseEvent& evt) override;

        virtual bool keyPressed(const OIS::KeyEvent& evt) override;

        virtual bool keyReleased(const OIS::KeyEvent& evt) override;

        virtual bool executeAction(const Ogre::String& actionId, NOWA::Variant* attribute) override;

    private:
        void createRoadMesh(void);

        void createRoadMeshInternal(const std::vector<float>& centerVerts, const std::vector<Ogre::uint32>& centerInds, size_t numCenterVerts, const std::vector<float>& edgeVerts, const std::vector<Ogre::uint32>& edgeInds, size_t numEdgeVerts,
            const std::vector<float>& junctionVerts, const std::vector<Ogre::uint32>& junctionInds, size_t numJunctionVerts, const Ogre::Vector3& origin);

        void destroyRoadMesh(void);

        void destroyPreviewMesh(void);

        void updatePreviewMesh(void);

        // Geometry generation helpers
        void generateRoadSegment(const RoadSegment& segment);

        void generateStraightRoad(const std::vector<RoadControlPoint>& points, bool isClosed = false);

        void generateCurvedRoad(const std::vector<RoadControlPoint>& points, Ogre::Real curvature);

        // Spline interpolation for curves
        Ogre::Vector3 evaluateCatmullRom(const std::vector<RoadControlPoint>& points, Ogre::Real t);

        std::vector<Ogre::Vector3> generateCurvePoints(const std::vector<RoadControlPoint>& controlPoints, int subdivisions);

        // Height smoothing for realistic gradients
        void smoothHeightTransitions(std::vector<RoadControlPoint>& points);

        Ogre::Real calculateSmoothedHeight(const std::vector<RoadControlPoint>& points, int index);

        void addRoadQuad(const Ogre::Vector3& v0, const Ogre::Vector3& v1, const Ogre::Vector3& v2, const Ogre::Vector3& v3, const Ogre::Vector3& normal, Ogre::Real u0, Ogre::Real u1, Ogre::Real v0Val, Ogre::Real v1Val, bool isCenter);

        void generateSeamQuad(const std::vector<RoadControlPoint>& points, const std::vector<PointData>& miterData, size_t idxA, size_t idxB);

        // Banking calculation
        Ogre::Real calculateBanking(const Ogre::Vector3& p0, const Ogre::Vector3& p1, const Ogre::Vector3& p2);

        Ogre::Vector3 snapToGridFunc(const Ogre::Vector3& position);

        RoadStyle getRoadStyleEnum(void) const;

        std::vector<PointData> computeMiterData(const std::vector<RoadControlPoint>& points, bool isClosed);

        Ogre::Real evaluateCatmullRomHeight(const std::vector<RoadControlPoint>& points, Ogre::Real t);

        std::vector<ProceduralRoadComponent::RoadControlPoint> subdivideWithHeightInterpolation(const std::vector<RoadControlPoint>& points);

        // Style-specific geometry generators
        void generatePavedRoad(const std::vector<RoadControlPoint>& points, const std::vector<PointData>& miterData);

        void generateHighwayRoad(const std::vector<RoadControlPoint>& points, const std::vector<PointData>& miterData);

        void generateTrailRoad(const std::vector<RoadControlPoint>& points, const std::vector<PointData>& miterData);

        void generateDirtRoad(const std::vector<RoadControlPoint>& points, const std::vector<PointData>& miterData);

        void generateCobblestoneRoad(const std::vector<RoadControlPoint>& points, const std::vector<PointData>& miterData);

        /**
         * @brief Subdivides a path by inserting intermediate terrain-sampled points
         *        at regular intervals. This ensures the road follows terrain undulations
         *        even for long straight segments.
         *
         * @param points  Input control points (in WORLD space, before local transform)
         * @return        Subdivided points with terrain heights sampled at each point
         */
        std::vector<RoadControlPoint> subdivideForTerrain(const std::vector<RoadControlPoint>& points);

        // Save/Load functionality
        Ogre::String getRoadDataFilePath(void) const;

        bool saveRoadDataToFile(void);

        bool loadRoadDataFromFile(void);

        void deleteRoadDataFile(void);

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

        /**
         * @brief Exports the road mesh and converts the GameObject to use the static mesh file.
         *        This is a one-way operation - the procedural data will be removed.
         * @return True if conversion succeeded
         */
        bool convertToMeshApply(void);

        /**
         * @brief Exports the current road mesh to a file.
         * @param[in] filename Full path to export location
         * @return True if export succeeded
         */
        bool exportMesh(const Ogre::String& filename);

        void generateRoadFromTerraLayer(void);

        int findNearestSegment(const Ogre::Vector3& worldPos) const;

        RoadComponentBase* findOtherRoadNearby(const Ogre::Vector3& worldPos, Ogre::Real maxRadius, Ogre::Vector3& outSnapPoint) const;

        void mergeOtherRoadIntoThis(ProceduralRoadComponent* otherRoad);

        void generateJunctionPatch(const JunctionPoint& jp, const Ogre::Vector3& origin);

        void addJunctionTriangle(const Ogre::Vector3& v0, const Ogre::Vector2& uv0, const Ogre::Vector3& v1, const Ogre::Vector2& uv1, const Ogre::Vector3& v2, const Ogre::Vector2& uv2, RoadMeshBuffer targetBuffer);

        bool detectSnapToRoad(const Ogre::Vector3& worldPos, Ogre::Real radius);

        void splitSegmentAtPoint(int segIdx, float t, const Ogre::Vector3& splitWorldPos);

        void scheduleSnapIndicatorUpdate(void);

        void createWaypointNodes(bool splitLanes);

        bool conformTerrainToRoadApply(void);

        Ogre::Real getGroundHeightCached(const Ogre::Vector3& position);

        void invalidateGroundHeightCache(void);

        std::vector<RoadControlPoint> resamplePathUniformly(const std::vector<RoadControlPoint>& densePath, Ogre::Real stepMeters);

        bool isEditFocusOwner(void) const;

        bool roadDataLayoutFits(const std::vector<unsigned char>& buffer, size_t fileSize, size_t offsetAfterHeader, uint32_t numSegments, uint32_t numCenterVerts, uint32_t numCenterIdx, uint32_t numEdgeVerts, uint32_t numEdgeIdx,
            uint32_t numJunctionVerts, uint32_t numJunctionIdx) const;

    private:
        static const uint32_t ROADDATA_MAGIC = 0x524F4144; // "ROAD" in hex
        static const uint32_t ROADDATA_VERSION = 1;

    private:
        Ogre::String name;

        // Attributes
        Variant* activated;
        Variant* roadWidth;
        Variant* edgeWidth;
        Variant* roadStyle;
        Variant* snapToGrid;
        Variant* gridSize;
        Variant* adaptToGround;
        Variant* heightOffset;
        Variant* maxGradient;
        Variant* smoothingFactor;
        Variant* enableBanking;
        Variant* bankingAngle;
        Variant* curveSubdivisions;
        Variant* centerDatablock;
        Variant* edgeDatablock;
        Variant* junctionDatablock;
        Variant* centerUVTiling;
        Variant* edgeUVTiling;
        Variant* curbHeight;
        Variant* terrainSampleInterval;
        Variant* editMode;
        Variant* convertToMesh;
        Variant* generateWaypoints;
        Variant* generateSplitWaypoints;

        Variant* sourceTerraLayer;  // which layer to trace (0-3)
        Variant* traceStepMeters;   // waypoint spacing in meters
        Variant* traceThreshold;    // layer value threshold (0-255)
        Variant* generateFromLayer; // button
        Variant* invertWaypoints;

        Variant* conformTerrainToRoad;
        Variant* terrainBlendMargin;

        // Road segments
        std::vector<RoadSegment> roadSegments;
        RoadSegment currentSegment;
        BuildState buildState;
        bool isEditorMeshModifyMode;
        bool isSelected;

        // Mesh data - separated for center and edges
        std::vector<float> centerVertices;
        std::vector<Ogre::uint32> centerIndices;
        Ogre::uint32 currentCenterVertexIndex;

        std::vector<float> edgeVertices;
        std::vector<Ogre::uint32> edgeIndices;
        Ogre::uint32 currentEdgeVertexIndex;

        // Ogre objects
        Ogre::MeshPtr roadMesh;
        Ogre::Item* roadItem;
        Ogre::MeshPtr previewMesh;
        Ogre::Item* previewItem;
        Ogre::SceneNode* previewNode;

        // Input state
        bool isShiftPressed;
        bool isCtrlPressed;
        Ogre::Vector3 lastValidPosition;

        // For continuous road building
        bool continuousMode;
        Ogre::Vector3 roadOrigin;
        bool hasRoadOrigin;
        Ogre::Plane groundPlane;
        Ogre::RaySceneQuery* groundQuery;
        Ogre::RaySceneQuery* otherRoadQuery;

        // Cached data for save/load
        std::vector<float> cachedCenterVertices;
        std::vector<Ogre::uint32> cachedCenterIndices;
        size_t cachedNumCenterVertices;

        std::vector<float> cachedEdgeVertices;
        std::vector<Ogre::uint32> cachedEdgeIndices;
        size_t cachedNumEdgeVertices;

        std::vector<float> junctionVertices;
        std::vector<Ogre::uint32> junctionIndices;
        Ogre::uint32 currentJunctionVertexIndex;

        std::vector<float> cachedJunctionVertices;
        std::vector<Ogre::uint32> cachedJunctionIndices;
        size_t cachedNumJunctionVertices;

        Ogre::Vector3 cachedRoadOrigin;
        bool originPositionSet;

        bool hasLoadedRoadEndpoint;
        Ogre::Vector3 loadedRoadEndpoint;    // XZ position
        Ogre::Real loadedRoadEndpointHeight; // World-space height

        // Segment selection state
        int selectedSegmentIndex; // -1 = nothing selected
        bool isSegmentDragging;   // true while extending from selected endpoint

        Ogre::SceneNode* segOverlayNode;
        Ogre::ManualObject* segOverlayObject;
        bool isExtendingFromSegment;
        std::map<std::pair<int32_t, int32_t>, Ogre::Real> groundHeightCache;

        bool isSnapToRoad;             // true when cursor is snapping to existing road
        Ogre::Vector3 snapToRoadPoint; // world-space snap point on road centerline
        int snapToRoadSegmentIdx;      // which segment we're snapping to
        float snapToRoadT;             // parametric t [0,1] along that segment
        Ogre::Real snapRadius;         // = roadWidth * 1.5f, set in postInit
        bool bBatchMode;
        bool roadLoadedFromScene;
        Ogre::Quaternion roadFrame;
        bool roadFrameSet;
        std::function<bool(const Ogre::Vector3& linePoint, const Ogre::Vector3& up, Ogre::Vector3& outWorldGround)> groundHeightProvider;
        bool pendingCrossNetworkSnap;

        Ogre::String editFocusOwner;

        ProceduralRoadComponent* pendingMergeOtherRoad;
        PhysicsArtifactComponent* physicsArtifactComponent;
    };

} // namespace NOWA

#endif // PROCEDURAL_ROAD_COMPONENT_H
