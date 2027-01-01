/*
Copyright (c) 2026 Lukas Kalinowski
GPL v3
*/

#include "NOWAPrecompiled.h"
#include "ProceduralCityComponent.h"
#include "../../PlanetTerraComponent/code/PlanetTerraComponent.h"
#include "../../ProceduralRoadComponent/code/ProceduralRoadComponent.h"
#include "CityFaceExtractor.h"
#include "CityLotSubdivider.h"
#include "CityRoadGraph.h"
#include "CityTensorField.h"
#include "RenderQueueEnums.h"
#include "editor/EditorManager.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsArtifactComponent.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/InputDeviceCore.h"
#include "modules/GraphicsModule.h"
#include "utilities/Helper.h"
#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"
#include "OgreHlmsManager.h"
#include "OgreMeshManager2.h"
#include "OgreRoot.h"
#include "OgreSceneManager.h"
#include "OgreSubMesh2.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <future>
#include <limits>
#include <map>
#include <numeric>
#include <random>
#include <set>
#include <thread>
#include <unordered_map>

namespace
{
    // 64-bit FNV-1a-style hash helpers — ProceduralFoliageVolumeComponent pattern.
    // Reals quantised to 3 decimal places to avoid false stale-cache from float jitter.

    inline void cityHashCombine(uint64_t& seed, uint64_t value)
    {
        seed ^= value + 0x9E3779B97F4A7C15ULL + (seed << 6) + (seed >> 2);
    }
    inline uint64_t cityHashReal(Ogre::Real v)
    {
        return static_cast<uint64_t>(std::llround(static_cast<double>(v) * 1000.0));
    }
    inline uint64_t cityHashString(const Ogre::String& s)
    {
        std::hash<Ogre::String> h;
        return static_cast<uint64_t>(h(s));
    }

    // Sink depth: buildings are pushed this far below the terrain surface so
    // no gap appears at the base on sloped ground. Foliage does the same thing
    // with alignToNormal; we just apply a fixed downward offset instead.
    static constexpr Ogre::Real CITY_SINK_DEPTH = 0.35f;
    // Planet layout: streets, junctions and plazas float this far above the sampled surface. The samples lie exactly on the rendered triangles,
    // the lift covers the triangle edges a street crosses between two samples and across its width.
    static constexpr Ogre::Real PLANET_ROAD_LIFT = 0.25f;

    // Building geometry is split into NUM_BUILDING_VARIANTS batches, each getting a
    // different wall / roof / door datablock combination.  Each building is assigned to
    // a variant by (variantSeed % NUM_BUILDING_VARIANTS).
    // This gives genuine per-building visual variety without per-building draw calls —
    // every building in the same variant shares one merged BT_IMMUTABLE Item.
    static constexpr unsigned int NUM_BUILDING_VARIANTS = 4u;
    static constexpr unsigned int SLOTS_PER_VARIANT = 6u;                                         // wall, roof, window, trim, door, garage
    static constexpr unsigned int INFRA_BATCH_OFFSET = NUM_BUILDING_VARIANTS * SLOTS_PER_VARIANT; // 24
    static constexpr unsigned int ROAD_SLOT = INFRA_BATCH_OFFSET + 0u;                            // 24
    static constexpr unsigned int CURB_SLOT = INFRA_BATCH_OFFSET + 1u;                            // 25
    static constexpr unsigned int TOTAL_CITY_BATCHES = INFRA_BATCH_OFFSET + 2u;                   // 26 (road + curb only)

    // Planet layout: face axis and the two tangent axes of the cube faces +X, -X, +Y, -Y, +Z, -Z
    static const Ogre::Vector3 PLANET_FACE_AXIS[6] = {Ogre::Vector3(1.0f, 0.0f, 0.0f), Ogre::Vector3(-1.0f, 0.0f, 0.0f), Ogre::Vector3(0.0f, 1.0f, 0.0f), Ogre::Vector3(0.0f, -1.0f, 0.0f), Ogre::Vector3(0.0f, 0.0f, 1.0f),
        Ogre::Vector3(0.0f, 0.0f, -1.0f)};
    static const Ogre::Vector3 PLANET_FACE_U[6] = {Ogre::Vector3(0.0f, 0.0f, -1.0f), Ogre::Vector3(0.0f, 0.0f, 1.0f), Ogre::Vector3(1.0f, 0.0f, 0.0f), Ogre::Vector3(1.0f, 0.0f, 0.0f), Ogre::Vector3(1.0f, 0.0f, 0.0f),
        Ogre::Vector3(-1.0f, 0.0f, 0.0f)};
    static const Ogre::Vector3 PLANET_FACE_V[6] = {Ogre::Vector3(0.0f, 1.0f, 0.0f), Ogre::Vector3(0.0f, 1.0f, 0.0f), Ogre::Vector3(0.0f, 0.0f, -1.0f), Ogre::Vector3(0.0f, 0.0f, 1.0f), Ogre::Vector3(0.0f, 1.0f, 0.0f), Ogre::Vector3(0.0f, 1.0f, 0.0f)};
}

namespace NOWA
{
    using namespace rapidxml;

    // =========================================================================
    // Plugin skeleton
    // =========================================================================

    void ProceduralCityComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<ProceduralCityComponent>(ProceduralCityComponent::getStaticClassId(), ProceduralCityComponent::getStaticClassName());
    }

    void ProceduralCityComponent::initialise()
    {
    }
    void ProceduralCityComponent::shutdown()
    {
    }
    void ProceduralCityComponent::uninstall()
    {
    }

    void ProceduralCityComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    const Ogre::String& ProceduralCityComponent::getName() const
    {
        return this->name;
    }

    Ogre::String ProceduralCityComponent::getClassName(void) const
    {
        return ProceduralCityComponent::getStaticClassName();
    }

    Ogre::String ProceduralCityComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    // =========================================================================
    // Constructor
    // =========================================================================

    ProceduralCityComponent::ProceduralCityComponent() :
        GameObjectComponent(),
        name("ProceduralCityComponent"),
        physicsArtifactComponent(nullptr),
        roadComponentId(0),
        roadConnectionAtStart(false),
        groundQuery(nullptr),
        isDirty(true),
        cityLoadedFromScene(false),
        cityOrigin(Ogre::Vector3::ZERO),
        cityBoundsAttr(new Variant(AttrCityBounds(), Ogre::Vector4(-299.f, -299.f, 299.f, 299.f), this->attributes)),
        masterSeedAttr(new Variant(AttrMasterSeed(), 42u, this->attributes)),
        blockSizeAttr(new Variant(AttrBlockSize(), 40.f, this->attributes)),
        roadWidthAttr(new Variant(AttrRoadWidth(), 6.f, this->attributes)),
        roadVarianceAttr(new Variant(AttrRoadVariance(), 0.5f, this->attributes)),
        sidewalkWidthAttr(new Variant(AttrSidewalkWidth(), 2.f, this->attributes)),
        curbHeightAttr(new Variant(AttrCurbHeight(), 0.15f, this->attributes)),
        generateRoadsAttr(new Variant(AttrGenerateRoads(), true, this->attributes)),
        roadDatablockAttr(new Variant(AttrRoadDatablock(), Ogre::String("city_road_01"), this->attributes)),
        curbDatablockAttr(new Variant(AttrCurbDatablock(), Ogre::String("city_curb_01"), this->attributes)),
        roadComponentIdAttr(new Variant(AttrRoadComponentId(), Ogre::String("0"), this->attributes)),
        roadConnectionAtStartAttr(new Variant(AttrRoadConnectionAtStart(), false, this->attributes)),
        doorDatablockAttr(new Variant(AttrDoorDatablock(), Ogre::String("city_door_01"), this->attributes)),
        garageDatablockAttr(new Variant(AttrGarageDatablock(), Ogre::String("city_garage_01"), this->attributes)),
        generateGarageAttr(new Variant(AttrGenerateGarage(), true, this->attributes)),
        gradientAlignmentAttr(new Variant(AttrGradientAlignment(), false, this->attributes)),
        buildingCollisionAttr(new Variant(AttrBuildingCollision(), true, this->attributes)),
        coverageAngleAttr(new Variant(AttrCoverageAngle(), 30.0f, this->attributes)),
        buildLayerMaskAttr(new Variant(AttrBuildLayerMask(), Ogre::Vector4(0.0f, 0.0f, 0.0f, 0.0f), this->attributes)),
        maxBuildSlopeAttr(new Variant(AttrMaxBuildSlope(), 25.0f, this->attributes)),
        maxRoadSlopeAttr(new Variant(AttrMaxRoadSlope(), 30.0f, this->attributes)),
        avoidWaterAttr(new Variant(AttrAvoidWater(), true, this->attributes)),
        tileSizeAttr(new Variant(AttrTileSize(), 128.0f, this->attributes)),
        lod0DistanceAttr(new Variant(AttrLod0Distance(), 300.0f, this->attributes)),
        lod1DistanceAttr(new Variant(AttrLod1Distance(), 1000.0f, this->attributes)),
        tilesPerFrameAttr(new Variant(AttrTilesPerFrame(), 4u, this->attributes)),
        maxVisibleDistanceAttr(new Variant(AttrMaxVisibleDistance(), 3000.0f, this->attributes)),
        roadStyleAttr(new Variant(AttrRoadStyle(), std::vector<Ogre::String>{"Urban", "Boulevard", "Rural"}, this->attributes)),
        flattenTerrainAttr(new Variant(AttrFlattenTerrain(), true, this->attributes)),
        flattenFalloffAttr(new Variant(AttrFlattenFalloff(), 8.0f, this->attributes)),
        collisionDistanceAttr(new Variant(AttrCollisionDistance(), 150.0f, this->attributes)),
        generateBtn(new Variant(AttrGenerate(), Ogre::String("Generate Now"), this->attributes)),
        clearBtn(new Variant(AttrClear(), Ogre::String("Clear"), this->attributes)),
        generateBuildingsBtn(new Variant(AttrGenerateBuildings(), Ogre::String("Generate Buildings"), this->attributes)),
        editModeAttr(new Variant(AttrEditMode(), std::vector<Ogre::String>{"Object", "Segment"}, this->attributes)),
        districtCountAttr(new Variant(AttrDistrictCount(), 9u, this->attributes)),
        selectedBuildingIdx(-1),
        isSelected(false),
        selOverlayObject(nullptr),
        selOverlayNode(nullptr),
        cityFrame(Ogre::Quaternion::IDENTITY),
        planetTerraComponent(nullptr),
        planetCenter(Ogre::Vector3::ZERO),
        planetOrientation(Ogre::Quaternion::IDENTITY),
        planetScale(Ogre::Vector3::UNIT_SCALE),
        planetRadius(0.0f),
        occupancyPlanetId(0ul),
        occupancyRoadSegmentCount(-1),
        occupancyCheckTimer(0.0f),
        planetInfraValid(false),
        buildingCanonicalPass(false),
        tilePlanetId(0ul),
        tileRadiusLocal(0.0f),
        tileAverageScale(1.0f),
        tileScanTimer(0.0f),
        tileMeshCounter(0u),
        tilesPerFaceCurrent(0),
        isTranslatingBuilding(false),
        isEditorMeshModifyMode(false)
    {
        this->generateBtn->addUserData(GameObject::AttrActionExec());
        this->generateBtn->addUserData(GameObject::AttrActionExecId(), ActionGenerate());
        this->clearBtn->addUserData(GameObject::AttrActionExec());
        this->clearBtn->addUserData(GameObject::AttrActionExecId(), ActionClear());
        this->generateBuildingsBtn->addUserData(GameObject::AttrActionExec());
        this->generateBuildingsBtn->addUserData(GameObject::AttrActionExecId(), ActionGenerateBuildings());

        this->cityBoundsAttr->setDescription("World-space XZ footprint (minX, minZ, maxX, maxZ). Centre the GameObject inside this area.");
        this->masterSeedAttr->setDescription("Master seed. Same seed + same parameters = identical city.");
        this->masterSeedAttr->setConstraints(0u, 999999u);

        this->roadVarianceAttr
            ->setDescription("Road variance [0..0.5]: 0 = straight grid. Higher values add organic curves by routing each segment through a slightly offset midpoint. Each inner road is split into two sub-segments through that midpoint.");
        this->roadVarianceAttr->setConstraints(0.0f, 0.5f);
        this->blockSizeAttr->setDescription("Road-centre-to-road-centre block pitch in meters. Typical: 30-80m.");
        this->blockSizeAttr->setConstraints(10.f, 200.f);
        this->roadWidthAttr->setDescription("Drivable road half-width in meters. Default 6m.");
        this->roadWidthAttr->setConstraints(2.f, 20.f);
        this->sidewalkWidthAttr->setDescription("Setback between road edge and building face in meters.");
        this->sidewalkWidthAttr->setConstraints(0.f, 10.f);
        this->curbHeightAttr->setDescription("Kerb strip height in meters. 0 = no kerb.");
        this->curbHeightAttr->setConstraints(0.f, 1.f);
        this->generateRoadsAttr->setDescription("Generate internal road-strip geometry.");

        this->roadDatablockAttr->setDescription("PBS datablock for the road surface.");
        this->roadDatablockAttr->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");

        this->curbDatablockAttr->setDescription("PBS datablock for the kerb/curb strip.");
        this->curbDatablockAttr->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");

        this->roadComponentIdAttr->setDescription("ID of an existing ProceduralRoadComponent to connect to the city. '0' = none.");
        this->roadConnectionAtStartAttr->setDescription("Connect at road START (true) or END (false). Use false when road was drawn toward the city.");
        this->districtCountAttr->setDescription("Number of city districts. Each controls height range, density, and material variety.");
        this->districtCountAttr->addUserData(GameObject::AttrActionNeedRefresh());
        this->districtCountAttr->addUserData(GameObject::AttrActionSeparator());
        this->doorDatablockAttr->setDescription("PBS datablock for house doors. Shared by all buildings. Default placeholder: 'city_door_01'.");
        this->doorDatablockAttr->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");

        this->garageDatablockAttr->setDescription("PBS datablock for garage doors (placed on some residential buildings as an attached garage cube). Default: 'city_garage_01'.");
        this->garageDatablockAttr->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");

        this->gradientAlignmentAttr->setDescription("Planet mode: tilt buildings so their local Y axis aligns with the radial planet direction.\n"
                                                    "The planet is found automatically (the PlanetTerraComponent whose surface is nearest to the city node),\n"
                                                    "its centre, radius and surface are taken from it. Heights are read directly from the planet surface (no raycasts),\n"
                                                    "lots beyond the planet horizon of the city frame stay empty.");
        this->buildingCollisionAttr->setDescription("If true, a Newton TreeCollision is built over all buildings (needs a PhysicsArtifactComponent). "
                                                    "For big cities this takes long; switch it off while designing the layout. "
                                                    "Planet mode: the collision ring around the camera (see Collision Distance) instead, no PhysicsArtifactComponent needed.");
        this->coverageAngleAttr->setDescription("Planet mode (Gradient Alignment on): angle in degrees around the city node direction that the city covers. 180 = the whole globe.\n"
                                                "The city is laid out on an equal-angle cube sphere: the streets are great circles, Block Size is the street pitch, at the 8 cube corners plazas appear.\n"
                                                "0 = the old flat grid on the tangent plane with City Bounds.");
        this->coverageAngleAttr->setConstraints(0.0f, 180.0f);
        this->buildLayerMaskAttr->setDescription("Planet mode: build rule per blend layer of the planet (x = R earth, y = G grass, z = B sand, w = A rock).\n"
                                                 "Value > 0: at least this weight of the layer is needed. Value < 0: at most 1 + value of the layer is allowed (-1 = forbidden, -0.5 = at most half).\n"
                                                 "0 = the layer does not matter. Example 0 -0.5 0 0: no buildings on meadows. Blocks without any buildable lot stay open (parks), foliage grows there.\n"
                                                 "The forbidding rules (< 0) also stop streets and plazas: with 0 -0.5 0 0 the meadows stay completely free of the city.");
        this->maxBuildSlopeAttr->setDescription("Planet mode: no building on ground steeper than this (degrees). The lot centre and its four corners are tested.");
        this->maxBuildSlopeAttr->setConstraints(0.0f, 90.0f);
        this->maxRoadSlopeAttr->setDescription("Planet mode: streets are interrupted where the ground is steeper than this (degrees).");
        this->maxRoadSlopeAttr->setConstraints(0.0f, 90.0f);
        this->avoidWaterAttr->setDescription("Planet mode: no buildings and no streets below the sea level of an activated PlanetOceanComponent on the planet.");
        this->tileSizeAttr->setDescription("Planet mode: edge length of one streamed city tile in metres. Each tile hangs below the planet node and moves with it.");
        this->tileSizeAttr->setConstraints(16.0f, 2048.0f);
        this->lod0DistanceAttr->setDescription("Planet mode: tiles closer to the camera than this (metres) are shown in full detail (windows, doors, garages, sidewalks) and cast shadows.");
        this->lod0DistanceAttr->setConstraints(0.0f, 100000.0f);
        this->lod1DistanceAttr->setDescription("Planet mode: tiles closer than this (metres) are shown as boxes with roofs and streets. Farther tiles up to the planet horizon are plain boxes, "
                                               "tiles behind the horizon are not created at all.");
        this->lod1DistanceAttr->setConstraints(0.0f, 100000.0f);
        this->tilesPerFrameAttr->setDescription("Planet mode: at most this many tiles are built per frame, the nearest first. Higher = the city appears faster, lower = smoother frame rate.");
        this->tilesPerFrameAttr->setConstraints(1u, 64u);
        this->maxVisibleDistanceAttr->setDescription("Planet mode: tiles farther from the camera than this (metres) are removed. When flying away from the planet the whole city disappears, "
                                                     "on approach it streams in again. 0 = only the planet horizon limits the city.");
        this->maxVisibleDistanceAttr->setConstraints(0.0f, 1000000.0f);
        this->roadStyleAttr->setDescription("Planet mode street cross-section. Urban: road, kerbs, sidewalks. Boulevard: two carriageways with a raised median and wider sidewalks. "
                                            "Rural: no kerbs, flat shoulders at road level. Road Datablock is used for the road, Curb Datablock for sidewalks, median and shoulders. "
                                            "Press Generate Now after a change.");
        this->flattenTerrainAttr->setDescription("Planet mode: the planet LOD terrain under streets, plazas and buildings is levelled to the editor surface the city was built on "
                                                 "(no detail noise, no craters there), so in the game the terrain never covers streets. Takes effect immediately.");
        this->flattenFalloffAttr->setDescription("Metres beyond streets and buildings over which the levelled ground blends back into the natural terrain.");
        this->flattenFalloffAttr->setConstraints(0.0f, 200.0f);
        this->collisionDistanceAttr->setDescription("Planet mode, while the game runs: tiles closer to the camera than this (metres) get a static collision of their buildings "
                                                    "(box + roof) and streets. Built while the planet stands still (landed), removed when it moves. 0 = no collision. Needs Building Collision.");
        this->collisionDistanceAttr->setConstraints(0.0f, 2000.0f);
        this->generateGarageAttr->setDescription("If true, ~30% of Residential and Mixed buildings get an attached garage on their right face.  Disable to build a city without garages.");

        this->generateBtn->setDescription("Generate or regenerate the entire city. Cache is invalidated and rewritten.");
        this->clearBtn->setDescription("Clear all city geometry and delete the cache file.");
        this->generateBuildingsBtn->setDescription("Regenerate ONLY building geometry — roads and their mesh are left completely unchanged.\n"
                                                   "Workflow: draw custom roads with ProceduralRoadComponent → press this button to fill the city.\n"
                                                   "cityOrigin is captured from the road component's current SceneNode so buildings align exactly with roads.");
        this->editModeAttr->setDescription("Object: standard camera/transform mode.\n"
                                           "Segment: left-click a building to select it (highlighted in log), press X to delete it.\n"
                                           "Ctrl+Z to undo a deletion. Use this to remove buildings placed on roads or in undesired spots.");
        this->editModeAttr->addUserData(GameObject::AttrActionNoUndo());

        this->setDistrictCount(9u);
    }

    ProceduralCityComponent::~ProceduralCityComponent()
    {
    }

    // =========================================================================
    // Lifecycle
    // =========================================================================

    bool ProceduralCityComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        this->cityLoadedFromScene = true;

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCityBounds())
        {
            this->cityBoundsAttr->setValue(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrMasterSeed())
        {
            this->masterSeedAttr->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 42u));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBlockSize())
        {
            this->blockSizeAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 40.f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrRoadWidth())
        {
            this->roadWidthAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 6.f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrRoadVariance())
        {
            this->roadVarianceAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSidewalkWidth())
        {
            this->sidewalkWidthAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 2.f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCurbHeight())
        {
            this->curbHeightAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.15f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrGenerateRoads())
        {
            this->generateRoadsAttr->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrRoadDatablock())
        {
            this->roadDatablockAttr->setValue(XMLConverter::getAttrib(propertyElement, "data", "city_road_01"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCurbDatablock())
        {
            this->curbDatablockAttr->setValue(XMLConverter::getAttrib(propertyElement, "data", "city_curb_01"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDoorDatablock())
        {
            this->doorDatablockAttr->setValue(XMLConverter::getAttrib(propertyElement, "data", "city_door_01"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrGarageDatablock())
        {
            this->garageDatablockAttr->setValue(XMLConverter::getAttrib(propertyElement, "data", "city_garage_01"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrGenerateGarage())
        {
            this->generateGarageAttr->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrGradientAlignment())
        {
            this->gradientAlignmentAttr->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBuildingCollision())
        {
            this->buildingCollisionAttr->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCoverageAngle())
        {
            this->coverageAngleAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 30.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBuildLayerMask())
        {
            this->buildLayerMaskAttr->setValue(XMLConverter::getAttribVector4(propertyElement, "data", Ogre::Vector4::ZERO));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrMaxBuildSlope())
        {
            this->maxBuildSlopeAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 25.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrMaxRoadSlope())
        {
            this->maxRoadSlopeAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 30.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrAvoidWater())
        {
            this->avoidWaterAttr->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrTileSize())
        {
            this->tileSizeAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 128.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLod0Distance())
        {
            this->lod0DistanceAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 300.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLod1Distance())
        {
            this->lod1DistanceAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1000.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrTilesPerFrame())
        {
            this->tilesPerFrameAttr->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 4u));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrMaxVisibleDistance())
        {
            this->maxVisibleDistanceAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 3000.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrRoadStyle())
        {
            this->roadStyleAttr->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "Urban"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrFlattenTerrain())
        {
            this->flattenTerrainAttr->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrFlattenFalloff())
        {
            this->flattenFalloffAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 8.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCollisionDistance())
        {
            this->collisionDistanceAttr->setValue(XMLConverter::getAttribReal(propertyElement, "data", 150.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrRoadComponentId())
        {
            this->roadComponentIdAttr->setValue(XMLConverter::getAttrib(propertyElement, "data", "0"));
            this->roadComponentId = static_cast<unsigned long>(std::strtoul(this->roadComponentIdAttr->getString().c_str(), nullptr, 10));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrRoadConnectionAtStart())
        {
            this->roadConnectionAtStartAttr->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            this->roadConnectionAtStart = this->roadConnectionAtStartAttr->getBool();
            propertyElement = propertyElement->next_sibling("property");
        }

        unsigned int count = 1u;
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDistrictCount())
        {
            count = XMLConverter::getAttribUnsignedInt(propertyElement, "data", 1u);
            this->districtCountAttr->setValue(count);
            propertyElement = propertyElement->next_sibling("property");
        }
        this->setDistrictCount(count);

        for (unsigned int i = 0; i < count; ++i)
        {
            Ogre::String idx = Ogre::StringConverter::toString(i);

            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDistrictName() + idx)
            {
                this->setDistrictName(i, XMLConverter::getAttrib(propertyElement, "data", "District"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDistrictType() + idx)
            {
                this->setDistrictType(i, XMLConverter::getAttrib(propertyElement, "data", "Residential_Low"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDistrictMinHeight() + idx)
            {
                this->setDistrictMinHeight(i, XMLConverter::getAttribReal(propertyElement, "data", 4.f));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDistrictMaxHeight() + idx)
            {
                this->setDistrictMaxHeight(i, XMLConverter::getAttribReal(propertyElement, "data", 9.f));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDistrictMinFootprint() + idx)
            {
                this->setDistrictMinFootprint(i, XMLConverter::getAttribVector2(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDistrictMaxFootprint() + idx)
            {
                this->setDistrictMaxFootprint(i, XMLConverter::getAttribVector2(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDistrictDensity() + idx)
            {
                this->setDistrictDensity(i, XMLConverter::getAttribReal(propertyElement, "data", 0.85f));
                propertyElement = propertyElement->next_sibling("property");
            }
            for (unsigned int v = 0; v < 6u; ++v)
            {
                Ogre::String key = AttrDistrictFaceDatablock() + idx + "_" + Ogre::StringConverter::toString(v);
                if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == key)
                {
                    this->setDistrictFaceDatablock(i, v, XMLConverter::getAttrib(propertyElement, "data"));
                    propertyElement = propertyElement->next_sibling("property");
                }
            }
            for (unsigned int v = 0; v < 3u; ++v)
            {
                Ogre::String key = AttrDistrictRoofDatablock() + idx + "_" + Ogre::StringConverter::toString(v);
                if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == key)
                {
                    this->setDistrictRoofDatablock(i, v, XMLConverter::getAttrib(propertyElement, "data"));
                    propertyElement = propertyElement->next_sibling("property");
                }
            }
            for (unsigned int v = 0; v < 4u; ++v)
            {
                Ogre::String key = AttrDistrictWindowDatablock() + idx + "_" + Ogre::StringConverter::toString(v);
                if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == key)
                {
                    this->setDistrictWindowDatablock(i, v, XMLConverter::getAttrib(propertyElement, "data"));
                    propertyElement = propertyElement->next_sibling("property");
                }
            }
            for (unsigned int v = 0; v < 2u; ++v)
            {
                Ogre::String key = AttrDistrictTrimDatablock() + idx + "_" + Ogre::StringConverter::toString(v);
                if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == key)
                {
                    this->setDistrictTrimDatablock(i, v, XMLConverter::getAttrib(propertyElement, "data"));
                    propertyElement = propertyElement->next_sibling("property");
                }
                if (v == 1)
                {
                    this->districtTrimDbAttrs[i][v]->addUserData(GameObject::AttrActionSeparator());
                }
            }
        }

        return true;
    }

    bool ProceduralCityComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralCityComponent] postInit for: " + this->gameObjectPtr->getName());

        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralCityComponent::handleComponentManuallyDeleted), EventDataDeleteComponent::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralCityComponent::handleMeshModifyMode), NOWA::EventDataEditorMode::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralCityComponent::handleGameObjectSelected), NOWA::EventDataGameObjectSelected::getStaticEventType());

        this->gameObjectPtr->changeCategory("City");

        this->groundQuery = this->gameObjectPtr->getSceneManager()->createRayQuery(Ogre::Ray(), AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId("All-Road"));
        this->groundQuery->setSortByDistance(true);
        this->groundPlane = Ogre::Plane(Ogre::Vector3::UNIT_Y, 0.0f);

        // this->gameObjectPtr->setAttributePosition(Ogre::Vector3::ZERO);

        this->createSelectionOverlay();

        const auto& physicsArtifactCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsArtifactComponent>());
        if (physicsArtifactCompPtr)
        {
            this->physicsArtifactComponent = physicsArtifactCompPtr.get();
        }

        // ---- Create or reconnect the CityRoads child GameObject ---------------
        // Roads live on their own GO so each can carry an independent
        // PhysicsArtifactComponent (a GO may have only one Ogre::Item).
        // Pattern mirrors UniversumComponent::createPlanet().
        //
        // Reconnect path (scene loaded from disk):
        //   roadComponentId > 0 → the CityRoads GO was saved with the scene.
        //   findRoadComponent() will find it once the scene finishes parsing.
        //   We don't re-create here to avoid duplicates on load.
        //
        // First-time / cleared path (roadComponentId == 0):
        //   Create a new GO named "CityRoads_<ownerId>", add PRC to it,
        //   call postInit, then store its ID in roadComponentId so it's
        //   persisted on the next scene save.
        if (0ul == this->roadComponentId)
        {
            Ogre::SceneManager* sm = this->gameObjectPtr->getSceneManager();

            Ogre::String roadsName = "CityRoads_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
            AppStateManager::getSingletonPtr()->getGameObjectController()->getValidatedGameObjectName(roadsName);

            Ogre::SceneNode* roadsNode = sm->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_DYNAMIC);
            roadsNode->setName(roadsName);
            roadsNode->setPosition(this->gameObjectPtr->getSceneNode()->_getDerivedPosition());

            GameObjectPtr roadsGo = GameObjectFactory::getInstance()->createGameObject(sm, roadsNode, nullptr, NOWA::ITEM, NOWA::makeUniqueID());

            if (nullptr != roadsGo)
            {
                auto prcRaw = GameObjectFactory::getInstance()->createComponentDeferred(roadsGo, ProceduralRoadComponent::getStaticClassName());

                if (nullptr != prcRaw)
                {
                    // Forward datablock settings from city attributes to the PRC
                    prcRaw->getAttribute(ProceduralRoadComponent::AttrCenterDatablock())->setValue(this->roadDatablockAttr->getString());
                    prcRaw->getAttribute(ProceduralRoadComponent::AttrEdgeDatablock())->setValue(this->curbDatablockAttr->getString());
                    // Adapt uv tiling!
                    prcRaw->getAttribute(ProceduralRoadComponent::AttrCenterUVTiling())->setValue(Ogre::Vector2(2.0f, 5.0f));
                    prcRaw->postInit();
                    // Road would go to mesh modify mode automatically after post init, but for city generation, that is bad, because the designer then has to click 2x escape to go back to place mode
                    boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(NOWA::EditorManager::EDITOR_PLACE_MODE));
                    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
                }

                this->roadComponentId = roadsGo->getId();
                this->roadComponentIdAttr->setValue(Ogre::StringConverter::toString(this->roadComponentId));

                // Remove the old ProceduralRoadComponent from the city GO if one was
                // left there from before this refactor.  Roads now live exclusively on
                // CityRoads_N — the city GO must be free so PhysicsArtifactComponent
                // can apply to buildings only.
                auto oldPrc = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<ProceduralRoadComponent>());
                if (nullptr != oldPrc)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Removing legacy ProceduralRoadComponent "
                                                                                        "from city GO — roads have been migrated to CityRoads GO.");
                    this->gameObjectPtr->deleteComponent<ProceduralRoadComponent>(oldPrc->getIndex());
                }

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[ProceduralCityComponent] Created CityRoads GO '" + roadsName + "' (id=" + Ogre::StringConverter::toString(this->roadComponentId) + ") with ProceduralRoadComponent.");
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] WARNING: failed to create CityRoads GO.");
            }
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] CityRoads GO id=" + Ogre::StringConverter::toString(this->roadComponentId) + " will be reconnected after scene is parsed.");
        }

        if (true == this->cityLoadedFromScene)
        {
            // Loaded from a saved scene is NOT regenerated here.
            // postInit() runs once per GameObject during scene load, but other
            // GameObjects (e.g. obstacles like Wall_0, container_0) may not have
            // completed their own postInit() yet, so their category bits are not
            // guaranteed to be registered in the scene query structures. Querying
            // isCategoryAllowed() here can silently find no obstacles -- foliage
            // gets placed right through buildings.
            //
            // lateInit() (below) is called once, after EVERY GameObject in the
            // scene has finished postInit() -- see DotSceneImportModule::
            // postInitData(). That is the correct, safe point to regenerate
            this->cityLoadedFromScene = false;
            AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralCityComponent::handleSceneParsed), EventDataSceneParsed::getStaticEventType());
        }

        return true;
    }

    void ProceduralCityComponent::handleSceneParsed(NOWA::EventDataPtr eventData)
    {
        this->loadOrGenerateCity();
    }

    bool ProceduralCityComponent::connect(void)
    {
        GameObjectComponent::connect();
        return true;
    }

    bool ProceduralCityComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();
        // The collision ring only exists while the game runs
        this->destroyPlanetCollision();
        return true;
    }

    GameObjectCompPtr ProceduralCityComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return GameObjectCompPtr();
    }

    bool ProceduralCityComponent::onCloned(void)
    {
        return true;
    }

    void ProceduralCityComponent::onAddComponent(void)
    {
    }

    void ProceduralCityComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralCityComponent::handleSceneParsed), EventDataSceneParsed::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralCityComponent::handleComponentManuallyDeleted), EventDataDeleteComponent::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralCityComponent::handleMeshModifyMode), NOWA::EventDataEditorMode::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralCityComponent::handleGameObjectSelected), NOWA::EventDataGameObjectSelected::getStaticEventType());

        this->removeInputListener();
        this->destroySelectionOverlay();

        this->clearCity(false);

        // Destroy the CityRoads child GO we created in postInit.
        // Do this AFTER clearCity so the road component is still alive
        // when clearAllSegments / destroyRoadMesh are called during clearCity.
        if (this->roadComponentId != 0ul)
        {
            AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObject(this->roadComponentId);
            this->roadComponentId = 0ul;
            this->roadComponentIdAttr->setValue(Ogre::String("0"));
        }

        if (this->groundQuery)
        {
            auto* q = this->groundQuery;
            GraphicsModule::getInstance()->enqueueAndWait(
                [this, q]()
                {
                    this->gameObjectPtr->getSceneManager()->destroyQuery(q);
                },
                "ProceduralCityComponent::DestroyQuery");
            this->groundQuery = nullptr;
        }

        this->physicsArtifactComponent = nullptr;
    }

    void ProceduralCityComponent::onOtherComponentRemoved(unsigned int index)
    {
        if (nullptr != this->physicsArtifactComponent && index == this->physicsArtifactComponent->getIndex())
        {
            this->physicsArtifactComponent = nullptr;
        }
    }

    void ProceduralCityComponent::onOtherComponentAdded(unsigned int index)
    {
    }

    void ProceduralCityComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // Planet layout: tiles around the camera are built / swapped / removed, in the editor and in the game
        this->updatePlanetTileStreaming(dt);

        // The CityRoads game object loads its road mesh on its own after the scene is parsed, possibly after this city registered its
        // occupied areas. About once per second the road segment count is compared and the areas are registered again when it changed.
        if (0ul == this->occupancyPlanetId)
        {
            return;
        }
        this->occupancyCheckTimer += dt;
        if (this->occupancyCheckTimer < 1.0f)
        {
            return;
        }
        this->occupancyCheckTimer = 0.0f;

        ProceduralRoadComponent* roadComp = this->findRoadComponent();
        const int segmentCount = nullptr != roadComp ? roadComp->getSegmentCount() : 0;
        if (segmentCount != this->occupancyRoadSegmentCount)
        {
            this->updatePlanetInfo();
            this->updatePlanetOccupancy();
        }
    }

    // =========================================================================
    // actualizeValue
    // =========================================================================

    void ProceduralCityComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (AttrCityBounds() == attribute->getName())
        {
            this->setCityBounds(attribute->getVector4());
        }
        else if (AttrMasterSeed() == attribute->getName())
        {
            this->setMasterSeed(attribute->getUInt());
        }
        else if (AttrBlockSize() == attribute->getName())
        {
            this->setBlockSize(attribute->getReal());
        }
        else if (AttrRoadWidth() == attribute->getName())
        {
            this->setRoadWidth(attribute->getReal());
        }
        else if (AttrSidewalkWidth() == attribute->getName())
        {
            this->setSidewalkWidth(attribute->getReal());
        }
        else if (AttrCurbHeight() == attribute->getName())
        {
            this->setCurbHeight(attribute->getReal());
        }
        else if (AttrGenerateRoads() == attribute->getName())
        {
            this->setGenerateRoads(attribute->getBool());
        }
        else if (AttrRoadDatablock() == attribute->getName())
        {
            this->setRoadDatablock(attribute->getString());
        }
        else if (AttrCurbDatablock() == attribute->getName())
        {
            this->setCurbDatablock(attribute->getString());
        }
        else if (AttrDoorDatablock() == attribute->getName())
        {
            this->setDoorDatablock(attribute->getString());
        }
        else if (AttrGarageDatablock() == attribute->getName())
        {
            this->setGarageDatablock(attribute->getString());
        }
        else if (AttrGenerateGarage() == attribute->getName())
        {
            this->generateGarageAttr->setValue(attribute->getBool());
        }
        else if (AttrGradientAlignment() == attribute->getName())
        {
            this->gradientAlignmentAttr->setValue(attribute->getBool());
        }
        else if (AttrBuildingCollision() == attribute->getName())
        {
            this->buildingCollisionAttr->setValue(attribute->getBool());
        }
        else if (AttrCoverageAngle() == attribute->getName())
        {
            this->setCoverageAngle(attribute->getReal());
        }
        else if (AttrBuildLayerMask() == attribute->getName())
        {
            this->setBuildLayerMask(attribute->getVector4());
        }
        else if (AttrMaxBuildSlope() == attribute->getName())
        {
            this->setMaxBuildSlope(attribute->getReal());
        }
        else if (AttrMaxRoadSlope() == attribute->getName())
        {
            this->setMaxRoadSlope(attribute->getReal());
        }
        else if (AttrAvoidWater() == attribute->getName())
        {
            this->setAvoidWater(attribute->getBool());
        }
        else if (AttrTileSize() == attribute->getName())
        {
            this->setTileSize(attribute->getReal());
        }
        else if (AttrLod0Distance() == attribute->getName())
        {
            this->setLod0Distance(attribute->getReal());
        }
        else if (AttrLod1Distance() == attribute->getName())
        {
            this->setLod1Distance(attribute->getReal());
        }
        else if (AttrTilesPerFrame() == attribute->getName())
        {
            this->setTilesPerFrame(attribute->getUInt());
        }
        else if (AttrMaxVisibleDistance() == attribute->getName())
        {
            this->setMaxVisibleDistance(attribute->getReal());
        }
        else if (AttrRoadStyle() == attribute->getName())
        {
            this->setRoadStyle(attribute->getListSelectedValue());
        }
        else if (AttrFlattenTerrain() == attribute->getName())
        {
            this->setFlattenTerrain(attribute->getBool());
        }
        else if (AttrFlattenFalloff() == attribute->getName())
        {
            this->setFlattenFalloff(attribute->getReal());
        }
        else if (AttrCollisionDistance() == attribute->getName())
        {
            this->setCollisionDistance(attribute->getReal());
        }
        else if (AttrEditMode() == attribute->getName())
        {
            this->editModeAttr->setListSelectedValue(attribute->getListSelectedValue());
            this->updateModificationState();
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralCityComponent] EditMode changed to: " + attribute->getListSelectedValue());
            boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(NOWA::EditorManager::EDITOR_MESH_MODIFY_MODE, this->gameObjectPtr->getId(), ProceduralCityComponent::getStaticClassName()));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
        }
        else if (AttrRoadComponentId() == attribute->getName())
        {
            this->setRoadComponentId(static_cast<unsigned long>(std::strtoul(attribute->getString().c_str(), nullptr, 10)));
        }
        else if (AttrRoadConnectionAtStart() == attribute->getName())
        {
            this->setRoadConnectionAtStart(attribute->getBool());
        }
        else if (AttrDistrictCount() == attribute->getName())
        {
            this->setDistrictCount(attribute->getUInt());
        }
        else
        {
            for (unsigned int i = 0; i < static_cast<unsigned int>(this->districts.size()); ++i)
            {
                Ogre::String idx = Ogre::StringConverter::toString(i);
                if (AttrDistrictName() + idx == attribute->getName())
                {
                    this->setDistrictName(i, attribute->getString());
                }
                else if (AttrDistrictType() + idx == attribute->getName())
                {
                    this->setDistrictType(i, attribute->getString());
                }
                else if (AttrDistrictMinHeight() + idx == attribute->getName())
                {
                    this->setDistrictMinHeight(i, attribute->getReal());
                }
                else if (AttrDistrictMaxHeight() + idx == attribute->getName())
                {
                    this->setDistrictMaxHeight(i, attribute->getReal());
                }
                else if (AttrDistrictMinFootprint() + idx == attribute->getName())
                {
                    this->setDistrictMinFootprint(i, attribute->getVector2());
                }
                else if (AttrDistrictMaxFootprint() + idx == attribute->getName())
                {
                    this->setDistrictMaxFootprint(i, attribute->getVector2());
                }
                else if (AttrDistrictDensity() + idx == attribute->getName())
                {
                    this->setDistrictDensity(i, attribute->getReal());
                }
                else
                {
                    for (unsigned int v = 0; v < 6u; ++v)
                    {
                        if (AttrDistrictFaceDatablock() + idx + "_" + Ogre::StringConverter::toString(v) == attribute->getName())
                        {
                            this->setDistrictFaceDatablock(i, v, attribute->getString());
                        }
                    }
                    for (unsigned int v = 0; v < 3u; ++v)
                    {
                        if (AttrDistrictRoofDatablock() + idx + "_" + Ogre::StringConverter::toString(v) == attribute->getName())
                        {
                            this->setDistrictRoofDatablock(i, v, attribute->getString());
                        }
                        if (AttrDistrictWindowDatablock() + idx + "_" + Ogre::StringConverter::toString(v) == attribute->getName())
                        {
                            this->setDistrictWindowDatablock(i, v, attribute->getString());
                        }
                    }
                    for (unsigned int v = 0; v < 2u; ++v)
                    {
                        if (AttrDistrictTrimDatablock() + idx + "_" + Ogre::StringConverter::toString(v) == attribute->getName())
                        {
                            this->setDistrictTrimDatablock(i, v, attribute->getString());
                        }
                    }
                }
            }
        }
    }

    // =========================================================================
    // writeXML
    // =========================================================================

    void ProceduralCityComponent::writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        rapidxml::xml_node<>* propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrCityBounds())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->cityBoundsAttr->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrMasterSeed())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->masterSeedAttr->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrBlockSize())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->blockSizeAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrRoadWidth())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->roadWidthAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrRoadVariance())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->roadVarianceAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrSidewalkWidth())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->sidewalkWidthAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrCurbHeight())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->curbHeightAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrGenerateRoads())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->generateRoadsAttr->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrRoadDatablock())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->roadDatablockAttr->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrCurbDatablock())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->curbDatablockAttr->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDoorDatablock())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->doorDatablockAttr->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrGarageDatablock())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->garageDatablockAttr->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrGenerateGarage())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->generateGarageAttr->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrGradientAlignment())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->gradientAlignmentAttr->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrBuildingCollision())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->buildingCollisionAttr->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrCoverageAngle())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->coverageAngleAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrBuildLayerMask())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->buildLayerMaskAttr->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrMaxBuildSlope())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxBuildSlopeAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrMaxRoadSlope())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxRoadSlopeAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrAvoidWater())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->avoidWaterAttr->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrTileSize())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->tileSizeAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrLod0Distance())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lod0DistanceAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrLod1Distance())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lod1DistanceAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrTilesPerFrame())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->tilesPerFrameAttr->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrMaxVisibleDistance())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxVisibleDistanceAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrRoadStyle())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->roadStyleAttr->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrFlattenTerrain())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->flattenTerrainAttr->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrFlattenFalloff())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->flattenFalloffAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrCollisionDistance())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->collisionDistanceAttr->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrRoadComponentId())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->roadComponentIdAttr->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrRoadConnectionAtStart())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->roadConnectionAtStartAttr->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(rapidxml::node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDistrictCount())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, static_cast<unsigned int>(this->districts.size()))));
        propertiesXML->append_node(propertyXML);

        for (unsigned int i = 0; i < static_cast<unsigned int>(this->districts.size()); ++i)
        {
            Ogre::String idx = Ogre::StringConverter::toString(i);

            propertyXML = doc.allocate_node(rapidxml::node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDistrictName() + idx)));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->getDistrictName(i))));
            propertiesXML->append_node(propertyXML);

            propertyXML = doc.allocate_node(rapidxml::node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDistrictType() + idx)));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->getDistrictType(i))));
            propertiesXML->append_node(propertyXML);

            propertyXML = doc.allocate_node(rapidxml::node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDistrictMinHeight() + idx)));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->getDistrictMinHeight(i))));
            propertiesXML->append_node(propertyXML);

            propertyXML = doc.allocate_node(rapidxml::node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDistrictMaxHeight() + idx)));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->getDistrictMaxHeight(i))));
            propertiesXML->append_node(propertyXML);

            propertyXML = doc.allocate_node(rapidxml::node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDistrictMinFootprint() + idx)));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->getDistrictMinFootprint(i))));
            propertiesXML->append_node(propertyXML);

            propertyXML = doc.allocate_node(rapidxml::node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDistrictMaxFootprint() + idx)));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->getDistrictMaxFootprint(i))));
            propertiesXML->append_node(propertyXML);

            propertyXML = doc.allocate_node(rapidxml::node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDistrictDensity() + idx)));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->getDistrictDensity(i))));
            propertiesXML->append_node(propertyXML);

            for (unsigned int v = 0; v < 6u; ++v)
            {
                propertyXML = doc.allocate_node(rapidxml::node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
                propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDistrictFaceDatablock() + idx + "_" + Ogre::StringConverter::toString(v))));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->getDistrictFaceDatablock(i, v))));
                propertiesXML->append_node(propertyXML);
            }
            for (unsigned int v = 0; v < 3u; ++v)
            {
                propertyXML = doc.allocate_node(rapidxml::node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
                propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDistrictRoofDatablock() + idx + "_" + Ogre::StringConverter::toString(v))));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->getDistrictRoofDatablock(i, v))));
                propertiesXML->append_node(propertyXML);
            }
            for (unsigned int v = 0; v < 3u; ++v)
            {
                propertyXML = doc.allocate_node(rapidxml::node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
                propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDistrictWindowDatablock() + idx + "_" + Ogre::StringConverter::toString(v))));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->getDistrictWindowDatablock(i, v))));
                propertiesXML->append_node(propertyXML);
            }
            for (unsigned int v = 0; v < 2u; ++v)
            {
                propertyXML = doc.allocate_node(rapidxml::node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
                propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, AttrDistrictTrimDatablock() + idx + "_" + Ogre::StringConverter::toString(v))));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->getDistrictTrimDatablock(i, v))));
                propertiesXML->append_node(propertyXML);
            }
        }
    }

    bool ProceduralCityComponent::executeAction(const Ogre::String& actionId, NOWA::Variant* attribute)
    {
        if (actionId == ActionGenerate())
        {
            this->generateCity();
            return true;
        }
        if (actionId == ActionClear())
        {
            this->clearCity(true);
            return true;
        }
        if (actionId == ActionGenerateBuildings())
        {
            this->generateBuildingsOnly();
            return true;
        }
        return false;
    }

    bool ProceduralCityComponent::canStaticAddComponent(GameObject* gameObject)
    {
        return true;
    }

    std::optional<NOWA::GameObjectTypeDescriptor> ProceduralCityComponent::getStaticTypeDescriptor()
    {
        NOWA::GameObjectTypeDescriptor desc;
        desc.type = eType::ITEM;
        desc.displayName = "City";
        desc.meshToDisplay = "Node.mesh";
        desc.needsMeshItem = true;
        desc.forceZeroTransform = false;
        // ProceduralRoadComponent is NO LONGER auto-created here.
        // Roads live on a dedicated CityRoads_N child GameObject (created in postInit).
        // This keeps the city GO free for PhysicsArtifactComponent to use the
        // building geometry Item without road mesh interference.
        desc.autoComponents = {ProceduralCityComponent::getStaticClassName()};
        return desc;
    }

    // =========================================================================
    // Generation entry points
    // =========================================================================

    void ProceduralCityComponent::generateCity(void)
    {
        if (!this->gameObjectPtr || this->districts.empty())
        {
            return;
        }
        this->clearCity(true);

        auto t0 = std::chrono::high_resolution_clock::now();
        std::vector<CityBatch> batches = this->generateCityLayout();
        if (batches.empty())
        {
            return;
        }

        auto tLayout = std::chrono::high_resolution_clock::now();
        this->saveCityDataToFile(batches);
        auto tSave = std::chrono::high_resolution_clock::now();
        if (true == this->isPlanetLayout())
        {
            // Planet layout: no unified mesh, the tiles are streamed around the camera
            batches.clear();
            this->buildPlanetTiles();
        }
        else
        {
            this->createCityOnRenderThread(std::move(batches));
        }
        this->updatePlanetOccupancy();
        this->reportOrphanCityRoads();
        auto tCreate = std::chrono::high_resolution_clock::now();
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Timing: layout total " +
                                                                                Ogre::StringConverter::toString(static_cast<Ogre::Real>(std::chrono::duration<double, std::milli>(tLayout - t0).count())) + " ms, save " +
                                                                                Ogre::StringConverter::toString(static_cast<Ogre::Real>(std::chrono::duration<double, std::milli>(tSave - tLayout).count())) + " ms, mesh + collision " +
                                                                                Ogre::StringConverter::toString(static_cast<Ogre::Real>(std::chrono::duration<double, std::milli>(tCreate - tSave).count())) + " ms");

        auto t1 = std::chrono::high_resolution_clock::now();
        double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        size_t total = 0;
        if (true == this->isPlanetLayout())
        {
            // Planet layout: the buildings are only instances, their geometry is built per tile
            total = this->storedBuildings.size();
        }
        else
        {
            for (const auto& b : this->cityBatches)
            {
                total += b.instances.size();
            }
        }
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Generated " + Ogre::StringConverter::toString(total) + " buildings in " + Ogre::StringConverter::toString(ms * 0.001) + "s");
        this->isDirty = false;
    }

    void ProceduralCityComponent::clearCity(bool deleteCacheFile)
    {
        this->destroyPlanetCollision();
        this->clearPlanetOccupancy();
        this->planetInfraValid = false;
        this->planetRoadCache = CityBatch();
        this->planetCurbCache = CityBatch();
        this->planetLayoutAreas.clear();
        this->planetDockPoints.clear();

        // Clear the CityRoads GO road network (not the city GO's PRC).
        ProceduralRoadComponent* roadCompForClear = this->findRoadComponent();
        if (nullptr != roadCompForClear)
        {
            roadCompForClear->clearAllSegments();
        }

        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                this->destroyPlanetTilesOnRenderThread();
                this->destroyCityOnRenderThread();
            },
            "ProceduralCityComponent::ClearCity");
        this->cityTiles.clear();
        this->cityTileRenders.clear();
        this->tilePlanetId = 0ul;
        this->tilesPerFaceCurrent = 0;

        if (nullptr != this->physicsArtifactComponent && nullptr != this->physicsArtifactComponent->getBody())
        {
            this->physicsArtifactComponent->destroyBody();
        }
        if (deleteCacheFile)
        {
            this->deleteCityDataFile();
        }
    }

    void ProceduralCityComponent::loadOrGenerateCity(void)
    {
        if (!this->gameObjectPtr || this->districts.empty())
        {
            return;
        }

        const auto& compPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsArtifactComponent>());
        if (compPtr)
        {
            this->physicsArtifactComponent = compPtr.get();
        }

        // Only destroy BUILDING batches here — NOT the road.
        // The road is owned and reloaded independently by ProceduralRoadComponent's
        // own handleSceneParsed. Touching it here races against that load.
        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                this->destroyCityOnRenderThread();
            },
            "ProceduralCityComponent::loadOrGenerateCity_DestroyBuildings");

        // Capture origin AND frame BEFORE loadCityDataFromFile.  The cached
        // local data was produced with the derived (radial) frame — taking
        // the raw node orientation here would glue the cached buildings to
        // the world with the WRONG frame on load.
        this->cityOrigin = this->gameObjectPtr->getSceneNode()->_getDerivedPositionUpdated();
        this->updatePlanetInfo();
        this->cityFrame = this->deriveCityFrame(this->cityOrigin, this->gameObjectPtr->getSceneNode()->_getDerivedOrientationUpdated());

        std::vector<CityBatch> batches;
        bool fromCache = this->loadCityDataFromFile(batches);

        if (false == fromCache)
        {
            // This function is ONLY ever reached via scene load
            // (handleSceneParsed) — there is no other caller. A cache miss
            // (missing file, or design parameters changed since the cache
            // was written) must NOT silently trigger a full regenerate here:
            // that used to rebuild every building from scratch (discarding
            // any Segment-mode deletions) and rebuild the whole road network
            // via live terrain raycasts at an arbitrary point during scene
            // loading. Loading now means loading, full stop — the city stays
            // exactly as it was (empty, on a genuinely first load) until the
            // designer presses "Generate Now" explicitly.
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] loadOrGenerateCity: no valid .citydata cache for '" + this->gameObjectPtr->getName() +
                                                                                    "' (missing file, or parameters changed since it was written). NOT auto-regenerating on scene load -- press 'Generate Now' to (re)build this city.");
            return;
        }

        if (true == this->isPlanetLayout())
        {
            // Planet layout: streets and plazas are not stored in the .citydata, they are built again. Then the tiles are streamed.
            batches.clear();
            this->ensurePlanetInfrastructure();
            this->buildPlanetTiles();
        }
        else
        {
            this->createCityOnRenderThread(std::move(batches));
        }
        this->updatePlanetOccupancy();
        this->reportOrphanCityRoads();
        this->isDirty = false;
    }

    // =========================================================================
    // generateBuildingsOnly
    // =========================================================================
    void ProceduralCityComponent::generateBuildingsOnly(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] generateBuildingsOnly: rebuilding BUILDINGS only, "
                                                                            "ProceduralRoadComponent mesh is untouched.");

        // Destroy old building batches on the render thread.
        // ProceduralRoadComponent owns its own Ogre::Item — destroyCityOnRenderThread()
        // ONLY removes city batch items (buildings), NOT the road component's mesh.
        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                this->destroyCityOnRenderThread();
            },
            "ProceduralCityComponent::GenerateBuildingsOnly");

        // Capture position and DERIVE the frame — same
        // helper as generateCityLayout and loadOrGenerateCity, so all three
        // entry points agree on the frame for the same node transform.
        this->cityOrigin = this->gameObjectPtr->getSceneNode()->_getDerivedPositionUpdated();
        this->updatePlanetInfo();
        this->cityFrame = this->deriveCityFrame(this->cityOrigin, this->gameObjectPtr->getSceneNode()->_getDerivedOrientationUpdated());

        // Keep organicRoadSegs from the previous organic generation.
        // When the designer uses "Generate Buildings", roads stay as-is and we want
        // building placement to respect those road positions.  If roads were built
        // organically, the stored segments are still valid exclusion zones.
        // Only clear them if no organic segments exist (grid-mode or first run).
        // organicRoadSegs is NOT cleared here — we intentionally preserve it.

        // Generate building layout (skip road build)
        std::vector<CityBatch> batches = this->generateCityLayout(true /*skipRoads*/);

        // Persist to cache and create GPU meshes
        this->saveCityDataToFile(batches);
        if (true == this->isPlanetLayout())
        {
            batches.clear();
            this->buildPlanetTiles();
        }
        else
        {
            GraphicsModule::getInstance()->enqueueAndWait(
                [this, batches]() mutable
                {
                    this->createCityOnRenderThread(std::move(batches));
                },
                "ProceduralCityComponent::CreateBuildingsOnly");
        }
        this->updatePlanetOccupancy();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] generateBuildingsOnly: done.");
    }

    // =========================================================================
    // generateCityLayout — logic thread
    // skipRoads: when true, skips buildCityRoadNetwork() (roads stay untouched).
    //
    //   Coordinate contract:
    //   cityBounds/grid/blocks/lots are LOCAL coordinates around the GameObject
    //   node.  cityOrigin/cityFrame are captured ONCE, up front, from the node
    //   AS PLACED BY THE USER, and are the single local->world mapping for the
    //   whole generation (ground raycasts, road endpoints, final cityNode).
    // =========================================================================

    std::vector<CityBatch> ProceduralCityComponent::generateCityLayout(bool skipRoads)
    {
        const Ogre::Vector4 bounds = this->cityBoundsAttr->getVector4();
        const Ogre::Real minX = bounds.x;
        const Ogre::Real minZ = bounds.y;
        const Ogre::Real maxX = bounds.z;
        const Ogre::Real maxZ = bounds.w;
        const Ogre::Real blockSz = this->blockSizeAttr->getReal();
        const unsigned int mSeed = this->masterSeedAttr->getUInt();
        const Ogre::Real variance = this->roadVarianceAttr->getReal();

        auto timeStart = std::chrono::high_resolution_clock::now();
        auto elapsedMs = [](std::chrono::high_resolution_clock::time_point& start) -> double
        {
            const auto now = std::chrono::high_resolution_clock::now();
            const double ms = std::chrono::duration<double, std::milli>(now - start).count();
            start = now;
            return ms;
        };

        // Capture the city frame ONCE, at the very top —
        // BEFORE any getGroundHeight call, because the raycast start position and
        // direction depend on cityOrigin/cityFrame.
        this->cityOrigin = this->gameObjectPtr->getSceneNode()->_getDerivedPositionUpdated();
        this->updatePlanetInfo();
        this->cityFrame = this->deriveCityFrame(this->cityOrigin, this->gameObjectPtr->getSceneNode()->_getDerivedOrientationUpdated());

        // Planet layout: blocks, lots and streets directly on the sphere (no City Bounds, no ground raycasts, no ProceduralRoadComponent grid)
        if (true == this->isPlanetLayout())
        {
            return this->generatePlanetCityLayout(true);
        }

        // Planet mode: deriveCityFrame above already built the radial frame at the node position
        // (radial axis from the real planet centre, node heading kept), so the ground lines are parallel
        // to the local vertical at the origin on ANY hemisphere.

        // ---- Build the road grid (may be perturbed by variance) ----------------
        // The same grid is used for road generation AND block center/size calculation
        // so both always use a consistent coordinate system.
        //
        // Base grid: evenly spaced from minX to maxX in steps of blockSz.
        // Perturbed grid: inner lines (not outer boundaries) are shifted ±(variance × blockSz × 0.3)
        // using a deterministic per-line hash so each city always looks the same.
        // The perturbation creates blocks of varying widths and depths — visually very
        // different from a uniform grid even at variance=0.2.
        {
            this->cityGridX.clear();
            this->cityGridZ.clear();

            // X lines
            for (Ogre::Real gx = minX; gx <= maxX + blockSz * 0.01f; gx += blockSz)
            {
                this->cityGridX.push_back(gx);
            }
            // Z lines
            for (Ogre::Real gz = minZ; gz <= maxZ + blockSz * 0.01f; gz += blockSz)
            {
                this->cityGridZ.push_back(gz);
            }

            if (variance > 0.01f)
            {
                const Ogre::Real maxShift = variance * blockSz * 0.3f;

                // Perturb inner X lines (skip first and last — outer boundary stays fixed)
                for (size_t i = 1; i + 1 < this->cityGridX.size(); ++i)
                {
                    uint32_t h = (static_cast<uint32_t>(i) * 2654435761u) ^ mSeed;
                    h ^= h >> 16;
                    h *= 0x45d9f3bu;
                    h ^= h >> 16;
                    const Ogre::Real shift = (static_cast<Ogre::Real>(h & 0xFFFFu) / 65535.f * 2.f - 1.f) * maxShift;
                    this->cityGridX[i] = std::max(this->cityGridX[i - 1] + blockSz * 0.35f, std::min(this->cityGridX[i + 1] - blockSz * 0.35f, this->cityGridX[i] + shift));
                }

                // Perturb inner Z lines
                for (size_t i = 1; i + 1 < this->cityGridZ.size(); ++i)
                {
                    uint32_t h = (static_cast<uint32_t>(i + 100u) * 2654435761u) ^ mSeed;
                    h ^= h >> 16;
                    h *= 0x45d9f3bu;
                    h ^= h >> 16;
                    const Ogre::Real shift = (static_cast<Ogre::Real>(h & 0xFFFFu) / 65535.f * 2.f - 1.f) * maxShift;
                    this->cityGridZ[i] = std::max(this->cityGridZ[i - 1] + blockSz * 0.35f, std::min(this->cityGridZ[i + 1] - blockSz * 0.35f, this->cityGridZ[i] + shift));
                }
            }
        }

        // ---- Build blocks from the (possibly perturbed) grid -------------------
        // Each grid cell becomes one CityBlock whose centre and size derive from
        // the actual perturbed grid line positions — so road widths, building lots,
        // and road topology are always consistent with each other.
        std::vector<CityBlock> blocks;
        for (size_t xi = 0; xi + 1 < this->cityGridX.size(); ++xi)
        {
            for (size_t zi = 0; zi + 1 < this->cityGridZ.size(); ++zi)
            {
                const Ogre::Real cellW = this->cityGridX[xi + 1] - this->cityGridX[xi];
                const Ogre::Real cellD = this->cityGridZ[zi + 1] - this->cityGridZ[zi];

                CityBlock blk;
                blk.centre = Ogre::Vector3((this->cityGridX[xi] + this->cityGridX[xi + 1]) * 0.5f, 0.f, (this->cityGridZ[zi] + this->cityGridZ[zi + 1]) * 0.5f);
                blk.size = Ogre::Vector2(cellW, cellD);
                blk.groundHeight = this->getGroundHeight(blk.centre);
                blk.centre.y = blk.groundHeight;
                blk.districtIdx = 0;

                blocks.push_back(blk);
            }
        }

        if (blocks.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] No blocks produced — check CityBounds / BlockSize.");
            return {};
        }

        this->assignDistricts(blocks);

        {
            std::mt19937 rng(mSeed + 77777u);
            std::uniform_real_distribution<float> d01(0.f, 1.f);
            for (auto& blk : blocks)
            {
                if (blk.districtIdx < this->districts.size())
                {
                    // hasCourtyardWall removed
                }
            }
        }

        for (unsigned int bi = 0; bi < static_cast<unsigned int>(blocks.size()); ++bi)
        {
            this->subdivideBlock(blocks[bi], bi);
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[ProceduralCityComponent] Timing: blocks + lots (" + Ogre::StringConverter::toString(blocks.size()) + " blocks): " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(elapsedMs(timeStart))) + " ms");

        // =====================================================================
        // Road build (skipped when called from generateBuildingsOnly)
        // CityOrigin is NOT recaptured after the road
        // build anymore — see the comment at the capture at the top.
        // =====================================================================
        if (false == skipRoads && this->generateRoadsAttr->getBool())
        {
            this->buildCityRoadNetwork(blocks);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Timing: road network: " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(elapsedMs(timeStart))) + " ms");
        }
        else if (skipRoads)
        {
            // Roads are untouched.  cityOrigin/cityFrame were already captured in
            // generateBuildingsOnly() (and re-captured identically above).
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralCityComponent] generateCityLayout: road build skipped (skipRoads=true).");
        }
        else
        {
            // Roads off — origin/frame already captured at
            // the top.  The old fallback (world bounds centre as origin) is
            // meaningless now that bounds are local to the node.
        }
        const Ogre::Vector3& localOrigin = this->cityOrigin;

        // 23 batches total:
        // Building variants 0-3: slots v*5+0..v*5+4 (wall, roof, window, trim, door)
        // Infrastructure: slot 20 = road, 21 = curb, 22 = courtyard wall
        std::vector<CityBatch> batches(TOTAL_CITY_BATCHES);
        for (unsigned int s = 0; s < TOTAL_CITY_BATCHES; ++s)
        {
            batches[s].materialSlot = s;
        }

        // Buildings are placed on the perturbed grid.
        // Phase 2a: each building is oriented to face its nearest organic road segment.
        for (unsigned int bi = 0; bi < static_cast<unsigned int>(blocks.size()); ++bi)
        {
            const CityBlock& blk = blocks[bi];
            for (const auto& lot : blk.lots)
            {
                if (false == lot.occupied)
                {
                    continue;
                }
                if (lot.districtIdx >= this->districts.size())
                {
                    continue;
                }

                const CityDistrict& district = this->districts[lot.districtIdx];

                std::mt19937 rng(mSeed ^ (bi * 6271u) ^ (static_cast<unsigned int>(&lot - &blk.lots[0]) * 9337u));
                std::uniform_real_distribution<float> d01(0.f, 1.f);

                BuildingInstance building;
                building.position = Ogre::Vector3(lot.centre.x, 0.f, lot.centre.z);

                // ---- Road-proximity filter (Step 3) --------------------------------
                // Only place a building if the lot centre is close to at least one road
                // segment.  This creates the AAA-game pattern: buildings line streets
                // and open space exists between road corridors.
                // nearThreshold = how far from road centre a building can be (inward).
                // onRoadThreshold = road surface + sidewalk — lots ON the road are skipped.
                {
                    const Ogre::Real onRoadThresh = this->roadWidthAttr->getReal() * 0.5f + this->sidewalkWidthAttr->getReal();
                    const Ogre::Real nearThresh = onRoadThresh + this->blockSizeAttr->getReal() * 0.55f;
                    const Ogre::Vector2 lotXZ(lot.centre.x, lot.centre.z);

                    auto distToSeg = [](const Ogre::Vector2& p, const Ogre::Vector2& a, const Ogre::Vector2& b) -> Ogre::Real
                    {
                        const Ogre::Vector2 ab = b - a;
                        const Ogre::Real ab2 = ab.dotProduct(ab);
                        if (ab2 < 1e-6f)
                        {
                            return (p - a).length();
                        }
                        const Ogre::Real t = std::max(0.f, std::min(1.f, (p - a).dotProduct(ab) / ab2));
                        return (p - (a + t * ab)).length();
                    };

                    Ogre::Real minDist = std::numeric_limits<Ogre::Real>::max();

                    // Check organic artery segments
                    for (const auto& seg : this->organicRoadSegs)
                    {
                        const Ogre::Real d = distToSeg(lotXZ, seg.a, seg.b);
                        if (d < minDist)
                        {
                            minDist = d;
                        }
                        if (minDist < onRoadThresh)
                        {
                            break;
                        } // on road surface
                    }

                    // Check grid road lines (only when no organic roads were close enough)
                    if (minDist >= onRoadThresh)
                    {
                        for (const auto& gx : this->cityGridX)
                        {
                            const Ogre::Real d = std::abs(lotXZ.x - gx);
                            if (d < minDist)
                            {
                                minDist = d;
                            }
                        }
                        for (const auto& gz : this->cityGridZ)
                        {
                            const Ogre::Real d = std::abs(lotXZ.y - gz);
                            if (d < minDist)
                            {
                                minDist = d;
                            }
                        }
                    }

                    if (minDist < onRoadThresh)
                    {
                        continue;
                    } // on road surface — skip
                    if (minDist > nearThresh)
                    {
                        continue;
                    } // too far from any road — skip
                }

                building.groundHeight = lot.groundHeight;
                // Lot half-width: actual distance from the BUILDING'S local position to the
                // NEAREST block boundary in either X or Z, minus the road inset.
                // Using the minimum of all 4 directions gives the most conservative bound
                // so garages never extend past the lot edge regardless of building position
                // or orientation within the block.
                {
                    const Ogre::Real blkInset = this->roadWidthAttr->getReal() * 0.5f + this->sidewalkWidthAttr->getReal();
                    const Ogre::Real dxNeg = (lot.centre.x - blk.centre.x) + blk.size.x * 0.5f - blkInset;
                    const Ogre::Real dxPos = (blk.centre.x + blk.size.x * 0.5f - blkInset) - lot.centre.x;
                    const Ogre::Real dzNeg = (lot.centre.z - blk.centre.z) + blk.size.y * 0.5f - blkInset;
                    const Ogre::Real dzPos = (blk.centre.z + blk.size.y * 0.5f - blkInset) - lot.centre.z;
                    building.lotHalfRight = std::max(0.f, std::min({dxNeg, dxPos, dzNeg, dzPos}));
                }
                building.archetypeIdx = lot.districtIdx;
                building.variantSeed = mSeed ^ (bi * 6271u) ^ (static_cast<unsigned int>(&lot - &blk.lots[0]) * 9337u);

                const Ogre::Real snapAngles[2] = {0.f, Ogre::Math::HALF_PI};
                Ogre::Real baseAngle = snapAngles[building.variantSeed % 2u];
                Ogre::Real jitter = (static_cast<float>(building.variantSeed % 1000u) / 1000.f * 0.35f) - 0.175f;
                building.orientation.FromAngleAxis(Ogre::Radian(baseAngle + jitter), Ogre::Vector3::UNIT_Y);

                // ---- Gradient alignment (planet surface tilt) --------------------
                // building.position / groundHeight are LOCAL to the city frame.
                // Transform to world, take the radial planet normal there (planet
                // centre = 0,0,0), then express that normal IN the city frame so
                // the building only receives the RESIDUAL curvature tilt relative
                // to the node's up axis.  On the underside the 180° flip comes
                // from the frame itself (cityNode->setOrientation), not from here.
                Ogre::Quaternion gradientQ = Ogre::Quaternion::IDENTITY;
                if (this->gradientAlignmentAttr->getBool())
                {
                    const Ogre::Vector3 frameUp = this->cityFrame * Ogre::Vector3::UNIT_Y;
                    const Ogre::Vector3 worldPos = this->cityOrigin + this->cityFrame * Ogre::Vector3(building.position.x, building.groundHeight, building.position.z);
                    const Ogre::Vector3 worldNorm = (worldPos - this->planetCenter).normalisedCopy();
                    // Guard: the terrain hit is valid when the radial planet normal
                    // roughly agrees with the node's up direction.  Works on BOTH
                    // hemispheres — the old check (groundHeight > localOrigin.y*0.3)
                    // inverted its meaning for negative Y.
                    const bool terrainValid = ((worldPos - this->planetCenter).squaredLength() > 1.f) && (worldNorm.dotProduct(frameUp) > (nullptr != this->planetTerraComponent ? 0.1f : 0.5f));
                    if (terrainValid)
                    {
                        const Ogre::Vector3 surfNorm = this->cityFrame.Inverse() * worldNorm; // radial normal in LOCAL city space
                        const Ogre::Vector3 axis = Ogre::Vector3::UNIT_Y.crossProduct(surfNorm);
                        const Ogre::Real dot = Ogre::Vector3::UNIT_Y.dotProduct(surfNorm);
                        if (axis.squaredLength() < 1e-6f)
                        {
                            gradientQ = (dot >= 0.f) ? Ogre::Quaternion::IDENTITY : Ogre::Quaternion(0.f, 1.f, 0.f, 0.f);
                        }
                        else
                        {
                            Ogre::Radian tiltAngle = Ogre::Math::ACos(Ogre::Math::Clamp(dot, -1.f, 1.f));
                            // Without a found planet the old 20 degree limit stays; on a real planet the full radial tilt is correct
                            const Ogre::Radian maxTilt(Ogre::Degree(nullptr != this->planetTerraComponent ? 90.f : 20.f));
                            if (tiltAngle > maxTilt)
                            {
                                tiltAngle = maxTilt;
                            }
                            gradientQ.FromAngleAxis(tiltAngle, axis.normalisedCopy());
                        }
                        building.orientation = gradientQ * building.orientation;
                    }
                }

                Ogre::Real fw = Ogre::Math::lerp(district.minFootprint.x, district.maxFootprint.x, d01(rng));
                Ogre::Real fd = Ogre::Math::lerp(district.minFootprint.y, district.maxFootprint.y, d01(rng));
                fw = std::min(fw, lot.size.x * 0.85f);
                fd = std::min(fd, lot.size.y * 0.85f);
                Ogre::Real fh = Ogre::Math::lerp(district.minHeight, district.maxHeight, d01(rng));
                building.footprint = Ogre::Vector3(fw, fh, fd);

                const bool isHighRise = (district.type == "Tower" || district.type == "Industrial");
                building.roofType = isHighRise ? 0u : (building.variantSeed % 3u);
                building.roofPitch = isHighRise ? 0.f : (0.2f + d01(rng) * 0.55f);

                const unsigned int vi = building.variantSeed % NUM_BUILDING_VARIANTS;
                const unsigned int base = vi * SLOTS_PER_VARIANT;

                this->generateBuildingGeometry(building, district, localOrigin, batches[base + 0].rawVertices, batches[base + 0].rawIndices, batches[base + 0].numVertices, batches[base + 1].rawVertices, batches[base + 1].rawIndices,
                    batches[base + 1].numVertices, batches[base + 2].rawVertices, batches[base + 2].rawIndices, batches[base + 2].numVertices, batches[base + 3].rawVertices, batches[base + 3].rawIndices, batches[base + 3].numVertices,
                    batches[base + 4].rawVertices, batches[base + 4].rawIndices, batches[base + 4].numVertices, batches[base + 5].rawVertices, batches[base + 5].rawIndices, batches[base + 5].numVertices);

                // Store for Segment-mode selection/deletion
                this->storedBuildings.push_back(building);
                batches[base + 0].instances.push_back(building);
            }
        }

        // Roads are built BEFORE buildings so their exclusion segments exist.
        // Road/curb batch slots are left empty — ProceduralRoadComponent owns the road mesh.

        // Wall generation removed — designer places walls manually

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[ProceduralCityComponent] Timing: buildings (" + Ogre::StringConverter::toString(this->storedBuildings.size()) + "): " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(elapsedMs(timeStart))) + " ms");

        if (this->roadComponentId != 0)
        {
            this->connectExternalRoad(blocks);
        }

        return batches;
    }

    // =========================================================================
    // Planet layout (equal-angle cube sphere)
    // =========================================================================

    bool ProceduralCityComponent::isPlanetLayout(void) const
    {
        return nullptr != this->planetTerraComponent && this->planetRadius > 1.0f && this->coverageAngleAttr->getReal() > 0.0f;
    }

    Ogre::Vector3 ProceduralCityComponent::planetCubeDirection(int face, Ogre::Real a, Ogre::Real b)
    {
        const int f = std::max(0, std::min(5, face));
        // Equal-angle mapping: tan of the angle on the cube face. The set of points axis + u * tan(a) + v * t is a straight line of the cube face,
        // its projection onto the sphere a great circle.
        Ogre::Vector3 dir = PLANET_FACE_AXIS[f] + PLANET_FACE_U[f] * std::tan(a) + PLANET_FACE_V[f] * std::tan(b);
        dir.normalise();
        return dir;
    }

    Ogre::Vector3 ProceduralCityComponent::planetLocalToCity(const Ogre::Vector3& planetLocalPosition) const
    {
        const Ogre::Vector3 world = this->planetCenter + this->planetOrientation * (planetLocalPosition * this->planetScale);
        return this->cityFrame.Inverse() * (world - this->cityOrigin);
    }

    Ogre::Vector3 ProceduralCityComponent::planetDirectionToCity(const Ogre::Vector3& planetLocalDirection) const
    {
        return (this->cityFrame.Inverse() * (this->planetOrientation * planetLocalDirection)).normalisedCopy();
    }

    Ogre::Vector3 ProceduralCityComponent::cityToPlanetLocal(const Ogre::Vector3& cityPosition) const
    {
        const Ogre::Vector3 world = this->cityOrigin + this->cityFrame * cityPosition;
        Ogre::Vector3 local = this->planetOrientation.Inverse() * (world - this->planetCenter);
        local.x /= (std::abs(this->planetScale.x) > 1e-6f ? this->planetScale.x : 1.0f);
        local.y /= (std::abs(this->planetScale.y) > 1e-6f ? this->planetScale.y : 1.0f);
        local.z /= (std::abs(this->planetScale.z) > 1e-6f ? this->planetScale.z : 1.0f);
        return local;
    }

    bool ProceduralCityComponent::passesBuildRules(const Ogre::Vector3& dirLocal, Ogre::Real& outRadius) const
    {
        PlanetTerraComponent::SurfaceInfo info;
        if (nullptr == this->planetTerraComponent || false == this->planetTerraComponent->sampleSurfaceInfo(dirLocal, info, true))
        {
            return false;
        }
        outRadius = info.localPos.length();

        if (true == this->avoidWaterAttr->getBool() && true == info.underWater)
        {
            return false;
        }
        if (info.slopeDegrees > this->maxBuildSlopeAttr->getReal())
        {
            return false;
        }

        const Ogre::Vector4 mask = this->buildLayerMaskAttr->getVector4();
        for (int k = 0; k < 4; ++k)
        {
            const Ogre::Real rule = mask[k];
            const Ogre::Real weight = info.layerWeights[k];
            // > 0: minimum weight of the layer, < 0: at most 1 + rule of the layer (-1 = not a trace of it), 0: layer does not matter
            if (rule > 0.0f && weight < rule)
            {
                return false;
            }
            if (rule < 0.0f && weight > 1.0f + rule + 1e-3f)
            {
                return false;
            }
        }
        return true;
    }

    void ProceduralCityComponent::pushSurfaceQuad(CityBatch& batch, const Ogre::Vector3 (&positions)[4], const Ogre::Vector3 (&normals)[4], const Ogre::Vector2 (&uvs)[4])
    {
        const Ogre::Vector3 faceNormal = normals[0] + normals[1] + normals[2] + normals[3];
        Ogre::Vector3 geometricNormal = (positions[1] - positions[0]).crossProduct(positions[2] - positions[0]) + (positions[2] - positions[0]).crossProduct(positions[3] - positions[0]);
        // Counter-clockwise seen from the normal side, like every other quad of the city (pushQuad)
        const bool flip = geometricNormal.dotProduct(faceNormal) < 0.0f;
        static const int ORDER[2][4] = {{0, 1, 2, 3}, {0, 3, 2, 1}};

        const Ogre::uint32 base = static_cast<Ogre::uint32>(batch.numVertices);
        for (int k = 0; k < 4; ++k)
        {
            const int v = ORDER[flip ? 1 : 0][k];
            batch.rawVertices.push_back(positions[v].x);
            batch.rawVertices.push_back(positions[v].y);
            batch.rawVertices.push_back(positions[v].z);
            batch.rawVertices.push_back(normals[v].x);
            batch.rawVertices.push_back(normals[v].y);
            batch.rawVertices.push_back(normals[v].z);
            batch.rawVertices.push_back(uvs[v].x);
            batch.rawVertices.push_back(uvs[v].y);
        }
        batch.rawIndices.push_back(base + 0u);
        batch.rawIndices.push_back(base + 1u);
        batch.rawIndices.push_back(base + 2u);
        batch.rawIndices.push_back(base + 0u);
        batch.rawIndices.push_back(base + 2u);
        batch.rawIndices.push_back(base + 3u);
        batch.numVertices += 4u;
    }

    void ProceduralCityComponent::pushSurfaceTriangle(CityBatch& batch, const Ogre::Vector3 (&positions)[3], const Ogre::Vector3 (&normals)[3], const Ogre::Vector2 (&uvs)[3])
    {
        const Ogre::Vector3 faceNormal = normals[0] + normals[1] + normals[2];
        const Ogre::Vector3 geometricNormal = (positions[1] - positions[0]).crossProduct(positions[2] - positions[0]);
        const bool flip = geometricNormal.dotProduct(faceNormal) < 0.0f;
        static const int ORDER[2][3] = {{0, 1, 2}, {0, 2, 1}};

        const Ogre::uint32 base = static_cast<Ogre::uint32>(batch.numVertices);
        for (int k = 0; k < 3; ++k)
        {
            const int v = ORDER[flip ? 1 : 0][k];
            batch.rawVertices.push_back(positions[v].x);
            batch.rawVertices.push_back(positions[v].y);
            batch.rawVertices.push_back(positions[v].z);
            batch.rawVertices.push_back(normals[v].x);
            batch.rawVertices.push_back(normals[v].y);
            batch.rawVertices.push_back(normals[v].z);
            batch.rawVertices.push_back(uvs[v].x);
            batch.rawVertices.push_back(uvs[v].y);
        }
        batch.rawIndices.push_back(base + 0u);
        batch.rawIndices.push_back(base + 1u);
        batch.rawIndices.push_back(base + 2u);
        batch.numVertices += 3u;
    }

    void ProceduralCityComponent::appendTransformedGeometry(const std::vector<float>& srcV, const std::vector<Ogre::uint32>& srcI, size_t srcN, const Ogre::Vector3& origin, const Ogre::Quaternion& orientation, std::vector<float>& dstV,
        std::vector<Ogre::uint32>& dstI, size_t& dstN)
    {
        const Ogre::uint32 base = static_cast<Ogre::uint32>(dstN);
        dstV.reserve(dstV.size() + srcN * 8u);
        for (size_t v = 0; v < srcN; ++v)
        {
            const size_t s = v * 8u;
            const Ogre::Vector3 position = origin + orientation * Ogre::Vector3(srcV[s + 0], srcV[s + 1], srcV[s + 2]);
            const Ogre::Vector3 normal = orientation * Ogre::Vector3(srcV[s + 3], srcV[s + 4], srcV[s + 5]);
            dstV.push_back(position.x);
            dstV.push_back(position.y);
            dstV.push_back(position.z);
            dstV.push_back(normal.x);
            dstV.push_back(normal.y);
            dstV.push_back(normal.z);
            dstV.push_back(srcV[s + 6]);
            dstV.push_back(srcV[s + 7]);
        }
        for (const Ogre::uint32 index : srcI)
        {
            dstI.push_back(index + base);
        }
        dstN += srcN;
    }

    std::vector<CityBatch> ProceduralCityComponent::generatePlanetCityLayout(bool emitBuildings)
    {
        auto timeStart = std::chrono::high_resolution_clock::now();
        auto elapsedMs = [](std::chrono::high_resolution_clock::time_point& start) -> double
        {
            const auto now = std::chrono::high_resolution_clock::now();
            const double ms = std::chrono::duration<double, std::milli>(now - start).count();
            start = now;
            return ms;
        };

        std::vector<CityBatch> batches(TOTAL_CITY_BATCHES);
        for (unsigned int s = 0; s < TOTAL_CITY_BATCHES; ++s)
        {
            batches[s].materialSlot = s;
        }

        if (false == this->isPlanetLayout() || true == this->districts.empty())
        {
            return batches;
        }

        if (true == emitBuildings)
        {
            this->storedBuildings.clear();
            this->selectedBuildingIdx = -1;
        }

        const Ogre::Real worldRadius = this->planetRadius;
        const Ogre::Real averageScale = std::max(0.0001f, (std::abs(this->planetScale.x) + std::abs(this->planetScale.y) + std::abs(this->planetScale.z)) / 3.0f);
        const Ogre::Vector3 cityDir = (this->planetOrientation.Inverse() * (this->cityOrigin - this->planetCenter)).normalisedCopy();
        const unsigned int mSeed = this->masterSeedAttr->getUInt();

        // Grid pitch: an integer number of cells per cube face, so the cells of neighbouring faces meet at the cube edges
        const Ogre::Real blockSz = std::max(10.0f, this->blockSizeAttr->getReal());
        const int cellsPerFace = std::max(1, std::min(4096, static_cast<int>(std::floor(Ogre::Math::HALF_PI * worldRadius / blockSz + 0.5f))));
        const Ogre::Real step = Ogre::Math::HALF_PI / static_cast<Ogre::Real>(cellsPerFace);
        const Ogre::Real quarterPi = Ogre::Math::HALF_PI * 0.5f;
        const Ogre::Real coverageDegrees = Ogre::Math::Clamp(this->coverageAngleAttr->getReal(), 0.0f, 180.0f);
        const Ogre::Real cosCoverage = std::cos(Ogre::Degree(coverageDegrees).valueRadians());

        // Lots start behind the outer sidewalk border of the current Road Style
        const Ogre::Real streetHalf = this->getPlanetStreetProfile().streetHalf;

        // ---- District seeds: uniform on the covered cap, nearest seed wins (Voronoi on the sphere) ----
        const unsigned int districtCount = static_cast<unsigned int>(this->districts.size());
        std::vector<Ogre::Vector3> districtSeeds(districtCount, cityDir);
        {
            const Ogre::Vector3 tangent1 = cityDir.perpendicular().normalisedCopy();
            const Ogre::Vector3 tangent2 = cityDir.crossProduct(tangent1).normalisedCopy();
            std::mt19937 rng(mSeed + 55555u);
            std::uniform_real_distribution<float> d01(0.f, 1.f);
            for (unsigned int k = 0; k < districtCount; ++k)
            {
                const Ogre::Real cosT = 1.0f - d01(rng) * (1.0f - cosCoverage);
                const Ogre::Real sinT = std::sqrt(std::max(0.0f, 1.0f - cosT * cosT));
                const Ogre::Real phi = d01(rng) * Ogre::Math::TWO_PI;
                districtSeeds[k] = (cityDir * cosT + (tangent1 * std::cos(phi) + tangent2 * std::sin(phi)) * sinT).normalisedCopy();
            }
        }

        // ---- Blocks within the coverage ----
        std::vector<PlanetBlock> blocks;
        for (int face = 0; face < 6; ++face)
        {
            for (int i = 0; i < cellsPerFace; ++i)
            {
                for (int j = 0; j < cellsPerFace; ++j)
                {
                    PlanetBlock block;
                    block.face = face;
                    block.i = i;
                    block.j = j;
                    block.a0 = -quarterPi + static_cast<Ogre::Real>(i) * step;
                    block.a1 = block.a0 + step;
                    block.b0 = -quarterPi + static_cast<Ogre::Real>(j) * step;
                    block.b1 = block.b0 + step;
                    block.centreDir = planetCubeDirection(face, (block.a0 + block.a1) * 0.5f, (block.b0 + block.b1) * 0.5f);
                    if (block.centreDir.dotProduct(cityDir) < cosCoverage)
                    {
                        continue;
                    }
                    block.corners[0] = planetCubeDirection(face, block.a0, block.b0);
                    block.corners[1] = planetCubeDirection(face, block.a1, block.b0);
                    block.corners[2] = planetCubeDirection(face, block.a1, block.b1);
                    block.corners[3] = planetCubeDirection(face, block.a0, block.b1);

                    // The cells at the 8 cube corners are smaller and skewed: there the three faces meet around a plaza
                    const bool cornerI = (0 == i || cellsPerFace - 1 == i);
                    const bool cornerJ = (0 == j || cellsPerFace - 1 == j);
                    block.plaza = cellsPerFace >= 3 && cornerI && cornerJ;

                    Ogre::Real best = -2.0f;
                    for (unsigned int k = 0; k < districtCount; ++k)
                    {
                        const Ogre::Real d = block.centreDir.dotProduct(districtSeeds[k]);
                        if (d > best)
                        {
                            best = d;
                            block.districtIdx = k;
                        }
                    }
                    blocks.push_back(block);
                }
            }
        }

        if (true == blocks.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Planet layout: no blocks within the Coverage Angle (block size too big for the planet?).");
            return batches;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Timing: planet blocks (" + Ogre::StringConverter::toString(blocks.size()) + " blocks, " + Ogre::StringConverter::toString(cellsPerFace) +
                                                                                " cells per cube face): " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(elapsedMs(timeStart))) + " ms");

        // ---- Lots and buildings ----
        unsigned int buildingCount = 0u;
        unsigned int parkCount = 0u;
        for (PlanetBlock& block : blocks)
        {
            if (true == block.plaza)
            {
                block.built = true;
                continue;
            }
            const CityDistrict& district = this->districts[block.districtIdx];

            const Ogre::Real midA = (block.a0 + block.a1) * 0.5f;
            const Ogre::Real midB = (block.b0 + block.b1) * 0.5f;
            const Ogre::Real widthA = worldRadius * std::acos(Ogre::Math::Clamp(planetCubeDirection(block.face, block.a0, midB).dotProduct(planetCubeDirection(block.face, block.a1, midB)), -1.0f, 1.0f));
            const Ogre::Real depthB = worldRadius * std::acos(Ogre::Math::Clamp(planetCubeDirection(block.face, midA, block.b0).dotProduct(planetCubeDirection(block.face, midA, block.b1)), -1.0f, 1.0f));
            const Ogre::Real usableW = widthA - streetHalf * 2.0f;
            const Ogre::Real usableD = depthB - streetHalf * 2.0f;
            if (usableW <= 1.0f || usableD <= 1.0f)
            {
                continue;
            }
            const Ogre::Real anglePerMetreA = (block.a1 - block.a0) / widthA;
            const Ogre::Real anglePerMetreB = (block.b1 - block.b0) / depthB;

            // Seed from the global cell index: the same block gets the same lots for every coverage
            const unsigned int blockKey = static_cast<unsigned int>((block.face * cellsPerFace + block.i) * cellsPerFace + block.j);
            std::mt19937 rng(mSeed + blockKey * 7919u);
            std::uniform_real_distribution<float> d01(0.f, 1.f);

            const Ogre::Real maxFP = std::max(1.0f, std::max(district.maxFootprint.x, district.maxFootprint.y));
            const int cols = std::max(1, static_cast<int>(std::ceil(usableW / maxFP)));
            const int rows = std::max(1, static_cast<int>(std::ceil(usableD / maxFP)));
            const Ogre::Real lotW = usableW / static_cast<Ogre::Real>(cols);
            const Ogre::Real lotD = usableD / static_cast<Ogre::Real>(rows);

            unsigned int lotIndex = 0u;
            for (int row = 0; row < rows; ++row)
            {
                for (int col = 0; col < cols; ++col, ++lotIndex)
                {
                    // Always draw the random number, so the other lots keep their layout when a rule removes this one
                    const bool dense = d01(rng) < district.density;
                    if (false == dense)
                    {
                        continue;
                    }

                    // Lot centre in metres from the block corner (a0, b0), then as cube angles
                    const Ogre::Real x = streetHalf + (static_cast<Ogre::Real>(col) + 0.5f) * lotW;
                    const Ogre::Real z = streetHalf + (static_cast<Ogre::Real>(row) + 0.5f) * lotD;
                    const Ogre::Real lotA = block.a0 + x * anglePerMetreA;
                    const Ogre::Real lotB = block.b0 + z * anglePerMetreB;
                    const Ogre::Real halfA = lotW * 0.425f * anglePerMetreA;
                    const Ogre::Real halfB = lotD * 0.425f * anglePerMetreB;

                    // The lot is built on only if its centre and all four corners pass the rules
                    const Ogre::Vector3 sampleDirs[5] = {planetCubeDirection(block.face, lotA, lotB), planetCubeDirection(block.face, lotA - halfA, lotB - halfB), planetCubeDirection(block.face, lotA + halfA, lotB - halfB),
                        planetCubeDirection(block.face, lotA + halfA, lotB + halfB), planetCubeDirection(block.face, lotA - halfA, lotB + halfB)};
                    bool valid = true;
                    Ogre::Real minRadius = std::numeric_limits<Ogre::Real>::max();
                    for (int k = 0; k < 5 && true == valid; ++k)
                    {
                        Ogre::Real radius = 0.0f;
                        valid = this->passesBuildRules(sampleDirs[k], radius);
                        minRadius = std::min(minRadius, radius);
                    }
                    if (false == valid)
                    {
                        continue;
                    }

                    BuildingInstance building;
                    building.archetypeIdx = block.districtIdx;
                    building.variantSeed = mSeed ^ (blockKey * 6271u) ^ (lotIndex * 9337u);
                    std::mt19937 buildingRng(building.variantSeed);
                    std::uniform_real_distribution<float> b01(0.f, 1.f);

                    // Upright = radial. Forward along the b streets of the cube face, snapped to 0 / 90 degrees plus a small jitter (like the flat city).
                    const Ogre::Vector3 up = sampleDirs[0];
                    const Ogre::Real eps = step * 0.001f;
                    Ogre::Vector3 forward = planetCubeDirection(block.face, lotA, lotB + eps) - planetCubeDirection(block.face, lotA, lotB - eps);
                    forward -= up * forward.dotProduct(up);
                    if (forward.squaredLength() < 1e-12f)
                    {
                        forward = up.perpendicular();
                    }
                    forward.normalise();
                    const Ogre::Real snapAngles[2] = {0.f, Ogre::Math::HALF_PI};
                    const Ogre::Real baseAngle = snapAngles[building.variantSeed % 2u];
                    const Ogre::Real jitter = (static_cast<float>(building.variantSeed % 1000u) / 1000.f * 0.35f) - 0.175f;
                    forward = Ogre::Quaternion(Ogre::Radian(baseAngle + jitter), up) * forward;

                    Ogre::Real fw = Ogre::Math::lerp(district.minFootprint.x, district.maxFootprint.x, b01(buildingRng));
                    Ogre::Real fd = Ogre::Math::lerp(district.minFootprint.y, district.maxFootprint.y, b01(buildingRng));
                    fw = std::min(fw, lotW * 0.85f);
                    fd = std::min(fd, lotD * 0.85f);
                    const Ogre::Real fh = Ogre::Math::lerp(district.minHeight, district.maxHeight, b01(buildingRng));
                    building.footprint = Ogre::Vector3(fw, fh, fd);

                    const bool isHighRise = (district.type == "Tower" || district.type == "Industrial");
                    building.roofType = isHighRise ? 0u : (building.variantSeed % 3u);
                    building.roofPitch = isHighRise ? 0.f : (0.2f + b01(buildingRng) * 0.55f);

                    // Foundation at the lowest sampled point of the lot, so no corner floats on a slope
                    const Ogre::Vector3 baseLocal = up * minRadius;
                    const Ogre::Vector3 cityBase = this->planetLocalToCity(baseLocal);
                    Ogre::Vector3 upCity = this->planetDirectionToCity(up);
                    Ogre::Vector3 forwardCity = this->planetDirectionToCity(forward);
                    forwardCity -= upCity * forwardCity.dotProduct(upCity);
                    forwardCity.normalise();
                    const Ogre::Vector3 rightCity = upCity.crossProduct(forwardCity).normalisedCopy();
                    building.orientation = Ogre::Quaternion(rightCity, upCity, forwardCity);
                    building.position = Ogre::Vector3(cityBase.x, 0.0f, cityBase.z);
                    building.groundHeight = cityBase.y;

                    // Distance from the lot centre to the usable block edge (garages must not reach into the street)
                    building.lotHalfRight = std::max(0.0f, std::min({x - streetHalf, (widthA - streetHalf) - x, z - streetHalf, (depthB - streetHalf) - z}));

                    // Ground height in front of the door, relative to the foundation (door / stairs of the upright building)
                    {
                        PlanetTerraComponent::SurfaceInfo frontInfo;
                        const Ogre::Vector3 frontDir = (baseLocal - forward * (fd * 0.5f / averageScale)).normalisedCopy();
                        building.cachedFrontTerrainY = (true == this->planetTerraComponent->sampleSurfaceInfo(frontDir, frontInfo, true)) ? (frontInfo.localPos.length() - minRadius) * averageScale : 0.0f;
                        building.hasFrontTerrainCache = true;
                    }

                    block.built = true;
                    ++buildingCount;

                    if (true == emitBuildings)
                    {
                        // Only the instance is stored: the geometry is built per tile and LOD when the tile is streamed in
                        const unsigned int vi = building.variantSeed % NUM_BUILDING_VARIANTS;
                        const unsigned int base = vi * SLOTS_PER_VARIANT;
                        this->storedBuildings.push_back(building);
                        batches[base + 0].instances.push_back(building);
                    }
                }
            }
            if (false == block.built)
            {
                // No buildable lot: the block stays open ground (park / meadow), foliage may grow there
                ++parkCount;
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Timing: planet lots + buildings (" + Ogre::StringConverter::toString(buildingCount) + " buildings, " + Ogre::StringConverter::toString(parkCount) +
                                                                                " open blocks): " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(elapsedMs(timeStart))) + " ms");

        // ---- Streets, junctions, plazas ----
        this->planetRoadCache = CityBatch();
        this->planetRoadCache.materialSlot = ROAD_SLOT;
        this->planetCurbCache = CityBatch();
        this->planetCurbCache.materialSlot = CURB_SLOT;
        this->planetLayoutAreas.clear();
        this->buildPlanetStreets(blocks, this->planetRoadCache, this->planetCurbCache);
        this->planetInfraValid = true;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Timing: planet streets + plazas (" + Ogre::StringConverter::toString(this->planetRoadCache.numVertices) + " road vertices, " +
                                                                                Ogre::StringConverter::toString(this->planetLayoutAreas.size()) + " occupied areas): " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(elapsedMs(timeStart))) +
                                                                                " ms");

        return batches;
    }

    ProceduralCityComponent::PlanetStreetProfile ProceduralCityComponent::getPlanetStreetProfile(void) const
    {
        PlanetStreetProfile profile;
        const Ogre::Real roadHalf = std::max(0.5f, this->roadWidthAttr->getReal() * 0.5f);
        const Ogre::Real sidewalk = std::max(0.0f, this->sidewalkWidthAttr->getReal());
        const Ogre::String style = this->roadStyleAttr->getListSelectedValue();
        profile.curbHeight = std::max(0.0f, this->curbHeightAttr->getReal());
        profile.sidewalk = sidewalk;
        profile.raised = true;
        profile.cornerRadius = std::max(0.5f, sidewalk);
        if ("Boulevard" == style)
        {
            // Two carriageways with a raised median, wider sidewalks
            profile.roadInner = std::max(1.0f, roadHalf * 0.3f);
            profile.sidewalk = sidewalk * 1.5f;
            profile.cornerRadius = std::max(1.0f, profile.sidewalk);
            profile.boulevard = true;
        }
        else if ("Rural" == style)
        {
            // No kerb: flat shoulders at road level
            profile.raised = false;
            profile.curbHeight = 0.0f;
            profile.cornerRadius = std::max(1.0f, roadHalf);
        }
        profile.roadOuter = profile.roadInner + roadHalf;
        profile.streetHalf = profile.roadOuter + profile.sidewalk;
        return profile;
    }

    std::vector<std::pair<Ogre::Vector3, Ogre::Vector3>> ProceduralCityComponent::getPlanetDockPoints(void) const
    {
        std::vector<std::pair<Ogre::Vector3, Ogre::Vector3>> result;
        if (true == this->planetDockPoints.empty() || nullptr == this->planetTerraComponent || nullptr == this->planetTerraComponent->getOwner())
        {
            return result;
        }
        // Current planet transform: the docks move with the planet like the tiles
        GameObjectPtr planetGameObject = this->planetTerraComponent->getOwner();
        const Ogre::Vector3 position = planetGameObject->getPosition();
        const Ogre::Quaternion orientation = planetGameObject->getOrientation();
        const Ogre::Vector3 scale = planetGameObject->getScale();
        result.reserve(this->planetDockPoints.size());
        for (const PlanetDockPoint& dock : this->planetDockPoints)
        {
            result.emplace_back(position + orientation * (dock.localPosition * scale), (orientation * dock.localDirection).normalisedCopy());
        }
        return result;
    }

    void ProceduralCityComponent::buildPlanetStreets(const std::vector<PlanetBlock>& blocks, CityBatch& roadBatch, CityBatch& curbBatch)
    {
        const Ogre::Real worldRadius = this->planetRadius;
        const Ogre::Real averageScale = std::max(0.0001f, (std::abs(this->planetScale.x) + std::abs(this->planetScale.y) + std::abs(this->planetScale.z)) / 3.0f);
        const PlanetStreetProfile profile = this->getPlanetStreetProfile();
        const Ogre::Real roadInner = profile.roadInner;
        const Ogre::Real roadOuter = profile.roadOuter;
        const Ogre::Real streetHalf = profile.streetHalf;
        const Ogre::Real sidewalk = profile.sidewalk;
        const Ogre::Real curbHeight = profile.curbHeight;
        const Ogre::Real carriageWidth = roadOuter - roadInner;
        const Ogre::Real raisedLift = PLANET_ROAD_LIFT + curbHeight;
        // The street can lie up to about a metre above the ground at a valley (see surfacePoint): the skirts reach deep enough to close it
        const Ogre::Real skirtDepth = curbHeight + PLANET_ROAD_LIFT + 1.3f;
        const Ogre::Real maxRoadSlope = this->maxRoadSlopeAttr->getReal();
        const bool avoidWater = this->avoidWaterAttr->getBool();
        const bool buildRoads = this->generateRoadsAttr->getBool();
        // Forbidding layer rules (< 0) of Build Layer Mask also keep streets and plazas away (e.g. meadows stay free for foliage)
        const Ogre::Vector4 layerMask = this->buildLayerMaskAttr->getVector4();
        auto layerForbidsStreet = [&layerMask](const PlanetTerraComponent::SurfaceInfo& info) -> bool
        {
            for (int k = 0; k < 4; ++k)
            {
                if (layerMask[k] < 0.0f && info.layerWeights[k] > 1.0f + layerMask[k] + 1e-3f)
                {
                    return true;
                }
            }
            return false;
        };
        const Ogre::Real sampleSpacing = 3.0f;
        const Ogre::Real maxAreaLength = 16.0f;
        const Ogre::Real crossStep = 2.5f;
        const Ogre::Real twoPi = Ogre::Math::TWO_PI;

        this->planetDockPoints.clear();

        // Corner directions of neighbouring blocks (also across cube edges) are the same points, but computed on different faces they differ
        // in the last bits. A fixed rounding grid splits such a point into two nodes when it lies on a cell border (doubled streets, junctions
        // with two almost identical ends). Nodes are therefore merged by distance: spatial hash plus a search in the neighbouring cells.
        const Ogre::Real nodeCellSize = 1e-4f;
        const Ogre::Real nodeMergeDistanceSquared = 1e-5f * 1e-5f;
        std::unordered_map<uint64_t, std::vector<std::pair<uint64_t, Ogre::Vector3>>> nodeCells;
        uint64_t nextNodeKey = 1u;
        auto nodeCellKey = [](int64_t x, int64_t y, int64_t z) -> uint64_t
        {
            return (static_cast<uint64_t>(x + 0x100000) & 0x1FFFFFull) | ((static_cast<uint64_t>(y + 0x100000) & 0x1FFFFFull) << 21) | ((static_cast<uint64_t>(z + 0x100000) & 0x1FFFFFull) << 42);
        };
        auto cornerKey = [&](const Ogre::Vector3& dir) -> uint64_t
        {
            const int64_t cx = static_cast<int64_t>(std::floor(dir.x / nodeCellSize));
            const int64_t cy = static_cast<int64_t>(std::floor(dir.y / nodeCellSize));
            const int64_t cz = static_cast<int64_t>(std::floor(dir.z / nodeCellSize));
            for (int64_t dx = -1; dx <= 1; ++dx)
            {
                for (int64_t dy = -1; dy <= 1; ++dy)
                {
                    for (int64_t dz = -1; dz <= 1; ++dz)
                    {
                        const auto found = nodeCells.find(nodeCellKey(cx + dx, cy + dy, cz + dz));
                        if (found == nodeCells.end())
                        {
                            continue;
                        }
                        for (const std::pair<uint64_t, Ogre::Vector3>& node : found->second)
                        {
                            if (node.second.squaredDistance(dir) <= nodeMergeDistanceSquared)
                            {
                                return node.first;
                            }
                        }
                    }
                }
            }
            const uint64_t key = nextNodeKey++;
            nodeCells[nodeCellKey(cx, cy, cz)].push_back(std::make_pair(key, dir));
            return key;
        };

        struct StreetEdge
        {
            Ogre::Vector3 a;
            Ogre::Vector3 b;
            uint64_t keyA;
            uint64_t keyB;
        };
        std::map<std::pair<uint64_t, uint64_t>, StreetEdge> edges;
        std::map<uint64_t, Ogre::Vector3> nodeDirs;
        std::map<uint64_t, std::vector<PlanetStreetEnd>> nodeEnds;

        // Every block with buildings (or a plaza) gets the streets around it, so open land is not cut into an empty grid
        for (const PlanetBlock& block : blocks)
        {
            if (false == block.built)
            {
                continue;
            }
            for (int k = 0; k < 4; ++k)
            {
                const Ogre::Vector3& a = block.corners[k];
                const Ogre::Vector3& b = block.corners[(k + 1) % 4];
                const uint64_t keyA = cornerKey(a);
                const uint64_t keyB = cornerKey(b);
                const std::pair<uint64_t, uint64_t> edgeKey = keyA < keyB ? std::make_pair(keyA, keyB) : std::make_pair(keyB, keyA);
                if (edges.find(edgeKey) == edges.end())
                {
                    edges[edgeKey] = StreetEdge{a, b, keyA, keyB};
                }
                nodeDirs[keyA] = a;
                nodeDirs[keyB] = b;
            }
        }

        auto toArea = [averageScale](const Ogre::Vector3& centreDir, const Ogre::Vector3& axisU, Ogre::Real halfU, Ogre::Real halfV) -> PlanetLayoutArea
        {
            PlanetLayoutArea area;
            area.centreDir = centreDir;
            area.axisU = axisU;
            area.halfU = halfU / averageScale;
            area.halfV = halfV / averageScale;
            return area;
        };

        // Surface point of a planet-local direction in city coordinates, lifted along the surface normal.
        // The city ground is the editor mesh with its large flat triangles: on a slope a street that follows it exactly gets a sharp
        // kink at every triangle edge, and in a valley the finer LOD chunks (they cut across the kink) lie above it and poke through
        // the road. So the height is smoothed: the mean of four points around (ROAD_SMOOTH_RADIUS), never below the ground itself.
        // Only the position decides the result, so a street end and its junction still meet exactly.
        static constexpr Ogre::Real ROAD_SMOOTH_RADIUS = 4.0f;
        auto surfacePoint = [this, worldRadius](const Ogre::Vector3& dirLocal, Ogre::Real lift, Ogre::Vector3& outPosition, Ogre::Vector3& outNormal) -> bool
        {
            PlanetTerraComponent::SurfaceInfo info;
            if (false == this->planetTerraComponent->sampleSurfaceInfo(dirLocal, info, true))
            {
                return false;
            }

            const Ogre::Vector3 dir = dirLocal.normalisedCopy();
            const Ogre::Vector3 helper = std::abs(dir.y) < 0.9f ? Ogre::Vector3::UNIT_Y : Ogre::Vector3::UNIT_X;
            const Ogre::Vector3 tangentA = dir.crossProduct(helper).normalisedCopy();
            const Ogre::Vector3 tangentB = dir.crossProduct(tangentA);
            const Ogre::Vector3 offsets[4] = {tangentA, -tangentA, tangentB, -tangentB};

            const Ogre::Real height = info.localPos.length();
            Ogre::Real heightSum = 0.0f;
            Ogre::Vector3 normalSum = info.localNormal;
            int sampleCount = 0;
            for (const Ogre::Vector3& offset : offsets)
            {
                PlanetTerraComponent::SurfaceInfo around;
                if (true == this->planetTerraComponent->sampleSurfaceInfo((dir + offset * (ROAD_SMOOTH_RADIUS / worldRadius)).normalisedCopy(), around, true))
                {
                    heightSum += around.localPos.length();
                    normalSum += around.localNormal;
                    ++sampleCount;
                }
            }

            Ogre::Vector3 localPos = info.localPos;
            Ogre::Vector3 localNormal = info.localNormal;
            if (sampleCount > 0 && height > 1e-6f)
            {
                const Ogre::Real smoothHeight = std::max(height, heightSum / static_cast<Ogre::Real>(sampleCount));
                localPos *= smoothHeight / height;
                localNormal = normalSum.normalisedCopy();
            }
            outNormal = this->planetDirectionToCity(localNormal);
            outPosition = this->planetLocalToCity(localPos) + outNormal * lift;
            return true;
        };

        // Offset in metres in the tangent plane of a direction -> direction on the sphere
        auto offsetDir = [worldRadius](const Ogre::Vector3& dirLocal, const Ogre::Vector3& tangentOffset) -> Ogre::Vector3
        {
            return (dirLocal + tangentOffset / worldRadius).normalisedCopy();
        };

        // Kerb face between a road-level edge p0 -> p1 and the raised edge above it; the face looks towards 'towards'
        auto pushKerb = [this, curbHeight](CityBatch& batch, const Ogre::Vector3& p0, const Ogre::Vector3& n0, const Ogre::Vector3& p1, const Ogre::Vector3& n1, const Ogre::Vector3& towards, Ogre::Real u0, Ogre::Real u1)
        {
            if (curbHeight <= 0.001f || p0.squaredDistance(p1) < 1e-8f)
            {
                return;
            }
            Ogre::Vector3 faceNormal = (n0 + n1).crossProduct(p1 - p0).normalisedCopy();
            if (faceNormal.dotProduct(towards - p0) < 0.0f)
            {
                faceNormal = -faceNormal;
            }
            const Ogre::Vector3 positions[4] = {p0, p0 + n0 * curbHeight, p1 + n1 * curbHeight, p1};
            const Ogre::Vector3 normals[4] = {faceNormal, faceNormal, faceNormal, faceNormal};
            const Ogre::Vector2 uvs[4] = {Ogre::Vector2(u0, 0.0f), Ogre::Vector2(u0, 0.1f), Ogre::Vector2(u1, 0.1f), Ogre::Vector2(u1, 0.0f)};
            this->pushSurfaceQuad(batch, positions, normals, uvs);
        };

        // Outer skirt from a raised edge down into the ground (closes gaps on slopes); the face looks away from 'away'
        auto pushSkirt = [this, skirtDepth](CityBatch& batch, const Ogre::Vector3& top0, const Ogre::Vector3& n0, const Ogre::Vector3& top1, const Ogre::Vector3& n1, const Ogre::Vector3& away, Ogre::Real u0, Ogre::Real u1)
        {
            if (top0.squaredDistance(top1) < 1e-8f)
            {
                return;
            }
            Ogre::Vector3 faceNormal = (n0 + n1).crossProduct(top1 - top0).normalisedCopy();
            if (faceNormal.dotProduct(top0 - away) < 0.0f)
            {
                faceNormal = -faceNormal;
            }
            const Ogre::Vector3 positions[4] = {top0 - n0 * skirtDepth, top0, top1, top1 - n1 * skirtDepth};
            const Ogre::Vector3 normals[4] = {faceNormal, faceNormal, faceNormal, faceNormal};
            const Ogre::Vector2 uvs[4] = {Ogre::Vector2(u0, 0.0f), Ogre::Vector2(u0, 0.2f), Ogre::Vector2(u1, 0.2f), Ogre::Vector2(u1, 0.0f)};
            this->pushSurfaceQuad(batch, positions, normals, uvs);
        };

        // ---- Cross-section of a street: offsets from the centre line and what lies between two of them ----
        enum SpanType
        {
            SPAN_ROAD = 0,
            SPAN_RAISED = 1
        };
        std::vector<Ogre::Real> crossOffsets;
        std::vector<int> spanTypes;
        std::vector<Ogre::Real> roadU;
        {
            auto addCarriageway = [&](Ogre::Real from, Ogre::Real to, Ogre::Real uFrom, Ogre::Real uTo)
            {
                const int steps = std::max(1, static_cast<int>(std::ceil(std::abs(to - from) / crossStep)));
                for (int k = 1; k <= steps; ++k)
                {
                    const Ogre::Real f = static_cast<Ogre::Real>(k) / static_cast<Ogre::Real>(steps);
                    crossOffsets.push_back(from + (to - from) * f);
                    roadU.push_back(uFrom + (uTo - uFrom) * f);
                    spanTypes.push_back(SPAN_ROAD);
                }
            };
            if (sidewalk > 0.01f)
            {
                crossOffsets.push_back(-streetHalf);
                roadU.push_back(0.0f);
                crossOffsets.push_back(-roadOuter);
                roadU.push_back(0.0f);
                spanTypes.push_back(SPAN_RAISED);
            }
            else
            {
                crossOffsets.push_back(-roadOuter);
                roadU.push_back(0.0f);
            }
            if (true == profile.boulevard)
            {
                addCarriageway(-roadOuter, -roadInner, 0.0f, 1.0f);
                crossOffsets.push_back(roadInner);
                roadU.push_back(0.0f);
                spanTypes.push_back(SPAN_RAISED);
                addCarriageway(roadInner, roadOuter, 0.0f, 1.0f);
            }
            else
            {
                addCarriageway(-roadOuter, roadOuter, 0.0f, 1.0f);
            }
            if (sidewalk > 0.01f)
            {
                crossOffsets.push_back(streetHalf);
                roadU.push_back(0.0f);
                spanTypes.push_back(SPAN_RAISED);
            }
        }
        const size_t crossCount = crossOffsets.size();

        struct CrossSection
        {
            bool valid = false;
            Ogre::Vector3 dir = Ogre::Vector3::UNIT_Y;
            Ogre::Vector3 centre = Ogre::Vector3::ZERO;
            std::vector<Ogre::Vector3> positions;
            std::vector<Ogre::Vector3> normals;
        };

        if (true == buildRoads)
        {
            for (const auto& entry : edges)
            {
                const StreetEdge& edge = entry.second;
                const Ogre::Real edgeAngle = std::acos(Ogre::Math::Clamp(edge.a.dotProduct(edge.b), -1.0f, 1.0f));
                const Ogre::Real edgeLength = edgeAngle * worldRadius;
                if (edgeLength < streetHalf * 2.0f + 1.0f || edgeAngle < 1e-6f)
                {
                    continue;
                }

                // The street stops streetHalf before the junction; the junction builds the rest
                const Ogre::Real tStart = streetHalf / edgeLength;
                const Ogre::Real tEnd = 1.0f - tStart;
                const int sampleCount = std::max(2, static_cast<int>(std::ceil((tEnd - tStart) * edgeLength / sampleSpacing)) + 1);
                const Ogre::Real sinAngle = std::sin(edgeAngle);
                // Side of the great circle (planet-local): constant along the whole street
                const Ogre::Vector3 side = edge.a.crossProduct(edge.b).normalisedCopy();

                std::vector<CrossSection> sections(static_cast<size_t>(sampleCount));
                for (int s = 0; s < sampleCount; ++s)
                {
                    const Ogre::Real t = tStart + (tEnd - tStart) * static_cast<Ogre::Real>(s) / static_cast<Ogre::Real>(sampleCount - 1);
                    // Slerp between the corners = exactly the great circle of the street
                    const Ogre::Vector3 dir = ((edge.a * std::sin((1.0f - t) * edgeAngle) + edge.b * std::sin(t * edgeAngle)) / sinAngle).normalisedCopy();

                    CrossSection& section = sections[static_cast<size_t>(s)];
                    section.dir = dir;
                    PlanetTerraComponent::SurfaceInfo info;
                    if (false == this->planetTerraComponent->sampleSurfaceInfo(dir, info, true))
                    {
                        continue;
                    }
                    if ((true == avoidWater && true == info.underWater) || info.slopeDegrees > maxRoadSlope || true == layerForbidsStreet(info))
                    {
                        continue;
                    }

                    // Every point of the cross-section is sampled on its own: the street follows the terrain also across its width
                    section.positions.resize(crossCount);
                    section.normals.resize(crossCount);
                    section.valid = true;
                    for (size_t k = 0; k < crossCount; ++k)
                    {
                        if (false == surfacePoint(offsetDir(dir, side * crossOffsets[k]), PLANET_ROAD_LIFT, section.positions[k], section.normals[k]))
                        {
                            section.valid = false;
                            break;
                        }
                    }
                    Ogre::Vector3 centreNormal;
                    if (true == section.valid && false == surfacePoint(dir, PLANET_ROAD_LIFT, section.centre, centreNormal))
                    {
                        section.valid = false;
                    }
                }

                // Ribbons over every run of valid cross-sections
                Ogre::Real distance = 0.0f;
                Ogre::Real areaStart = 0.0f;
                Ogre::Vector3 areaStartDir = sections[0].dir;
                bool areaOpen = false;
                for (size_t s = 0; s + 1 < sections.size(); ++s)
                {
                    const CrossSection& c0 = sections[s];
                    const CrossSection& c1 = sections[s + 1];
                    const bool both = true == c0.valid && true == c1.valid;
                    const Ogre::Real segmentLength = true == both ? c0.centre.distance(c1.centre) : sampleSpacing;

                    if (true == both)
                    {
                        const Ogre::Real vRoad0 = distance / std::max(1.0f, carriageWidth);
                        const Ogre::Real vRoad1 = (distance + segmentLength) / std::max(1.0f, carriageWidth);
                        const Ogre::Real vSide0 = distance / std::max(0.5f, sidewalk);
                        const Ogre::Real vSide1 = (distance + segmentLength) / std::max(0.5f, sidewalk);

                        for (size_t k = 0; k + 1 < crossCount; ++k)
                        {
                            if (SPAN_ROAD == spanTypes[k])
                            {
                                const Ogre::Vector3 positions[4] = {c0.positions[k], c0.positions[k + 1], c1.positions[k + 1], c1.positions[k]};
                                const Ogre::Vector3 normals[4] = {c0.normals[k], c0.normals[k + 1], c1.normals[k + 1], c1.normals[k]};
                                const Ogre::Real u0 = 0 == k || SPAN_ROAD != spanTypes[k - 1] ? 0.0f : roadU[k];
                                const Ogre::Vector2 uvs[4] = {Ogre::Vector2(u0, vRoad0), Ogre::Vector2(roadU[k + 1], vRoad0), Ogre::Vector2(roadU[k + 1], vRoad1), Ogre::Vector2(u0, vRoad1)};
                                this->pushSurfaceQuad(roadBatch, positions, normals, uvs);
                                continue;
                            }

                            // Raised span (sidewalk / median) or, on rural streets, a flat shoulder
                            const Ogre::Real lift = true == profile.raised ? curbHeight : 0.0f;
                            const Ogre::Vector3 positions[4] = {c0.positions[k] + c0.normals[k] * lift, c0.positions[k + 1] + c0.normals[k + 1] * lift, c1.positions[k + 1] + c1.normals[k + 1] * lift, c1.positions[k] + c1.normals[k] * lift};
                            const Ogre::Vector3 normals[4] = {c0.normals[k], c0.normals[k + 1], c1.normals[k + 1], c1.normals[k]};
                            const Ogre::Real width = std::abs(crossOffsets[k + 1] - crossOffsets[k]);
                            const Ogre::Real uw = width / std::max(0.5f, sidewalk);
                            const Ogre::Vector2 uvs[4] = {Ogre::Vector2(0.0f, vSide0), Ogre::Vector2(uw, vSide0), Ogre::Vector2(uw, vSide1), Ogre::Vector2(0.0f, vSide1)};
                            this->pushSurfaceQuad(curbBatch, positions, normals, uvs);

                            if (true == profile.raised)
                            {
                                // Kerb faces where the span meets the road, skirts at the outer street border
                                for (int border = 0; border < 2; ++border)
                                {
                                    const size_t index = 0 == border ? k : k + 1;
                                    const bool roadNeighbour = (0 == border && k > 0 && SPAN_ROAD == spanTypes[k - 1]) || (1 == border && k + 1 < spanTypes.size() && SPAN_ROAD == spanTypes[k + 1]);
                                    if (true == roadNeighbour)
                                    {
                                        // The kerb looks towards the neighbouring road vertex (for a median that is away from the centre line)
                                        const size_t roadIndex = 0 == border ? index - 1 : index + 1;
                                        pushKerb(curbBatch, c0.positions[index], c0.normals[index], c1.positions[index], c1.normals[index], c0.positions[roadIndex], vSide0, vSide1);
                                    }
                                    else
                                    {
                                        pushSkirt(curbBatch, c0.positions[index] + c0.normals[index] * curbHeight, c0.normals[index], c1.positions[index] + c1.normals[index] * curbHeight, c1.normals[index], c0.centre, vSide0, vSide1);
                                    }
                                }
                            }
                        }

                        if (false == areaOpen)
                        {
                            areaOpen = true;
                            areaStart = distance;
                            areaStartDir = c0.dir;
                        }
                    }

                    distance += segmentLength;

                    // Occupied areas in pieces of at most 16 m, closed at a gap and at the street end
                    const bool runEnds = false == c1.valid || s + 2 == sections.size();
                    if (true == areaOpen && (true == runEnds || distance - areaStart >= maxAreaLength))
                    {
                        const Ogre::Vector3 endDir = true == c1.valid ? c1.dir : c0.dir;
                        const Ogre::Vector3 centreDir = (areaStartDir + endDir).normalisedCopy();
                        const Ogre::Vector3 axis = (endDir - areaStartDir).squaredLength() > 1e-12f ? (endDir - areaStartDir) : (edge.b - edge.a);
                        this->planetLayoutAreas.push_back(toArea(centreDir, axis.normalisedCopy(), (distance - areaStart) * 0.5f + streetHalf * 0.5f, streetHalf + 0.5f));
                        areaOpen = false == runEnds;
                        areaStart = distance;
                        areaStartDir = endDir;
                    }
                }

                // Street ends that reach their junction
                if (true == sections.front().valid)
                {
                    nodeEnds[edge.keyA].push_back(PlanetStreetEnd{sections.front().dir});
                }
                if (true == sections.back().valid)
                {
                    nodeEnds[edge.keyB].push_back(PlanetStreetEnd{sections.back().dir});
                }
            }

            // ---- Junctions: built in the tangent plane of the node and laid onto the surface point by point ----
            struct JunctionEnd
            {
                Ogre::Real angle;
                Ogre::Vector2 d;
                Ogre::Vector2 l;
                Ogre::Real e;
            };
            auto intersectLines = [](const Ogre::Vector2& p0, const Ogre::Vector2& d0, const Ogre::Vector2& p1, const Ogre::Vector2& d1, Ogre::Vector2& out) -> bool
            {
                const Ogre::Real denominator = d0.x * d1.y - d0.y * d1.x;
                if (std::abs(denominator) < 1e-5f)
                {
                    return false;
                }
                const Ogre::Vector2 delta = p1 - p0;
                const Ogre::Real t = (delta.x * d1.y - delta.y * d1.x) / denominator;
                out = p0 + d0 * t;
                return true;
            };
            // Points along a polyline at equal fractions of its length
            auto resample = [](const std::vector<Ogre::Vector2>& line, size_t count) -> std::vector<Ogre::Vector2>
            {
                std::vector<Ogre::Vector2> result;
                if (true == line.empty() || count < 2)
                {
                    return line;
                }
                std::vector<Ogre::Real> lengths(1, 0.0f);
                for (size_t k = 1; k < line.size(); ++k)
                {
                    lengths.push_back(lengths.back() + (line[k] - line[k - 1]).length());
                }
                const Ogre::Real total = lengths.back();
                for (size_t k = 0; k < count; ++k)
                {
                    const Ogre::Real target = total * static_cast<Ogre::Real>(k) / static_cast<Ogre::Real>(count - 1);
                    size_t seg = 1;
                    while (seg + 1 < line.size() && lengths[seg] < target)
                    {
                        ++seg;
                    }
                    const Ogre::Real segmentLength = lengths[seg] - lengths[seg - 1];
                    const Ogre::Real f = segmentLength > 1e-6f ? Ogre::Math::Clamp((target - lengths[seg - 1]) / segmentLength, 0.0f, 1.0f) : 0.0f;
                    result.push_back(line[seg - 1] + (line[seg] - line[seg - 1]) * f);
                }
                return result;
            };

            for (const auto& entry : nodeEnds)
            {
                const auto dirIt = nodeDirs.find(entry.first);
                if (dirIt == nodeDirs.end() || true == entry.second.empty())
                {
                    continue;
                }
                const Ogre::Vector3 nodeDir = dirIt->second;
                const Ogre::Vector3 t1 = nodeDir.perpendicular().normalisedCopy();
                const Ogre::Vector3 t2 = nodeDir.crossProduct(t1).normalisedCopy();

                std::vector<JunctionEnd> ends;
                for (const PlanetStreetEnd& streetEnd : entry.second)
                {
                    const Ogre::Vector3 delta = streetEnd.dir - nodeDir * streetEnd.dir.dotProduct(nodeDir);
                    Ogre::Vector2 d(delta.dotProduct(t1), delta.dotProduct(t2));
                    const Ogre::Real length = d.length();
                    if (length < 1e-9f)
                    {
                        continue;
                    }
                    d /= length;
                    JunctionEnd junctionEnd;
                    junctionEnd.d = d;
                    junctionEnd.l = Ogre::Vector2(-d.y, d.x);
                    junctionEnd.angle = std::atan2(d.y, d.x);
                    junctionEnd.e = std::acos(Ogre::Math::Clamp(streetEnd.dir.dotProduct(nodeDir), -1.0f, 1.0f)) * worldRadius;
                    ends.push_back(junctionEnd);
                }
                if (true == ends.empty())
                {
                    continue;
                }
                std::sort(ends.begin(), ends.end(),
                    [](const JunctionEnd& lhs, const JunctionEnd& rhs)
                    {
                        return lhs.angle < rhs.angle;
                    });
                // Two ends in (almost) the same direction are the same street: a gap of nearly zero would be taken as a dead end
                // and the lines of both borders would meet far away from the junction
                {
                    const Ogre::Real minEndAngle = Ogre::Degree(2.0f).valueRadians();
                    std::vector<JunctionEnd> uniqueEnds;
                    for (const JunctionEnd& junctionEnd : ends)
                    {
                        if (false == uniqueEnds.empty() && junctionEnd.angle - uniqueEnds.back().angle < minEndAngle)
                        {
                            continue;
                        }
                        uniqueEnds.push_back(junctionEnd);
                    }
                    if (uniqueEnds.size() > 1u && uniqueEnds.front().angle + twoPi - uniqueEnds.back().angle < minEndAngle)
                    {
                        uniqueEnds.pop_back();
                    }
                    ends.swap(uniqueEnds);
                }

                Ogre::Vector3 centre;
                Ogre::Vector3 centreNormal;
                if (false == surfacePoint(nodeDir, PLANET_ROAD_LIFT, centre, centreNormal))
                {
                    continue;
                }
                auto toSurface = [&](const Ogre::Vector2& p, Ogre::Real lift, Ogre::Vector3& outPosition, Ogre::Vector3& outNormal) -> bool
                {
                    return surfacePoint(offsetDir(nodeDir, t1 * p.x + t2 * p.y), lift, outPosition, outNormal);
                };
                auto planarUv = [](const Ogre::Vector2& p, Ogre::Real size) -> Ogre::Vector2
                {
                    return Ogre::Vector2(0.5f + p.x / size, 0.5f + p.y / size);
                };

                // Road outline counter-clockwise around the node
                std::vector<Ogre::Vector2> roadOutline;
                for (size_t i = 0; i < ends.size(); ++i)
                {
                    const JunctionEnd& ei = ends[i];
                    const JunctionEnd& ej = ends[(i + 1) % ends.size()];
                    Ogre::Real gap = ej.angle - ei.angle;
                    if (1u == ends.size())
                    {
                        gap = twoPi;
                    }
                    else if (gap <= 0.0f)
                    {
                        gap += twoPi;
                    }

                    const Ogre::Vector2 rightI = ei.d * ei.e - ei.l * roadOuter;
                    const Ogre::Vector2 leftI = ei.d * ei.e + ei.l * roadOuter;
                    const Ogre::Vector2 outerLeftI = ei.d * ei.e + ei.l * streetHalf;
                    const Ogre::Vector2 rightJ = ej.d * ej.e - ej.l * roadOuter;
                    const Ogre::Vector2 outerRightJ = ej.d * ej.e - ej.l * streetHalf;
                    // A corner point must stay at the junction: nearly parallel borders meet far away and would stretch a triangle over the planet
                    const Ogre::Real maxCornerReach = std::max(ei.e, ej.e) + streetHalf * 2.0f;
                    auto cornerNear = [maxCornerReach](const Ogre::Vector2& p) -> bool
                    {
                        return p.length() <= maxCornerReach;
                    };

                    // Inner chain = road border from the left edge of street i to the right edge of street j, outer chain = sidewalk border
                    std::vector<Ogre::Vector2> inner;
                    std::vector<Ogre::Vector2> outer;
                    inner.push_back(leftI);
                    outer.push_back(outerLeftI);

                    const Ogre::Real gapDegrees = Ogre::Radian(gap).valueDegrees();
                    if (gapDegrees >= 345.0f)
                    {
                        // Dead end: the street is closed behind the node, the sidewalk runs around it. Also a dock point for a road to another city.
                        inner.push_back(-ei.d * roadOuter + ei.l * roadOuter);
                        inner.push_back(-ei.d * roadOuter - ei.l * roadOuter);
                        outer.push_back(-ei.d * streetHalf + ei.l * streetHalf);
                        outer.push_back(-ei.d * streetHalf - ei.l * streetHalf);

                        PlanetTerraComponent::SurfaceInfo dockInfo;
                        if (true == this->planetTerraComponent->sampleSurfaceInfo(nodeDir, dockInfo, true))
                        {
                            PlanetDockPoint dock;
                            dock.localPosition = dockInfo.localPos;
                            dock.localDirection = -(t1 * ei.d.x + t2 * ei.d.y);
                            this->planetDockPoints.push_back(dock);
                        }
                    }
                    else if (gapDegrees > 200.0f)
                    {
                        // Outer side of a bend: sharp corner where both borders meet
                        Ogre::Vector2 corner;
                        if (true == intersectLines(leftI, ei.d, rightJ, ej.d, corner) && true == cornerNear(corner))
                        {
                            inner.push_back(corner);
                        }
                        Ogre::Vector2 outerCorner;
                        if (true == intersectLines(outerLeftI, ei.d, outerRightJ, ej.d, outerCorner) && true == cornerNear(outerCorner))
                        {
                            outer.push_back(outerCorner);
                        }
                    }
                    else if (gapDegrees < 160.0f)
                    {
                        // Inner corner: rounded kerb
                        Ogre::Vector2 corner;
                        if (true == intersectLines(leftI, ei.d, rightJ, ej.d, corner) && true == cornerNear(corner))
                        {
                            const Ogre::Real halfGap = gap * 0.5f;
                            const Ogre::Real available = std::max(0.0f, std::min(ei.e - corner.dotProduct(ei.d), ej.e - corner.dotProduct(ej.d)) * 0.95f);
                            const Ogre::Real tangentLength = std::min(profile.cornerRadius / std::tan(halfGap), available);
                            if (tangentLength > 0.05f)
                            {
                                const Ogre::Real radius = tangentLength * std::tan(halfGap);
                                const Ogre::Vector2 tangentI = corner + ei.d * tangentLength;
                                const Ogre::Vector2 tangentJ = corner + ej.d * tangentLength;
                                Ogre::Vector2 bisector = ei.d + ej.d;
                                bisector.normalise();
                                const Ogre::Vector2 arcCentre = corner + bisector * (radius / std::sin(halfGap));
                                const Ogre::Vector2 fromI = tangentI - arcCentre;
                                const Ogre::Vector2 fromJ = tangentJ - arcCentre;
                                const Ogre::Real startAngle = std::atan2(fromI.y, fromI.x);
                                Ogre::Real sweep = std::atan2(fromJ.y, fromJ.x) - startAngle;
                                while (sweep > Ogre::Math::PI)
                                {
                                    sweep -= twoPi;
                                }
                                while (sweep < -Ogre::Math::PI)
                                {
                                    sweep += twoPi;
                                }
                                const int arcSteps = 6;
                                for (int k = 0; k <= arcSteps; ++k)
                                {
                                    const Ogre::Real angle = startAngle + sweep * static_cast<Ogre::Real>(k) / static_cast<Ogre::Real>(arcSteps);
                                    inner.push_back(arcCentre + Ogre::Vector2(std::cos(angle), std::sin(angle)) * radius);
                                }
                            }
                            else
                            {
                                inner.push_back(corner);
                            }
                        }
                        Ogre::Vector2 outerCorner;
                        if (true == intersectLines(outerLeftI, ei.d, outerRightJ, ej.d, outerCorner) && true == cornerNear(outerCorner))
                        {
                            outer.push_back(outerCorner);
                        }
                    }
                    // Between 160 and 200 degrees the borders simply run straight on

                    inner.push_back(rightJ);
                    outer.push_back(outerRightJ);

                    // Road outline: right edge of i, then the inner chain (left edge of i ... right edge of j)
                    roadOutline.push_back(rightI);
                    for (const Ogre::Vector2& p : inner)
                    {
                        roadOutline.push_back(p);
                    }
                    roadOutline.pop_back();

                    // Sidewalk corner between the two chains, resampled to the same point count
                    if (sidewalk > 0.01f)
                    {
                        const size_t count = std::max<size_t>(inner.size(), 5u);
                        const std::vector<Ogre::Vector2> innerPoints = resample(inner, count);
                        const std::vector<Ogre::Vector2> outerPoints = resample(outer, count);
                        const Ogre::Real lift = true == profile.raised ? raisedLift : PLANET_ROAD_LIFT;
                        std::vector<Ogre::Vector3> innerLow(count), innerNormal(count), outerTop(count), outerNormal(count);
                        bool valid = true;
                        for (size_t k = 0; k < count && true == valid; ++k)
                        {
                            valid = toSurface(innerPoints[k], PLANET_ROAD_LIFT, innerLow[k], innerNormal[k]) && toSurface(outerPoints[k], lift, outerTop[k], outerNormal[k]);
                        }
                        if (true == valid)
                        {
                            const Ogre::Real raise = true == profile.raised ? curbHeight : 0.0f;
                            for (size_t k = 0; k + 1 < count; ++k)
                            {
                                const Ogre::Vector3 positions[4] = {innerLow[k] + innerNormal[k] * raise, outerTop[k], outerTop[k + 1], innerLow[k + 1] + innerNormal[k + 1] * raise};
                                const Ogre::Vector3 normals[4] = {innerNormal[k], outerNormal[k], outerNormal[k + 1], innerNormal[k + 1]};
                                const Ogre::Real size = std::max(0.5f, sidewalk);
                                const Ogre::Vector2 uvs[4] = {planarUv(innerPoints[k], size), planarUv(outerPoints[k], size), planarUv(outerPoints[k + 1], size), planarUv(innerPoints[k + 1], size)};
                                this->pushSurfaceQuad(curbBatch, positions, normals, uvs);
                                if (true == profile.raised)
                                {
                                    const Ogre::Real u0 = static_cast<Ogre::Real>(k) / static_cast<Ogre::Real>(count - 1);
                                    const Ogre::Real u1 = static_cast<Ogre::Real>(k + 1) / static_cast<Ogre::Real>(count - 1);
                                    pushKerb(curbBatch, innerLow[k], innerNormal[k], innerLow[k + 1], innerNormal[k + 1], centre, u0, u1);
                                    pushSkirt(curbBatch, outerTop[k], outerNormal[k], outerTop[k + 1], outerNormal[k + 1], centre, u0, u1);
                                }
                            }
                        }
                    }

                    // Boulevard: the median ends at the junction with a kerb face towards the node
                    if (true == profile.boulevard && true == profile.raised)
                    {
                        Ogre::Vector3 p0, n0, p1, n1;
                        if (true == toSurface(ei.d * ei.e - ei.l * roadInner, PLANET_ROAD_LIFT, p0, n0) && true == toSurface(ei.d * ei.e + ei.l * roadInner, PLANET_ROAD_LIFT, p1, n1))
                        {
                            pushKerb(curbBatch, p0, n0, p1, n1, centre, 0.0f, 1.0f);
                        }
                    }
                }

                // Road surface: fan from the node over the outline
                if (roadOutline.size() >= 3u)
                {
                    std::vector<Ogre::Vector3> outlinePositions(roadOutline.size());
                    std::vector<Ogre::Vector3> outlineNormals(roadOutline.size());
                    bool valid = true;
                    for (size_t k = 0; k < roadOutline.size() && true == valid; ++k)
                    {
                        valid = toSurface(roadOutline[k], PLANET_ROAD_LIFT, outlinePositions[k], outlineNormals[k]);
                    }
                    if (true == valid)
                    {
                        const Ogre::Real size = std::max(1.0f, carriageWidth);
                        for (size_t k = 0; k < roadOutline.size(); ++k)
                        {
                            const size_t next = (k + 1) % roadOutline.size();
                            const Ogre::Vector3 positions[3] = {centre, outlinePositions[k], outlinePositions[next]};
                            const Ogre::Vector3 normals[3] = {centreNormal, outlineNormals[k], outlineNormals[next]};
                            const Ogre::Vector2 uvs[3] = {planarUv(Ogre::Vector2::ZERO, size), planarUv(roadOutline[k], size), planarUv(roadOutline[next], size)};
                            this->pushSurfaceTriangle(roadBatch, positions, normals, uvs);
                        }
                    }
                }

                this->planetLayoutAreas.push_back(toArea(nodeDir, t1, streetHalf * 1.2f + 0.5f, streetHalf * 1.2f + 0.5f));
            }
        }

        // ---- Plazas at the cube corners: paved surface at sidewalk level over the inner block ----
        for (const PlanetBlock& block : blocks)
        {
            if (false == block.plaza)
            {
                continue;
            }

            const Ogre::Real midA = (block.a0 + block.a1) * 0.5f;
            const Ogre::Real midB = (block.b0 + block.b1) * 0.5f;
            const Ogre::Real widthA = worldRadius * std::acos(Ogre::Math::Clamp(planetCubeDirection(block.face, block.a0, midB).dotProduct(planetCubeDirection(block.face, block.a1, midB)), -1.0f, 1.0f));
            const Ogre::Real depthB = worldRadius * std::acos(Ogre::Math::Clamp(planetCubeDirection(block.face, midA, block.b0).dotProduct(planetCubeDirection(block.face, midA, block.b1)), -1.0f, 1.0f));
            if (widthA <= streetHalf * 2.0f + 1.0f || depthB <= streetHalf * 2.0f + 1.0f)
            {
                continue;
            }
            const Ogre::Real insetA = streetHalf / widthA * (block.a1 - block.a0);
            const Ogre::Real insetB = streetHalf / depthB * (block.b1 - block.b0);
            const int grid = 8;

            Ogre::Vector3 positions[grid + 1][grid + 1];
            Ogre::Vector3 normals[grid + 1][grid + 1];
            bool valid[grid + 1][grid + 1];
            for (int ga = 0; ga <= grid; ++ga)
            {
                for (int gb = 0; gb <= grid; ++gb)
                {
                    const Ogre::Real a = block.a0 + insetA + (block.a1 - block.a0 - insetA * 2.0f) * static_cast<Ogre::Real>(ga) / static_cast<Ogre::Real>(grid);
                    const Ogre::Real b = block.b0 + insetB + (block.b1 - block.b0 - insetB * 2.0f) * static_cast<Ogre::Real>(gb) / static_cast<Ogre::Real>(grid);
                    PlanetTerraComponent::SurfaceInfo info;
                    valid[ga][gb] = this->planetTerraComponent->sampleSurfaceInfo(planetCubeDirection(block.face, a, b), info, true) && false == (true == avoidWater && true == info.underWater) && false == layerForbidsStreet(info);
                    if (true == valid[ga][gb])
                    {
                        normals[ga][gb] = this->planetDirectionToCity(info.localNormal);
                        positions[ga][gb] = this->planetLocalToCity(info.localPos) + normals[ga][gb] * (PLANET_ROAD_LIFT + curbHeight);
                    }
                }
            }

            const Ogre::Real tileA = (widthA - streetHalf * 2.0f) / static_cast<Ogre::Real>(grid) / 4.0f;
            const Ogre::Real tileB = (depthB - streetHalf * 2.0f) / static_cast<Ogre::Real>(grid) / 4.0f;
            for (int ga = 0; ga < grid; ++ga)
            {
                for (int gb = 0; gb < grid; ++gb)
                {
                    if (false == valid[ga][gb] || false == valid[ga + 1][gb] || false == valid[ga + 1][gb + 1] || false == valid[ga][gb + 1])
                    {
                        continue;
                    }
                    const Ogre::Vector3 quadPositions[4] = {positions[ga][gb], positions[ga + 1][gb], positions[ga + 1][gb + 1], positions[ga][gb + 1]};
                    const Ogre::Vector3 quadNormals[4] = {normals[ga][gb], normals[ga + 1][gb], normals[ga + 1][gb + 1], normals[ga][gb + 1]};
                    const Ogre::Vector2 uvs[4] = {Ogre::Vector2(ga * tileA, gb * tileB), Ogre::Vector2((ga + 1) * tileA, gb * tileB), Ogre::Vector2((ga + 1) * tileA, (gb + 1) * tileB), Ogre::Vector2(ga * tileA, (gb + 1) * tileB)};
                    this->pushSurfaceQuad(curbBatch, quadPositions, quadNormals, uvs);
                }
            }

            const Ogre::Vector3 axisU = planetCubeDirection(block.face, block.a1, midB) - planetCubeDirection(block.face, block.a0, midB);
            this->planetLayoutAreas.push_back(toArea(block.centreDir, axisU.normalisedCopy(), widthA * 0.5f, depthB * 0.5f));
        }
    }

    void ProceduralCityComponent::ensurePlanetInfrastructure(void)
    {
        if (false == this->isPlanetLayout() || true == this->planetInfraValid)
        {
            return;
        }
        // Scene load: the streets are not in the .citydata, the layout is computed again (deterministic, no buildings emitted)
        this->generatePlanetCityLayout(false);
    }

    // =========================================================================
    // Planet tiles: streaming, LOD
    // =========================================================================

    void ProceduralCityComponent::planetCubeCoordinates(const Ogre::Vector3& dir, int& outFace, Ogre::Real& outA, Ogre::Real& outB)
    {
        // The face whose axis is nearest to the direction, then the angles back from the tangents (inverse of planetCubeDirection)
        outFace = 0;
        Ogre::Real best = -2.0f;
        for (int f = 0; f < 6; ++f)
        {
            const Ogre::Real d = dir.dotProduct(PLANET_FACE_AXIS[f]);
            if (d > best)
            {
                best = d;
                outFace = f;
            }
        }
        const Ogre::Real axisDot = std::max(1e-6f, best);
        outA = std::atan(dir.dotProduct(PLANET_FACE_U[outFace]) / axisDot);
        outB = std::atan(dir.dotProduct(PLANET_FACE_V[outFace]) / axisDot);
    }

    Ogre::String ProceduralCityComponent::getSlotDatablockName(unsigned int slot) const
    {
        if (ROAD_SLOT == slot)
        {
            return this->roadDatablockAttr->getString();
        }
        if (CURB_SLOT == slot)
        {
            return this->curbDatablockAttr->getString();
        }
        if (slot >= INFRA_BATCH_OFFSET)
        {
            return Ogre::String();
        }

        // Same assignment as createCityOnRenderThread: per variant face, roof, window, trim from district 0, then door and garage
        const unsigned int vi = slot / SLOTS_PER_VARIANT;
        const unsigned int s = slot % SLOTS_PER_VARIANT;
        if (4u == s)
        {
            return (vi % 2u == 0u) ? this->doorDatablockAttr->getString() : Ogre::String("city_door_02");
        }
        if (5u == s)
        {
            return this->garageDatablockAttr->getString();
        }
        if (true == this->districts.empty())
        {
            return Ogre::String();
        }
        const CityDistrict& district = this->districts[0];
        switch (s)
        {
        case 0u:
            return district.faceDatablocks[vi % 6u];
        case 1u:
            return district.roofDatablocks[vi % 3u];
        case 2u:
            return district.windowDatablocks[vi % 4u];
        default:
            return district.trimDatablocks[vi % 2u];
        }
    }

    void ProceduralCityComponent::buildCitySubMesh(Ogre::VaoManager* vaoManager, Ogre::MeshPtr& mesh, const CityBatch& batch, Ogre::Vector3& minBounds, Ogre::Vector3& maxBounds)
    {
        Ogre::VertexElement2Vec elements;
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

        Ogre::SubMesh* subMesh = mesh->createSubMesh();
        const size_t numVertices = batch.numVertices;
        float* dst = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(numVertices * 12u * sizeof(float), Ogre::MEMCATEGORY_GEOMETRY));
        for (size_t v = 0; v < numVertices; ++v)
        {
            const size_t s = v * 8u;
            const size_t d = v * 12u;
            const Ogre::Vector3 position(batch.rawVertices[s + 0], batch.rawVertices[s + 1], batch.rawVertices[s + 2]);
            const Ogre::Vector3 normal(batch.rawVertices[s + 3], batch.rawVertices[s + 4], batch.rawVertices[s + 5]);
            minBounds.makeFloor(position);
            maxBounds.makeCeil(position);
            const Ogre::Vector3 tangent = std::abs(normal.y) < 0.9f ? Ogre::Vector3::UNIT_Y.crossProduct(normal).normalisedCopy() : normal.crossProduct(Ogre::Vector3::UNIT_X).normalisedCopy();
            dst[d + 0] = position.x;
            dst[d + 1] = position.y;
            dst[d + 2] = position.z;
            dst[d + 3] = normal.x;
            dst[d + 4] = normal.y;
            dst[d + 5] = normal.z;
            dst[d + 6] = tangent.x;
            dst[d + 7] = tangent.y;
            dst[d + 8] = tangent.z;
            dst[d + 9] = 1.0f;
            dst[d + 10] = batch.rawVertices[s + 6];
            dst[d + 11] = batch.rawVertices[s + 7];
        }

        Ogre::VertexBufferPacked* vertexBuffer = nullptr;
        try
        {
            vertexBuffer = vaoManager->createVertexBuffer(elements, numVertices, Ogre::BT_IMMUTABLE, dst, true);
        }
        catch (Ogre::Exception& e)
        {
            OGRE_FREE_SIMD(dst, Ogre::MEMCATEGORY_GEOMETRY);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Tile VB fail slot " + Ogre::StringConverter::toString(batch.materialSlot) + ": " + e.getDescription());
            return;
        }

        const size_t numIndices = batch.rawIndices.size();
        Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(numIndices * sizeof(Ogre::uint32), Ogre::MEMCATEGORY_GEOMETRY));
        memcpy(indexData, batch.rawIndices.data(), numIndices * sizeof(Ogre::uint32));
        Ogre::IndexBufferPacked* indexBuffer = nullptr;
        try
        {
            indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, numIndices, Ogre::BT_IMMUTABLE, indexData, true);
        }
        catch (Ogre::Exception& e)
        {
            OGRE_FREE_SIMD(indexData, Ogre::MEMCATEGORY_GEOMETRY);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Tile IB fail slot " + Ogre::StringConverter::toString(batch.materialSlot) + ": " + e.getDescription());
            return;
        }

        Ogre::VertexBufferPackedVec vertexBuffers;
        vertexBuffers.push_back(vertexBuffer);
        Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);
        subMesh->mVao[Ogre::VpNormal].push_back(vao);
        subMesh->mVao[Ogre::VpShadow].push_back(vao);
    }

    void ProceduralCityComponent::destroyTileObjectsOnRenderThread(size_t tileIndex)
    {
        if (tileIndex >= this->cityTileRenders.size() || nullptr == this->gameObjectPtr)
        {
            return;
        }
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        CityTileRender& render = this->cityTileRenders[tileIndex];
        if (nullptr != render.node)
        {
            render.node->detachAllObjects();
            sceneManager->destroySceneNode(render.node);
        }
        if (nullptr != render.item)
        {
            sceneManager->destroyItem(render.item);
        }
        if (false == render.meshName.empty())
        {
            Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().getByName(render.meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
            if (false == mesh.isNull())
            {
                Ogre::MeshManager::getSingleton().remove(mesh->getHandle());
            }
        }
        render = CityTileRender();
    }

    void ProceduralCityComponent::destroyPlanetTilesOnRenderThread(void)
    {
        for (size_t i = 0; i < this->cityTileRenders.size(); ++i)
        {
            this->destroyTileObjectsOnRenderThread(i);
        }
    }

    void ProceduralCityComponent::computePlanetFoundation(const BuildingInstance& building) const
    {
        building.foundationLift = 0.0f;
        building.foundationDepth = 0.0f;
        if (nullptr == this->planetTerraComponent)
        {
            // Planet unknown right now: measured the next time it is known
            building.hasFoundationCache = false;
            return;
        }
        if (false == this->isPlanetLayout())
        {
            building.hasFoundationCache = true;
            return;
        }
        building.hasFoundationCache = true;

        const Ogre::Real averageScale = std::max(0.0001f, (std::abs(this->planetScale.x) + std::abs(this->planetScale.y) + std::abs(this->planetScale.z)) / 3.0f);
        const Ogre::Vector3 origin(building.position.x, building.groundHeight, building.position.z);
        const Ogre::Real baseRadius = this->cityToPlanetLocal(origin).length();
        const Ogre::Real hw = building.footprint.x * 0.5f;
        const Ogre::Real hd = building.footprint.z * 0.5f;
        const Ogre::Vector2 corners[5] = {Ogre::Vector2(0.0f, 0.0f), Ogre::Vector2(-hw, -hd), Ogre::Vector2(hw, -hd), Ogre::Vector2(hw, hd), Ogre::Vector2(-hw, hd)};

        Ogre::Real highest = 0.0f;
        Ogre::Real lowest = 0.0f;
        for (const Ogre::Vector2& corner : corners)
        {
            const Ogre::Vector3 cornerLocal = this->cityToPlanetLocal(origin + building.orientation * Ogre::Vector3(corner.x, 0.0f, corner.y));
            PlanetTerraComponent::SurfaceInfo info;
            if (false == this->planetTerraComponent->sampleSurfaceInfo(cornerLocal, info, true))
            {
                continue;
            }
            const Ogre::Real offset = (info.localPos.length() - baseRadius) * averageScale;
            highest = std::max(highest, offset);
            lowest = std::min(lowest, offset);
        }
        building.foundationLift = std::max(0.0f, highest);
        building.foundationDepth = std::max(0.0f, building.foundationLift - lowest);
    }

    void ProceduralCityComponent::generateBuildingLodGeometry(const BuildingInstance& building, int lod, std::vector<CityBatch>& batches)
    {
        const unsigned int vi = building.variantSeed % NUM_BUILDING_VARIANTS;
        const unsigned int base = vi * SLOTS_PER_VARIANT;

        // Built upright at the origin (forward = +Z, up = +Y), then moved like the full building
        const Ogre::Real hw = building.footprint.x * 0.5f;
        const Ogre::Real hd = building.footprint.z * 0.5f;
        const Ogre::Real wh = building.footprint.y;
        if (false == building.hasFoundationCache)
        {
            this->computePlanetFoundation(building);
        }
        // The walls reach down to the lowest footprint corner (foundation), the building stands on the highest one
        const Ogre::Real y0 = -(CITY_SINK_DEPTH + building.extraSinkDepth + building.foundationDepth);
        const Ogre::Real wallTile = 3.0f;

        const Ogre::Vector3 wallDir = Ogre::Vector3::UNIT_Z;
        const Ogre::Vector3 up = Ogre::Vector3::UNIT_Y;
        const Ogre::Vector3 right = wallDir.crossProduct(up);

        const Ogre::Vector3 flb = Ogre::Vector3(0.0f, y0, 0.0f) - right * hw - wallDir * hd;
        const Ogre::Vector3 frb = Ogre::Vector3(0.0f, y0, 0.0f) + right * hw - wallDir * hd;
        const Ogre::Vector3 brb = Ogre::Vector3(0.0f, y0, 0.0f) + right * hw + wallDir * hd;
        const Ogre::Vector3 blb = Ogre::Vector3(0.0f, y0, 0.0f) - right * hw + wallDir * hd;
        const Ogre::Real height = wh - y0;
        const Ogre::Vector3 flt = flb + up * height;
        const Ogre::Vector3 frt = frb + up * height;
        const Ogre::Vector3 brt = brb + up * height;
        const Ogre::Vector3 blt = blb + up * height;

        CityBatch walls;
        CityBatch roof;
        auto pushFace = [this](CityBatch& batch, const Ogre::Vector3& p0, const Ogre::Vector3& p1, const Ogre::Vector3& p2, const Ogre::Vector3& p3, const Ogre::Vector3& normal, Ogre::Real uLen, Ogre::Real vLen)
        {
            const Ogre::Vector3 positions[4] = {p0, p1, p2, p3};
            const Ogre::Vector3 normals[4] = {normal, normal, normal, normal};
            const Ogre::Vector2 uvs[4] = {Ogre::Vector2(0.0f, 0.0f), Ogre::Vector2(uLen, 0.0f), Ogre::Vector2(uLen, vLen), Ogre::Vector2(0.0f, vLen)};
            this->pushSurfaceQuad(batch, positions, normals, uvs);
        };

        pushFace(walls, flb, frb, frt, flt, -wallDir, building.footprint.x / wallTile, height / wallTile);
        pushFace(walls, brb, blb, blt, brt, wallDir, building.footprint.x / wallTile, height / wallTile);
        pushFace(walls, blb, flb, flt, blt, -right, building.footprint.z / wallTile, height / wallTile);
        pushFace(walls, frb, brb, brt, frt, right, building.footprint.z / wallTile, height / wallTile);

        const bool pitched = 1 == lod && 0u != building.roofType && wh <= 15.0f;
        if (true == pitched)
        {
            // Gable roof over the whole depth (the full building has a hip or a shorter ridge, at this distance the shape is enough)
            const Ogre::Real roofH = hw * 0.5f + building.roofPitch * hw;
            const Ogre::Vector3 ridgeF = Ogre::Vector3(0.0f, wh + roofH, -hd);
            const Ogre::Vector3 ridgeB = Ogre::Vector3(0.0f, wh + roofH, hd);
            const Ogre::Vector3 slopeNormalRight = (right + up).normalisedCopy();
            const Ogre::Vector3 slopeNormalLeft = (-right + up).normalisedCopy();
            pushFace(roof, frt, brt, ridgeB, ridgeF, slopeNormalRight, building.footprint.z / wallTile, hw / wallTile);
            pushFace(roof, blt, flt, ridgeF, ridgeB, slopeNormalLeft, building.footprint.z / wallTile, hw / wallTile);
            {
                const Ogre::Vector3 positions[3] = {flt, frt, ridgeF};
                const Ogre::Vector3 normals[3] = {-wallDir, -wallDir, -wallDir};
                const Ogre::Vector2 uvs[3] = {Ogre::Vector2(0.0f, 0.0f), Ogre::Vector2(building.footprint.x / wallTile, 0.0f), Ogre::Vector2(hw / wallTile, roofH / wallTile)};
                this->pushSurfaceTriangle(walls, positions, normals, uvs);
            }
            {
                const Ogre::Vector3 positions[3] = {brt, blt, ridgeB};
                const Ogre::Vector3 normals[3] = {wallDir, wallDir, wallDir};
                const Ogre::Vector2 uvs[3] = {Ogre::Vector2(0.0f, 0.0f), Ogre::Vector2(building.footprint.x / wallTile, 0.0f), Ogre::Vector2(hw / wallTile, roofH / wallTile)};
                this->pushSurfaceTriangle(walls, positions, normals, uvs);
            }
        }
        else
        {
            pushFace(1 == lod ? roof : walls, flt, frt, brt, blt, up, building.footprint.x / wallTile, building.footprint.z / wallTile);
        }

        const Ogre::Vector3 origin = Ogre::Vector3(building.position.x, building.groundHeight, building.position.z) + building.orientation * Ogre::Vector3(0.0f, building.foundationLift, 0.0f);
        appendTransformedGeometry(walls.rawVertices, walls.rawIndices, walls.numVertices, origin, building.orientation, batches[base + 0].rawVertices, batches[base + 0].rawIndices, batches[base + 0].numVertices);
        appendTransformedGeometry(roof.rawVertices, roof.rawIndices, roof.numVertices, origin, building.orientation, batches[base + 1].rawVertices, batches[base + 1].rawIndices, batches[base + 1].numVertices);
    }

    std::vector<CityBatch> ProceduralCityComponent::buildTileGeometry(const CityTile& tile, int lod)
    {
        std::vector<CityBatch> batches(TOTAL_CITY_BATCHES);
        for (unsigned int s = 0; s < TOTAL_CITY_BATCHES; ++s)
        {
            batches[s].materialSlot = s;
        }

        for (const size_t buildingIndex : tile.buildings)
        {
            if (buildingIndex >= this->storedBuildings.size())
            {
                continue;
            }
            const BuildingInstance& building = this->storedBuildings[buildingIndex];
            if (building.archetypeIdx >= this->districts.size())
            {
                continue;
            }
            if (0 == lod)
            {
                const unsigned int vi = building.variantSeed % NUM_BUILDING_VARIANTS;
                const unsigned int base = vi * SLOTS_PER_VARIANT;
                this->generateBuildingGeometry(building, this->districts[building.archetypeIdx], this->cityOrigin, batches[base + 0].rawVertices, batches[base + 0].rawIndices, batches[base + 0].numVertices, batches[base + 1].rawVertices,
                    batches[base + 1].rawIndices, batches[base + 1].numVertices, batches[base + 2].rawVertices, batches[base + 2].rawIndices, batches[base + 2].numVertices, batches[base + 3].rawVertices, batches[base + 3].rawIndices,
                    batches[base + 3].numVertices, batches[base + 4].rawVertices, batches[base + 4].rawIndices, batches[base + 4].numVertices, batches[base + 5].rawVertices, batches[base + 5].rawIndices, batches[base + 5].numVertices);
            }
            else
            {
                this->generateBuildingLodGeometry(building, lod, batches);
            }
        }

        // Streets and plazas up to the middle ring; beyond it they are only a few pixels wide
        if (lod <= 1)
        {
            appendTransformedGeometry(tile.road.rawVertices, tile.road.rawIndices, tile.road.numVertices, Ogre::Vector3::ZERO, Ogre::Quaternion::IDENTITY, batches[ROAD_SLOT].rawVertices, batches[ROAD_SLOT].rawIndices, batches[ROAD_SLOT].numVertices);
            appendTransformedGeometry(tile.curb.rawVertices, tile.curb.rawIndices, tile.curb.numVertices, Ogre::Vector3::ZERO, Ogre::Quaternion::IDENTITY, batches[CURB_SLOT].rawVertices, batches[CURB_SLOT].rawIndices, batches[CURB_SLOT].numVertices);
        }

        // City-local -> tile-local (small coordinates around the tile node)
        for (CityBatch& batch : batches)
        {
            for (size_t v = 0; v < batch.numVertices; ++v)
            {
                const size_t s = v * 8u;
                const Ogre::Vector3 position = tile.cityToTileRotation * Ogre::Vector3(batch.rawVertices[s + 0], batch.rawVertices[s + 1], batch.rawVertices[s + 2]) + tile.cityToTileOffset;
                const Ogre::Vector3 normal = tile.cityToTileRotation * Ogre::Vector3(batch.rawVertices[s + 3], batch.rawVertices[s + 4], batch.rawVertices[s + 5]);
                batch.rawVertices[s + 0] = position.x;
                batch.rawVertices[s + 1] = position.y;
                batch.rawVertices[s + 2] = position.z;
                batch.rawVertices[s + 3] = normal.x;
                batch.rawVertices[s + 4] = normal.y;
                batch.rawVertices[s + 5] = normal.z;
            }
        }
        return batches;
    }

    void ProceduralCityComponent::buildPlanetTiles(bool keepShown)
    {
        const bool planetReady = true == this->isPlanetLayout() && nullptr != this->planetTerraComponent->getOwner();
        const Ogre::Real tileSize = std::max(16.0f, this->tileSizeAttr->getReal());
        const int tilesPerFace = std::max(1, std::min(4096, static_cast<int>(std::floor(Ogre::Math::HALF_PI * this->planetRadius / tileSize + 0.5f))));
        const unsigned long planetId = true == planetReady ? this->planetTerraComponent->getOwner()->getId() : 0ul;
        // Old tiles can only be kept when the tile grid is still the same
        keepShown = keepShown && true == planetReady && tilesPerFace == this->tilesPerFaceCurrent && planetId == this->tilePlanetId && false == this->cityTiles.empty();

        std::vector<CityTile> oldTiles;
        if (true == keepShown)
        {
            oldTiles.swap(this->cityTiles);
        }
        else
        {
            // Old tiles and a unified city mesh from an earlier flat / tangent generation go first, their collision too
            this->destroyPlanetCollision();
            GraphicsModule::getInstance()->enqueueAndWait(
                [this]()
                {
                    this->destroyPlanetTilesOnRenderThread();
                    this->destroyCityOnRenderThread();
                },
                "ProceduralCityComponent::BuildPlanetTiles_Destroy");
            this->cityTileRenders.clear();
        }
        this->cityTiles.clear();
        this->tilePlanetId = 0ul;
        this->tilesPerFaceCurrent = 0;

        if (false == planetReady)
        {
            if (true == keepShown || false == this->cityTileRenders.empty())
            {
                GraphicsModule::getInstance()->enqueueAndWait(
                    [this]()
                    {
                        this->destroyPlanetTilesOnRenderThread();
                    },
                    "ProceduralCityComponent::BuildPlanetTiles_DestroyKept");
                this->cityTileRenders.clear();
            }
            return;
        }

        const auto startTime = std::chrono::high_resolution_clock::now();

        this->tilePlanetId = planetId;
        this->tilesPerFaceCurrent = tilesPerFace;
        this->tileAverageScale = std::max(0.0001f, (std::abs(this->planetScale.x) + std::abs(this->planetScale.y) + std::abs(this->planetScale.z)) / 3.0f);
        this->tileRadiusLocal = this->planetRadius / this->tileAverageScale;

        const Ogre::Real tileStep = Ogre::Math::HALF_PI / static_cast<Ogre::Real>(tilesPerFace);
        const Ogre::Real quarterPi = Ogre::Math::HALF_PI * 0.5f;

        std::unordered_map<uint64_t, size_t> tileByKey;
        auto tileOf = [&](const Ogre::Vector3& dirLocal) -> size_t
        {
            int face = 0;
            Ogre::Real a = 0.0f;
            Ogre::Real b = 0.0f;
            planetCubeCoordinates(dirLocal, face, a, b);
            const int ti = std::max(0, std::min(tilesPerFace - 1, static_cast<int>(std::floor((a + quarterPi) / tileStep))));
            const int tj = std::max(0, std::min(tilesPerFace - 1, static_cast<int>(std::floor((b + quarterPi) / tileStep))));
            const uint64_t key = (static_cast<uint64_t>(face) * static_cast<uint64_t>(tilesPerFace) + static_cast<uint64_t>(ti)) * static_cast<uint64_t>(tilesPerFace) + static_cast<uint64_t>(tj);
            const auto found = tileByKey.find(key);
            if (found != tileByKey.end())
            {
                return found->second;
            }

            CityTile tile;
            tile.key = key;
            const Ogre::Real a0 = -quarterPi + static_cast<Ogre::Real>(ti) * tileStep;
            const Ogre::Real b0 = -quarterPi + static_cast<Ogre::Real>(tj) * tileStep;
            tile.centreDir = planetCubeDirection(face, a0 + tileStep * 0.5f, b0 + tileStep * 0.5f);
            const Ogre::Vector3 corners[4] = {planetCubeDirection(face, a0, b0), planetCubeDirection(face, a0 + tileStep, b0), planetCubeDirection(face, a0 + tileStep, b0 + tileStep), planetCubeDirection(face, a0, b0 + tileStep)};
            for (const Ogre::Vector3& corner : corners)
            {
                tile.angularRadius = std::max(tile.angularRadius, std::acos(Ogre::Math::Clamp(corner.dotProduct(tile.centreDir), -1.0f, 1.0f)));
            }

            // Tile frame: radial up at the tile centre on the base sphere
            const Ogre::Vector3 upWorld = (this->planetOrientation * tile.centreDir).normalisedCopy();
            const Ogre::Vector3 forwardWorld = upWorld.perpendicular().normalisedCopy();
            const Ogre::Vector3 rightWorld = upWorld.crossProduct(forwardWorld).normalisedCopy();
            const Ogre::Quaternion tileWorldOrientation(rightWorld, upWorld, forwardWorld);
            const Ogre::Vector3 tileWorldPosition = this->planetCenter + this->planetOrientation * (tile.centreDir * this->tileRadiusLocal * this->planetScale);

            tile.cityToTileRotation = tileWorldOrientation.Inverse() * this->cityFrame;
            tile.cityToTileOffset = tileWorldOrientation.Inverse() * (this->cityOrigin - tileWorldPosition);
            tile.nodePosition = tile.centreDir * this->tileRadiusLocal;
            tile.nodeOrientation = this->planetOrientation.Inverse() * tileWorldOrientation;
            tile.road.materialSlot = ROAD_SLOT;
            tile.curb.materialSlot = CURB_SLOT;

            this->cityTiles.push_back(tile);
            tileByKey[key] = this->cityTiles.size() - 1u;
            return this->cityTiles.size() - 1u;
        };

        for (size_t i = 0; i < this->storedBuildings.size(); ++i)
        {
            const BuildingInstance& building = this->storedBuildings[i];
            // While the planet is known: the tiles are streamed later, when only the stored values are used
            if (false == building.hasFoundationCache)
            {
                this->computePlanetFoundation(building);
            }
            const Ogre::Vector3 dirLocal = this->cityToPlanetLocal(Ogre::Vector3(building.position.x, building.groundHeight, building.position.z)).normalisedCopy();
            const size_t tileIndex = tileOf(dirLocal);
            this->cityTiles[tileIndex].buildings.push_back(i);
        }

        // Streets / plazas: every triangle goes to the tile of its centroid
        auto splitBatch = [&](const CityBatch& source, bool curb)
        {
            for (size_t t = 0; t + 2u < source.rawIndices.size(); t += 3u)
            {
                const Ogre::uint32 indices[3] = {source.rawIndices[t], source.rawIndices[t + 1u], source.rawIndices[t + 2u]};
                Ogre::Vector3 centroid = Ogre::Vector3::ZERO;
                for (const Ogre::uint32 index : indices)
                {
                    centroid += Ogre::Vector3(source.rawVertices[index * 8u + 0u], source.rawVertices[index * 8u + 1u], source.rawVertices[index * 8u + 2u]);
                }
                centroid /= 3.0f;
                const size_t tileIndex = tileOf(this->cityToPlanetLocal(centroid).normalisedCopy());
                CityBatch& destination = true == curb ? this->cityTiles[tileIndex].curb : this->cityTiles[tileIndex].road;
                for (const Ogre::uint32 index : indices)
                {
                    for (size_t k = 0; k < 8u; ++k)
                    {
                        destination.rawVertices.push_back(source.rawVertices[index * 8u + k]);
                    }
                    destination.rawIndices.push_back(static_cast<Ogre::uint32>(destination.numVertices));
                    destination.numVertices += 1u;
                }
            }
        };
        splitBatch(this->planetRoadCache, false);
        splitBatch(this->planetCurbCache, true);

        for (CityTile& tile : this->cityTiles)
        {
            uint64_t hash = static_cast<uint64_t>(tile.buildings.size());
            for (const size_t buildingIndex : tile.buildings)
            {
                const BuildingInstance& building = this->storedBuildings[buildingIndex];
                cityHashCombine(hash, cityHashReal(building.position.x));
                cityHashCombine(hash, cityHashReal(building.position.z));
                cityHashCombine(hash, cityHashReal(building.groundHeight));
                cityHashCombine(hash, cityHashReal(building.extraSinkDepth));
                cityHashCombine(hash, cityHashReal(building.footprint.x));
                cityHashCombine(hash, cityHashReal(building.footprint.y));
                cityHashCombine(hash, cityHashReal(building.footprint.z));
                cityHashCombine(hash, static_cast<uint64_t>(building.variantSeed));
                cityHashCombine(hash, static_cast<uint64_t>(building.archetypeIdx));
            }
            cityHashCombine(hash, static_cast<uint64_t>(tile.road.numVertices));
            cityHashCombine(hash, static_cast<uint64_t>(tile.curb.numVertices));
            tile.contentHash = hash;
        }

        if (true == keepShown)
        {
            // After an edit: shown tiles move to their new index and stay visible, only tiles with other buildings are built again
            std::unordered_map<uint64_t, size_t> oldByKey;
            for (size_t i = 0; i < oldTiles.size(); ++i)
            {
                oldByKey[oldTiles[i].key] = i;
            }
            std::vector<size_t> oldIndexOfNew(this->cityTiles.size(), std::numeric_limits<size_t>::max());
            for (size_t i = 0; i < this->cityTiles.size(); ++i)
            {
                CityTile& tile = this->cityTiles[i];
                const auto found = oldByKey.find(tile.key);
                if (found == oldByKey.end())
                {
                    continue;
                }
                const CityTile& oldTile = oldTiles[found->second];
                oldIndexOfNew[i] = found->second;
                tile.shownLod = oldTile.shownLod;
                tile.wantedLod = oldTile.wantedLod;
                tile.distance = oldTile.distance;
                tile.dirty = oldTile.dirty || (oldTile.contentHash != tile.contentHash);
            }
            GraphicsModule::getInstance()->enqueueAndWait(
                [this, oldIndexOfNew]()
                {
                    std::vector<CityTileRender> renders(oldIndexOfNew.size());
                    std::vector<bool> taken(this->cityTileRenders.size(), false);
                    for (size_t i = 0; i < oldIndexOfNew.size(); ++i)
                    {
                        const size_t oldIndex = oldIndexOfNew[i];
                        if (oldIndex < this->cityTileRenders.size())
                        {
                            renders[i] = this->cityTileRenders[oldIndex];
                            taken[oldIndex] = true;
                        }
                    }
                    for (size_t i = 0; i < this->cityTileRenders.size(); ++i)
                    {
                        if (false == taken[i])
                        {
                            this->destroyTileObjectsOnRenderThread(i);
                        }
                    }
                    this->cityTileRenders.swap(renders);
                },
                "ProceduralCityComponent::BuildPlanetTiles_Remap");
        }
        else
        {
            this->cityTileRenders.resize(this->cityTiles.size());
        }
        this->tileScanTimer = 0.0f;

        const double ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - startTime).count();
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Planet tiles: " + Ogre::StringConverter::toString(this->cityTiles.size()) + " tiles (" + Ogre::StringConverter::toString(tilesPerFace) +
                                                                                " per cube face) for " + Ogre::StringConverter::toString(this->storedBuildings.size()) + " buildings in " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(ms)) +
                                                                                " ms. They are streamed around the camera. Building collision follows with the collision ring around the player.");

        // Without a movable object the scene export would write the city node without its components
        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                this->ensurePlanetPlaceholderOnRenderThread();
            },
            "ProceduralCityComponent::BuildPlanetTiles_Placeholder");
    }

    void ProceduralCityComponent::destroyCollisionBodies(std::vector<OgreNewt::Body*>& bodies)
    {
        if (true == bodies.empty())
        {
            return;
        }

        // Like PhysicsComponent::destroyBody: wait once for the running Newton update, then delete
        OgreNewt::World* world = nullptr != AppStateManager::getSingletonPtr()->getOgreNewtModule() ? AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt() : nullptr;
        if (nullptr != world && false == world->isShuttingDown())
        {
            world->Sync();
        }

        for (OgreNewt::Body* body : bodies)
        {
            if (nullptr == body)
            {
                continue;
            }
            boost::shared_ptr<EventDataDeleteBody> deleteBodyEvent(boost::make_shared<EventDataDeleteBody>(body));
            AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(deleteBodyEvent);

            body->removeDestructorCallback();
            body->setUserData(OgreNewt::Any(nullptr));
            delete body;
        }
        bodies.clear();
    }

    void ProceduralCityComponent::destroyPlanetCollision(void)
    {
        this->collisionStationaryFrames = 0;
        if (true == this->cityCollisionTiles.empty())
        {
            return;
        }
        std::vector<OgreNewt::Body*> bodies;
        bodies.reserve(this->cityCollisionTiles.size());
        for (auto& entry : this->cityCollisionTiles)
        {
            bodies.push_back(entry.second.body);
        }
        this->cityCollisionTiles.clear();
        destroyCollisionBodies(bodies);
    }

    OgreNewt::Body* ProceduralCityComponent::createPlanetCollisionBody(const CityTile& tile, GameObject* planetGameObject)
    {
        OgreNewt::World* world = nullptr != AppStateManager::getSingletonPtr()->getOgreNewtModule() ? AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt() : nullptr;
        if (nullptr == world || nullptr == planetGameObject)
        {
            return nullptr;
        }

        // Box + gable roof per building and the streets with kerbs, in tile-local metres (the tile node does not inherit the planet scale)
        const std::vector<CityBatch> batches = this->buildTileGeometry(tile, 1);
        std::vector<float> vertices;
        std::vector<int> indices;
        for (const CityBatch& batch : batches)
        {
            const int base = static_cast<int>(vertices.size() / 3u);
            for (size_t v = 0; v < batch.numVertices; ++v)
            {
                const size_t s = v * 8u;
                vertices.push_back(batch.rawVertices[s + 0]);
                vertices.push_back(batch.rawVertices[s + 1]);
                vertices.push_back(batch.rawVertices[s + 2]);
            }
            for (const Ogre::uint32 index : batch.rawIndices)
            {
                indices.push_back(base + static_cast<int>(index));
            }
        }
        if (true == vertices.empty() || true == indices.empty())
        {
            return nullptr;
        }

        // Category, material and owner: the city PhysicsArtifactComponent if there is one, else the planet (city ground behaves like planet ground)
        PhysicsArtifactComponent* artifact = this->physicsArtifactComponent;
        GameObject* physicsOwner = this->gameObjectPtr.get();
        if (nullptr == artifact)
        {
            artifact = NOWA::makeStrongPtr(planetGameObject->getComponent<PhysicsArtifactComponent>()).get();
            physicsOwner = planetGameObject;
        }
        const unsigned int categoryId = physicsOwner->getCategoryId();

        OgreNewt::CollisionPtr collision(new OgreNewt::CollisionPrimitives::TreeCollision(world, static_cast<int>(vertices.size() / 3u), static_cast<int>(indices.size()), vertices.data(), indices.data(), false, categoryId));
        OgreNewt::Body* body = new OgreNewt::Body(world, this->gameObjectPtr->getSceneManager(), collision, true);

        // Same transform as the tile node below the planet node: the parent scale moves the node, the vertices are not scaled
        const Ogre::Vector3 planetPosition = planetGameObject->getPosition();
        const Ogre::Quaternion planetOrientation = planetGameObject->getOrientation();
        const Ogre::Vector3 planetScale = planetGameObject->getScale();
        body->setPositionOrientation(planetPosition + planetOrientation * (planetScale * tile.nodePosition), planetOrientation * tile.nodeOrientation);
        body->setCollidable(true);
        body->setAutoSleep(1);
        body->setType(categoryId);
        body->setMaterialGroupID(AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(physicsOwner, world));
        if (nullptr != artifact)
        {
            body->setUserData(OgreNewt::Any(dynamic_cast<PhysicsComponent*>(artifact)));
        }
        return body;
    }

    void ProceduralCityComponent::updatePlanetCollision(GameObject* planetGameObject)
    {
        const Ogre::Real distance = this->collisionDistanceAttr->getReal();
        if (false == this->bConnected || false == this->buildingCollisionAttr->getBool() || distance <= 0.0f || nullptr == planetGameObject || nullptr == AppStateManager::getSingletonPtr()->getOgreNewtModule())
        {
            this->destroyPlanetCollision();
            return;
        }

        // Static bodies: removed as soon as the planet moves (orbit, rotation, teleport), built again once it stands still.
        // The angle is taken from the normalised relative rotation (the planet orientation is never exactly unit length).
        const Ogre::Vector3 planetPosition = planetGameObject->getPosition();
        const Ogre::Quaternion planetOrientation = planetGameObject->getOrientation();
        const Ogre::Quaternion relativeOrientation = this->collisionPlanetOrientation.Inverse() * planetOrientation;
        const Ogre::Real relativeLength = Ogre::Math::Sqrt(relativeOrientation.Norm());
        const Ogre::Real relativeSinHalfAngle = relativeLength > 1e-6f ? Ogre::Vector3(relativeOrientation.x, relativeOrientation.y, relativeOrientation.z).length() / relativeLength : 1.0f;
        const bool planetRotated = relativeSinHalfAngle > Ogre::Math::Sin(Ogre::Radian(Ogre::Degree(0.005f)));
        // Attention: a planet ~100 km from the world origin has a float step of ~8 mm per axis, so 1 cm would already count one step in two
        // axes as a move. 5 cm still catches every orbit or teleport.
        if (planetPosition.squaredDistance(this->collisionPlanetPosition) > 0.0025f || true == planetRotated)
        {
            if (false == this->cityCollisionTiles.empty())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Collision diag '" + this->gameObjectPtr->getName() + "': planet '" + planetGameObject->getName() + "' moved " +
                                                                                        Ogre::StringConverter::toString(planetPosition.distance(this->collisionPlanetPosition)) + " m, " +
                                                                                        Ogre::StringConverter::toString(this->cityCollisionTiles.size()) + " collision tiles removed until it stands still again.");
            }
            this->destroyPlanetCollision();
            this->collisionPlanetPosition = planetPosition;
            this->collisionPlanetOrientation = planetOrientation;
            return;
        }

        // Standing still for a while first (~0.25 s): the universe pauses the orbit when landing, then teleports
        if (this->collisionStationaryFrames < 30)
        {
            ++this->collisionStationaryFrames;
            if (30 == this->collisionStationaryFrames)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Collision diag '" + this->gameObjectPtr->getName() + "': planet '" + planetGameObject->getName() + "' stands still, the collision ring (" +
                                                                                        Ogre::StringConverter::toString(distance) + " m) is built now.");
            }
            return;
        }

        // Tiles within the ring (distances from the last streaming scan), kept up to 1.5x (hysteresis)
        std::unordered_map<uint64_t, size_t> keep;
        std::vector<std::pair<Ogre::Real, size_t>> missing;
        for (size_t i = 0; i < this->cityTiles.size(); ++i)
        {
            const CityTile& tile = this->cityTiles[i];
            if (tile.distance > distance * 1.5f)
            {
                continue;
            }
            keep[tile.key] = i;
            const auto found = this->cityCollisionTiles.find(tile.key);
            const bool outdated = found != this->cityCollisionTiles.end() && found->second.contentHash != tile.contentHash;
            if (tile.distance <= distance && (found == this->cityCollisionTiles.end() || true == outdated))
            {
                missing.emplace_back(tile.distance, i);
            }
        }

        // Out of the ring or no longer a tile: removed
        std::vector<OgreNewt::Body*> remove;
        for (auto it = this->cityCollisionTiles.begin(); it != this->cityCollisionTiles.end();)
        {
            if (keep.find(it->first) == keep.end())
            {
                remove.push_back(it->second.body);
                it = this->cityCollisionTiles.erase(it);
            }
            else
            {
                ++it;
            }
        }

        // Nearest first. Right after landing the 4 nearest at once, so the ground under the player is complete; later 1 per frame.
        const size_t budget = true == this->cityCollisionTiles.empty() ? 4u : 1u;
        if (missing.size() > budget)
        {
            std::partial_sort(missing.begin(), missing.begin() + budget, missing.end(),
                [](const std::pair<Ogre::Real, size_t>& a, const std::pair<Ogre::Real, size_t>& b)
                {
                    return a.first < b.first;
                });
            missing.resize(budget);
        }
        for (const auto& entry : missing)
        {
            const CityTile& tile = this->cityTiles[entry.second];
            OgreNewt::Body* body = this->createPlanetCollisionBody(tile, planetGameObject);
            CityCollisionTile& collisionTile = this->cityCollisionTiles[tile.key];
            // An edited tile: the new body exists before the old one goes
            if (nullptr != collisionTile.body)
            {
                remove.push_back(collisionTile.body);
            }
            collisionTile.body = body;
            collisionTile.contentHash = tile.contentHash;
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Collision diag '" + this->gameObjectPtr->getName() + "': tile " + Ogre::StringConverter::toString(static_cast<unsigned long>(tile.key)) +
                                                                                    " at " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(tile.distance)) + " m: " + Ogre::StringConverter::toString(tile.buildings.size()) +
                                                                                    " buildings, body " + (nullptr != body ? "created" : "EMPTY") + ", collision tiles now " + Ogre::StringConverter::toString(this->cityCollisionTiles.size()) + ".");
        }
        destroyCollisionBodies(remove);
    }

    void ProceduralCityComponent::updatePlanetTileStreaming(Ogre::Real dt)
    {
        if (true == this->cityTiles.empty() || 0ul == this->tilePlanetId || nullptr == this->gameObjectPtr)
        {
            return;
        }
        GameObjectPtr planetGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->tilePlanetId);
        if (nullptr == planetGameObject || nullptr == planetGameObject->getSceneNode())
        {
            return;
        }
        Ogre::Camera* camera = nullptr;
        if (nullptr != AppStateManager::getSingletonPtr()->getCameraManager())
        {
            camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        }
        if (nullptr == camera)
        {
            return;
        }

        // Camera in planet-local units (the tiles hang below the planet node, they move with it)
        const Ogre::Vector3 planetScaleNow = planetGameObject->getScale();
        Ogre::Vector3 cameraLocal = planetGameObject->getOrientation().Inverse() * (camera->getDerivedPosition() - planetGameObject->getPosition());
        cameraLocal.x /= (std::abs(planetScaleNow.x) > 1e-6f ? planetScaleNow.x : 1.0f);
        cameraLocal.y /= (std::abs(planetScaleNow.y) > 1e-6f ? planetScaleNow.y : 1.0f);
        cameraLocal.z /= (std::abs(planetScaleNow.z) > 1e-6f ? planetScaleNow.z : 1.0f);

        const Ogre::Real lod0Distance = this->lod0DistanceAttr->getReal();
        const Ogre::Real lod1Distance = std::max(lod0Distance, this->lod1DistanceAttr->getReal());
        const Ogre::Real maxVisibleDistance = this->maxVisibleDistanceAttr->getReal();

        // Collision ring from the tile distances of the last scan
        this->updatePlanetCollision(planetGameObject.get());

        this->tileScanTimer -= dt;
        if (this->tileScanTimer <= 0.0f)
        {
            this->tileScanTimer = 0.2f;

            const Ogre::Real radius = this->tileRadiusLocal * this->tileAverageScale;
            const Ogre::Real cameraRadius = cameraLocal.length();
            const Ogre::Vector3 cameraDir = cameraRadius > 1e-4f ? cameraLocal / cameraRadius : Ogre::Vector3::UNIT_Y;
            const Ogre::Real cameraAltitude = std::max(2.0f, (cameraRadius - this->tileRadiusLocal) * this->tileAverageScale);
            // Horizon of the camera plus the horizon of an 80 m building top: everything behind it is hidden by the planet
            const Ogre::Real horizon = std::acos(radius / (radius + cameraAltitude)) + std::acos(radius / (radius + 80.0f));

            for (CityTile& tile : this->cityTiles)
            {
                const Ogre::Real angle = std::acos(Ogre::Math::Clamp(cameraDir.dotProduct(tile.centreDir), -1.0f, 1.0f));
                tile.distance = std::max(0.0f, (cameraLocal - tile.centreDir * this->tileRadiusLocal).length() * this->tileAverageScale - tile.angularRadius * radius);
                const bool visible = angle - tile.angularRadius <= horizon && (maxVisibleDistance <= 0.0f || tile.distance <= maxVisibleDistance);

                int wanted = -1;
                if (true == visible)
                {
                    wanted = tile.distance < lod0Distance ? 0 : (tile.distance < lod1Distance ? 1 : 2);
                }

                // Hysteresis: a tile only becomes coarser / disappears a bit beyond its border, so it does not flicker on the ring
                if (tile.shownLod >= 0 && wanted != tile.shownLod)
                {
                    if (-1 == wanted && angle - tile.angularRadius <= horizon + 0.02f && (maxVisibleDistance <= 0.0f || tile.distance <= maxVisibleDistance * 1.1f))
                    {
                        wanted = tile.shownLod;
                    }
                    else if (wanted > tile.shownLod)
                    {
                        const Ogre::Real limit = (0 == tile.shownLod ? lod0Distance : lod1Distance) * 1.1f;
                        if (tile.distance < limit)
                        {
                            wanted = tile.shownLod;
                        }
                    }
                }
                // Diagnostic: every show/hide/LOD change of a tile near the camera
                if (wanted != tile.wantedLod && tile.distance < 600.0f)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Tile diag '" + this->gameObjectPtr->getName() + "': tile " + Ogre::StringConverter::toString(static_cast<unsigned long>(tile.key)) +
                                                                                            " lod " + Ogre::StringConverter::toString(tile.shownLod) + " -> " + Ogre::StringConverter::toString(wanted) + " at " +
                                                                                            Ogre::StringConverter::toString(tile.distance) + " m, angle " + Ogre::StringConverter::toString(angle - tile.angularRadius) + " horizon " +
                                                                                            Ogre::StringConverter::toString(horizon) + " cameraAltitude " + Ogre::StringConverter::toString(cameraAltitude) + ".");
                }
                tile.wantedLod = wanted;
            }
        }

        // Removals are cheap: all at once. New / changed tiles: the nearest first, at most Tiles Per Frame.
        std::vector<size_t> pending;
        for (size_t i = 0; i < this->cityTiles.size(); ++i)
        {
            CityTile& tile = this->cityTiles[i];
            if (tile.wantedLod == tile.shownLod && (false == tile.dirty || -1 == tile.wantedLod))
            {
                continue;
            }
            if (-1 == tile.wantedLod)
            {
                tile.shownLod = -1;
                tile.dirty = false;
                GraphicsModule::RenderCommand destroyCommand = [this, i]()
                {
                    this->destroyTileObjectsOnRenderThread(i);
                };
                GraphicsModule::getInstance()->enqueue(std::move(destroyCommand), "ProceduralCityComponent::DestroyTile");
                continue;
            }
            pending.push_back(i);
        }
        if (true == pending.empty())
        {
            return;
        }

        const size_t budget = std::min(pending.size(), static_cast<size_t>(std::max(1u, this->tilesPerFrameAttr->getUInt())));
        std::partial_sort(pending.begin(), pending.begin() + budget, pending.end(),
            [this](size_t lhs, size_t rhs)
            {
                return this->cityTiles[lhs].distance < this->cityTiles[rhs].distance;
            });

        Ogre::SceneNode* planetNode = planetGameObject->getSceneNode();
        std::vector<Ogre::String> datablockNames(TOTAL_CITY_BATCHES);
        for (unsigned int s = 0; s < TOTAL_CITY_BATCHES; ++s)
        {
            datablockNames[s] = this->getSlotDatablockName(s);
        }

        for (size_t k = 0; k < budget; ++k)
        {
            const size_t tileIndex = pending[k];
            CityTile& tile = this->cityTiles[tileIndex];
            const int lod = tile.wantedLod;
            tile.shownLod = lod;
            tile.dirty = false;

            std::vector<CityBatch> batches = this->buildTileGeometry(tile, lod);
            const Ogre::String meshName = "CityTile_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(tileIndex) + "_" + Ogre::StringConverter::toString(this->tileMeshCounter++);
            const Ogre::Vector3 nodePosition = tile.nodePosition;
            const Ogre::Quaternion nodeOrientation = tile.nodeOrientation;

            GraphicsModule::RenderCommand createCommand = [this, tileIndex, lod, batches = std::move(batches), meshName, nodePosition, nodeOrientation, planetNode, datablockNames]() mutable
            {
                this->destroyTileObjectsOnRenderThread(tileIndex);
                if (tileIndex >= this->cityTileRenders.size())
                {
                    return;
                }

                Ogre::Root* root = Ogre::Root::getSingletonPtr();
                Ogre::VaoManager* vaoManager = root->getRenderSystem()->getVaoManager();
                Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
                Ogre::HlmsManager* hlmsManager = root->getHlmsManager();

                Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().createManual(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, &NOWA::gDummyMeshLoader);
                Ogre::Vector3 minBounds(std::numeric_limits<float>::max());
                Ogre::Vector3 maxBounds(-std::numeric_limits<float>::max());
                std::vector<unsigned int> usedSlots;
                for (unsigned int s = 0; s < TOTAL_CITY_BATCHES; ++s)
                {
                    if (0u == batches[s].numVertices || true == batches[s].rawIndices.empty())
                    {
                        continue;
                    }
                    buildCitySubMesh(vaoManager, mesh, batches[s], minBounds, maxBounds);
                    usedSlots.push_back(s);
                }
                if (true == usedSlots.empty() || mesh->getNumSubMeshes() != usedSlots.size())
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Tile diag: tile index " + Ogre::StringConverter::toString(static_cast<unsigned long>(tileIndex)) + " lod " +
                                                                                            Ogre::StringConverter::toString(lod) + " has NO mesh (used slots " + Ogre::StringConverter::toString(usedSlots.size()) + ", sub meshes " +
                                                                                            Ogre::StringConverter::toString(mesh->getNumSubMeshes()) + "), the tile stays empty.");
                    Ogre::MeshManager::getSingleton().remove(mesh->getHandle());
                    return;
                }

                Ogre::Aabb aabb;
                aabb.setExtents(minBounds, maxBounds);
                mesh->_setBounds(aabb, false);
                mesh->_setBoundingSphereRadius(aabb.getRadius());

                Ogre::Item* item = sceneManager->createItem(mesh, Ogre::SCENE_DYNAMIC);
                for (size_t k = 0; k < usedSlots.size(); ++k)
                {
                    const Ogre::String& datablockName = datablockNames[usedSlots[k]];
                    if (false == datablockName.empty())
                    {
                        Ogre::HlmsDatablock* datablock = hlmsManager->getDatablockNoDefault(datablockName);
                        if (nullptr != datablock)
                        {
                            item->getSubItem(k)->setDatablock(datablock);
                        }
                    }
                }
                // Only the near ring casts shadows
                item->setCastShadows(0 == lod);

                Ogre::SceneNode* node = planetNode->createChildSceneNode(Ogre::SCENE_DYNAMIC, nodePosition, nodeOrientation);
                // The vertices are in metres: the planet scale moves the node, it must not scale the buildings
                node->setInheritScale(false);
                node->attachObject(item);

                CityTileRender& render = this->cityTileRenders[tileIndex];
                render.node = node;
                render.item = item;
                render.meshName = meshName;
            };
            GraphicsModule::getInstance()->enqueue(std::move(createCommand), "ProceduralCityComponent::CreateTile");
        }
    }

    void ProceduralCityComponent::assignDistricts(std::vector<CityBlock>& blocks)
    {
        const unsigned int n = static_cast<unsigned int>(this->districts.size());
        if (0u == n)
        {
            return;
        }
        if (1u == n)
        {
            for (auto& b : blocks)
            {
                b.districtIdx = 0;
            }
            return;
        }

        const Ogre::Vector4 bounds = this->cityBoundsAttr->getVector4();
        std::mt19937 rng(this->masterSeedAttr->getUInt() + 55555u);
        std::uniform_real_distribution<float> dx(bounds.x, bounds.z);
        std::uniform_real_distribution<float> dz(bounds.y, bounds.w);

        std::vector<Ogre::Vector2> seeds(n);
        for (unsigned int i = 0; i < n; ++i)
        {
            seeds[i] = Ogre::Vector2(dx(rng), dz(rng));
        }

        for (auto& blk : blocks)
        {
            float best = std::numeric_limits<float>::max();
            unsigned int bestIdx = 0;
            for (unsigned int i = 0; i < n; ++i)
            {
                float dx2 = blk.centre.x - seeds[i].x;
                float dz2 = blk.centre.z - seeds[i].y;
                float d = dx2 * dx2 + dz2 * dz2;
                if (d < best)
                {
                    best = d;
                    bestIdx = i;
                }
            }
            blk.districtIdx = bestIdx;
        }
    }

    void ProceduralCityComponent::subdivideBlock(CityBlock& block, unsigned int blockIdx)
    {
        if (block.districtIdx >= this->districts.size())
        {
            return;
        }
        const CityDistrict& district = this->districts[block.districtIdx];

        const Ogre::Real inset = this->roadWidthAttr->getReal() * 0.5f + this->sidewalkWidthAttr->getReal();
        const Ogre::Real usableW = block.size.x - inset * 2.f;
        const Ogre::Real usableD = block.size.y - inset * 2.f;
        if (usableW <= 1.f || usableD <= 1.f)
        {
            return;
        }

        std::mt19937 rng(this->masterSeedAttr->getUInt() + blockIdx * 7919u);
        std::uniform_real_distribution<float> d01(0.f, 1.f);

        const Ogre::Real maxFP = std::max(district.maxFootprint.x, district.maxFootprint.y);
        const int cols = std::max(1, static_cast<int>(std::ceil(usableW / maxFP)));
        const int rows = std::max(1, static_cast<int>(std::ceil(usableD / maxFP)));
        const Ogre::Real lotW = usableW / static_cast<Ogre::Real>(cols);
        const Ogre::Real lotD = usableD / static_cast<Ogre::Real>(rows);
        const Ogre::Real baseX = block.centre.x - usableW * 0.5f;
        const Ogre::Real baseZ = block.centre.z - usableD * 0.5f;

        for (int row = 0; row < rows; ++row)
        {
            for (int col = 0; col < cols; ++col)
            {
                CityLot lot;
                lot.size = Ogre::Vector2(lotW, lotD);
                lot.centre = Ogre::Vector3(baseX + (col + 0.5f) * lotW, 0.f, baseZ + (row + 0.5f) * lotD);
                const bool hasGround = this->tryGetGroundHeight(lot.centre, lot.groundHeight);
                lot.centre.y = lot.groundHeight;
                lot.districtIdx = block.districtIdx;
                // Always draw the random number, so the other lots keep their layout when the planet horizon cuts the city
                const bool dense = (d01(rng) < district.density);
                lot.occupied = dense && (true == hasGround || nullptr == this->planetTerraComponent);
                block.lots.push_back(lot);
            }
        }
    }

    // =========================================================================
    // pushQuad — core geometry helper
    // =========================================================================

    void ProceduralCityComponent::pushQuad(std::vector<float>& verts, std::vector<Ogre::uint32>& idx, size_t& vertCount, const Ogre::Vector3& v0, const Ogre::Vector3& v1, const Ogre::Vector3& v2, const Ogre::Vector3& v3, const Ogre::Vector3& normal,
        Ogre::Real uLen, Ogre::Real vLen)
    {
        // 8 floats/vertex: pos.xyz + normal.xyz + uv.xy
        // Winding: v0,v1,v2,v3 are CCW when viewed from the normal direction.
        // Normal is ALWAYS passed explicitly — never computed inside this function.
        const Ogre::uint32 base = static_cast<Ogre::uint32>(vertCount);

        auto pushV = [&](const Ogre::Vector3& p, Ogre::Real u, Ogre::Real v)
        {
            verts.push_back(p.x);
            verts.push_back(p.y);
            verts.push_back(p.z);
            verts.push_back(normal.x);
            verts.push_back(normal.y);
            verts.push_back(normal.z);
            verts.push_back(u);
            verts.push_back(v);
        };

        pushV(v0, 0.f, 0.f);
        pushV(v1, uLen, 0.f);
        pushV(v2, uLen, vLen);
        pushV(v3, 0.f, vLen);

        idx.push_back(base + 0u);
        idx.push_back(base + 1u);
        idx.push_back(base + 2u);
        idx.push_back(base + 0u);
        idx.push_back(base + 2u);
        idx.push_back(base + 3u);

        vertCount += 4;
    }

    // =========================================================================
    // generateBuildingGeometry
    // All normal-direction decisions are made at the call site; pushQuad never
    // recomputes them from the cross product.
    //
    // Building coordinate basis:
    //   wallDir = orientation * UNIT_Z  (building forward, runs along block edge)
    //   right   = wallDir.crossProduct(up)  — NEVER swap this order
    //   up      = orientation * UNIT_Y
    //
    // Face normals:
    //   front (-wallDir face): normal = -wallDir   (facing street at -Z side)
    //   back  (+wallDir face): normal = +wallDir
    //   left  (-right  face): normal = -right      (from wallDir.crossProduct(up))
    //   right (+right  face): normal = +right
    //   top / parapet:        normal = +up
    //
    //   Coordinates:
    //   building.position (XZ) and building.groundHeight are ALREADY LOCAL to
    //   the city frame (bounds are local, getGroundHeight returns local
    //   heights), so the old "world minus localOrigin" subtraction is gone.
    //   The world transform is applied ONCE, at the SceneNode
    //   (createCityOnRenderThread: setPosition(cityOrigin) + setOrientation(cityFrame)).
    //   'localOrigin' stays in the signature for header/ABI stability but is
    //   intentionally unused.
    //
    // Y origin fix (still valid, now purely local):
    //   building.position.y is stored as 0 (XZ only).
    //   building.groundHeight holds the LOCAL terrain height at that XZ position.
    //   base = Vector3(pos.x, groundHeight - SINK_DEPTH, pos.z)
    // =========================================================================

    void ProceduralCityComponent::generateBuildingGeometry(const BuildingInstance& building, const CityDistrict& district, const Ogre::Vector3& localOrigin, std::vector<float>& wallV, std::vector<Ogre::uint32>& wallI, size_t& wallN,
        std::vector<float>& roofV, std::vector<Ogre::uint32>& roofI, size_t& roofN, std::vector<float>& windowV, std::vector<Ogre::uint32>& windowI, size_t& windowN, std::vector<float>& trimV, std::vector<Ogre::uint32>& trimI, size_t& trimN,
        std::vector<float>& doorV, std::vector<Ogre::uint32>& doorI, size_t& doorN, std::vector<float>& garageV, std::vector<Ogre::uint32>& garageI, size_t& garageN)
    {
        // Coordinates are already local — no origin
        // subtraction anymore.  Parameter kept for header/ABI stability.
        (void)localOrigin;

        // Planet layout: the building is built upright at the origin (flat ground, yaw 0) and then rotated / moved onto the sphere with its
        // orientation. So doors, stairs and garages, which are built along the local Y axis, stand correctly on every side of the planet.
        if (false == this->buildingCanonicalPass && true == this->isPlanetLayout())
        {
            const Ogre::Vector3 groundOrigin(building.position.x, building.groundHeight, building.position.z);
            if (false == building.hasFoundationCache)
            {
                this->computePlanetFoundation(building);
            }
            // Stands on the highest footprint corner, so no side is buried on a slope (the foundation below closes the gap)
            const Ogre::Vector3 origin = groundOrigin + building.orientation * Ogre::Vector3(0.0f, building.foundationLift, 0.0f);
            if (false == building.hasFrontTerrainCache)
            {
                // After a scene load: ground in front of the door relative to the foundation, measured radially on the planet
                building.cachedFrontTerrainY = 0.0f;
                const Ogre::Vector3 baseLocal = this->cityToPlanetLocal(groundOrigin);
                const Ogre::Vector3 frontLocal = this->cityToPlanetLocal(groundOrigin + building.orientation * Ogre::Vector3(0.0f, 0.0f, -building.footprint.z * 0.5f));
                PlanetTerraComponent::SurfaceInfo frontInfo;
                if (nullptr != this->planetTerraComponent && true == this->planetTerraComponent->sampleSurfaceInfo(frontLocal, frontInfo, true))
                {
                    const Ogre::Real averageScale = std::max(0.0001f, (std::abs(this->planetScale.x) + std::abs(this->planetScale.y) + std::abs(this->planetScale.z)) / 3.0f);
                    building.cachedFrontTerrainY = (frontInfo.localPos.length() - baseLocal.length()) * averageScale;
                }
                building.hasFrontTerrainCache = true;
            }

            BuildingInstance upright = building;
            upright.position = Ogre::Vector3::ZERO;
            upright.groundHeight = 0.0f;
            upright.orientation = Ogre::Quaternion::IDENTITY;
            upright.hasFrontTerrainCache = true;
            // Front ground relative to the lifted base
            upright.cachedFrontTerrainY = building.cachedFrontTerrainY - building.foundationLift;
            upright.hasFoundationCache = true;
            upright.foundationLift = 0.0f;
            upright.foundationDepth = 0.0f;

            std::vector<float> uprightV[6];
            std::vector<Ogre::uint32> uprightI[6];
            size_t uprightN[6] = {0u, 0u, 0u, 0u, 0u, 0u};
            this->buildingCanonicalPass = true;
            this->generateBuildingGeometry(upright, district, localOrigin, uprightV[0], uprightI[0], uprightN[0], uprightV[1], uprightI[1], uprightN[1], uprightV[2], uprightI[2], uprightN[2], uprightV[3], uprightI[3], uprightN[3], uprightV[4],
                uprightI[4], uprightN[4], uprightV[5], uprightI[5], uprightN[5]);
            this->buildingCanonicalPass = false;

            // Foundation (trim): from the lowest footprint corner up to the base of the walls, around the footprint
            if (building.foundationDepth > 0.05f)
            {
                const Ogre::Vector3 wallDir = Ogre::Vector3::UNIT_Z;
                const Ogre::Vector3 up = Ogre::Vector3::UNIT_Y;
                const Ogre::Vector3 right = wallDir.crossProduct(up).normalisedCopy();
                const Ogre::Real hw = building.footprint.x * 0.5f;
                const Ogre::Real hd = building.footprint.z * 0.5f;
                const Ogre::Real topY = -(CITY_SINK_DEPTH + building.extraSinkDepth);
                const Ogre::Real height = building.foundationDepth + 0.05f;
                const Ogre::Vector3 bottom(0.0f, topY - building.foundationDepth, 0.0f);
                const Ogre::Vector3 flb = bottom - right * hw - wallDir * hd;
                const Ogre::Vector3 frb = bottom + right * hw - wallDir * hd;
                const Ogre::Vector3 brb = bottom + right * hw + wallDir * hd;
                const Ogre::Vector3 blb = bottom - right * hw + wallDir * hd;
                const Ogre::Vector3 lift = up * height;
                this->pushQuad(uprightV[3], uprightI[3], uprightN[3], flb, frb, frb + lift, flb + lift, -wallDir, building.footprint.x / 1.5f, height / 1.5f);
                this->pushQuad(uprightV[3], uprightI[3], uprightN[3], brb, blb, blb + lift, brb + lift, wallDir, building.footprint.x / 1.5f, height / 1.5f);
                this->pushQuad(uprightV[3], uprightI[3], uprightN[3], blb, flb, flb + lift, blb + lift, -right, building.footprint.z / 1.5f, height / 1.5f);
                this->pushQuad(uprightV[3], uprightI[3], uprightN[3], frb, brb, brb + lift, frb + lift, right, building.footprint.z / 1.5f, height / 1.5f);
            }

            appendTransformedGeometry(uprightV[0], uprightI[0], uprightN[0], origin, building.orientation, wallV, wallI, wallN);
            appendTransformedGeometry(uprightV[1], uprightI[1], uprightN[1], origin, building.orientation, roofV, roofI, roofN);
            appendTransformedGeometry(uprightV[2], uprightI[2], uprightN[2], origin, building.orientation, windowV, windowI, windowN);
            appendTransformedGeometry(uprightV[3], uprightI[3], uprightN[3], origin, building.orientation, trimV, trimI, trimN);
            appendTransformedGeometry(uprightV[4], uprightI[4], uprightN[4], origin, building.orientation, doorV, doorI, doorN);
            appendTransformedGeometry(uprightV[5], uprightI[5], uprightN[5], origin, building.orientation, garageV, garageI, garageN);
            return;
        }

        const Ogre::Vector3 wallDir = building.orientation * Ogre::Vector3::UNIT_Z;
        // up = orientation * UNIT_Y.
        // On flat terrain (orientation = yaw-only): up = UNIT_Y — no change.
        // With gradient alignment on a planet: up = residual surface normal at this
        // building, expressed in the LOCAL city frame (the frame supplies the rest).
        const Ogre::Vector3 up = building.orientation * Ogre::Vector3::UNIT_Y;
        const Ogre::Vector3 right = wallDir.crossProduct(up).normalisedCopy();

        const Ogre::Real hw = building.footprint.x * 0.5f; // half-width
        const Ogre::Real hd = building.footprint.z * 0.5f; // half-depth
        const Ogre::Real wh = building.footprint.y;        // wall height

        // Y fix: groundHeight applied once only.  CITY_SINK_DEPTH pulls the building
        // slightly below terrain surface to close any gap on sloped ground.
        // position/groundHeight are LOCAL — no localOrigin
        // subtraction (the SceneNode carries the world transform).
        // extraSinkDepth is the user-tunable per-building nudge from "T" mode
        // (0 by default = unchanged behavior).
        const Ogre::Vector3 base(building.position.x, building.groundHeight - CITY_SINK_DEPTH - building.extraSinkDepth, building.position.z);

        // Eight corners (bottom, then top)
        const Ogre::Vector3 flb = base - right * hw - wallDir * hd;
        const Ogre::Vector3 frb = base + right * hw - wallDir * hd;
        const Ogre::Vector3 brb = base + right * hw + wallDir * hd;
        const Ogre::Vector3 blb = base - right * hw + wallDir * hd;
        const Ogre::Vector3 flt = flb + (up * wh);
        const Ogre::Vector3 frt = frb + (up * wh);
        const Ogre::Vector3 brt = brb + (up * wh);
        const Ogre::Vector3 blt = blb + (up * wh);

        const Ogre::Real wallTile = 3.f;
        const Ogre::Real fW = building.footprint.x; // face widths
        const Ogre::Real fD = building.footprint.z;

        const Ogre::Real trimH = std::min(1.5f, wh * 0.2f);

        // ---- Wall faces (above trim) — slot 0 --------------------------------
        // Front face: v0=flb+trim v1=frb+trim v2=frt v3=flt, normal = -wallDir
        this->pushQuad(wallV, wallI, wallN, flb + (up * trimH), frb + (up * trimH), frt, flt, -wallDir, fW / wallTile, (wh - trimH) / wallTile);

        // Back face: v0=brb+trim v1=blb+trim v2=blt v3=brt, normal = +wallDir
        this->pushQuad(wallV, wallI, wallN, brb + (up * trimH), blb + (up * trimH), blt, brt, wallDir, fW / wallTile, (wh - trimH) / wallTile);

        // Left face: v0=blb+trim v1=flb+trim v2=flt v3=blt, normal = -right
        // Direction v0->v1 = flb - blb = -wallDir (correct faceRight for windows)
        this->pushQuad(wallV, wallI, wallN, blb + (up * trimH), flb + (up * trimH), flt, blt, -right, fD / wallTile, (wh - trimH) / wallTile);

        // Right face: v0=frb+trim v1=brb+trim v2=brt v3=frt, normal = +right
        // Direction v0->v1 = brb - frb = +wallDir (correct faceRight for windows)
        this->pushQuad(wallV, wallI, wallN, frb + (up * trimH), brb + (up * trimH), brt, frt, right, fD / wallTile, (wh - trimH) / wallTile);

        // Parapet cap — normal = +up
        this->pushQuad(wallV, wallI, wallN, flt, frt, brt, blt, up, fW / wallTile, fD / wallTile);

        // ---- Trim strip — slot 3 (ground-level band) -------------------------
        this->pushQuad(trimV, trimI, trimN, flb, frb, frb + (up * trimH), flb + (up * trimH), -wallDir, fW / 1.5f, 1.f);
        this->pushQuad(trimV, trimI, trimN, brb, blb, blb + (up * trimH), brb + (up * trimH), wallDir, fW / 1.5f, 1.f);
        this->pushQuad(trimV, trimI, trimN, blb, flb, flb + (up * trimH), blb + (up * trimH), -right, fD / 1.5f, 1.f);
        this->pushQuad(trimV, trimI, trimN, frb, brb, brb + (up * trimH), frb + (up * trimH), right, fD / 1.5f, 1.f);

        // ---- Roof — slot 1 ---------------------------------------------------
        const Ogre::Real roofH = hw * 0.5f + building.roofPitch * hw;

        if (building.roofType == 0 || wh > 15.f)
        {
            // Flat: already capped by parapet
        }
        else if (building.roofType == 1)
        {
            // Gabled: ridge along wallDir
            // Ridge peak rises in building's 'up' direction (= surface normal on planet).
            // On flat terrain up=UNIT_Y so this is identical to the old formula.
            const Ogre::Vector3 ridge = base + up * (wh + roofH);
            const Ogre::Real ridgeHL = hd * 0.6f;
            const Ogre::Vector3 ridgeF = ridge - wallDir * ridgeHL;
            const Ogre::Vector3 ridgeB = ridge + wallDir * ridgeHL;

            Ogre::Vector3 sNL = (-right + (up * 1.f)).normalisedCopy();
            Ogre::Vector3 sNR = (right + (up * 1.f)).normalisedCopy();
            this->pushQuad(roofV, roofI, roofN, flt, ridgeF, ridgeB, blt, sNL, fD / wallTile, 1.f);
            this->pushQuad(roofV, roofI, roofN, ridgeF, frt, brt, ridgeB, sNR, fD / wallTile, 1.f);
            // Gable ends (triangle as degenerate quad — collapse v2==v3)
            this->pushQuad(roofV, roofI, roofN, flt, frt, ridgeF, ridgeF, -wallDir, fW / wallTile, 1.f);
            this->pushQuad(roofV, roofI, roofN, brt, blt, ridgeB, ridgeB, wallDir, fW / wallTile, 1.f);
        }
        else
        {
            // Hip: four slopes converging to a single apex
            // Apex rises in building's 'up' direction (= surface normal on planet).
            const Ogre::Vector3 apex = base + up * (wh + roofH);
            Ogre::Vector3 sNF = (-wallDir + (up * 1.f)).normalisedCopy();
            Ogre::Vector3 sNB = (wallDir + (up * 1.f)).normalisedCopy();
            Ogre::Vector3 sNL = (-right + (up * 1.f)).normalisedCopy();
            Ogre::Vector3 sNR = (right + (up * 1.f)).normalisedCopy();
            this->pushQuad(roofV, roofI, roofN, flt, frt, apex, apex, sNF, fW / wallTile, 1.f);
            this->pushQuad(roofV, roofI, roofN, brt, blt, apex, apex, sNB, fW / wallTile, 1.f);
            this->pushQuad(roofV, roofI, roofN, blt, flt, apex, apex, sNL, fD / wallTile, 1.f);
            this->pushQuad(roofV, roofI, roofN, frt, brt, apex, apex, sNR, fD / wallTile, 1.f);
        }

        // ---- Windows — slot 2 ------------------------------------------------
        // Windows placed as inset quads slightly in front of each wall face.
        // FaceRight must match the v0->v1 direction of the corresponding wall
        // quad so windows are placed WITHIN the face, not outside it:
        //   front face v0->v1 = frb-flb = +right        → faceOriginBL=flb, faceRight=+right
        //   back  face v0->v1 = blb-brb = -right        → faceOriginBL=brb, faceRight=-right
        //   left  face v0->v1 = flb-blb = -wallDir      → faceOriginBL=blb, faceRight=-wallDir
        //   right face v0->v1 = brb-frb = +wallDir      → faceOriginBL=frb, faceRight=+wallDir
        const bool isIndustrial = (district.type == "Industrial");
        if (false == isIndustrial && wh > 4.f)
        {
            const Ogre::Real winW = 1.3f;
            const Ogre::Real winH = 1.8f;
            const Ogre::Real spacingX = 2.5f;
            const Ogre::Real spacingZ = 3.0f;
            const Ogre::Real winOff = 0.04f;
            // Window start Y must be ABOVE the door, not just above the trim band.
            // Otherwise windows overlap the door on the front face.
            // Use the same door height formula as the door slot so they always match.
            const Ogre::Real doorHInner = std::min(2.2f, wh * 0.45f);
            const Ogre::Real winStartY = std::max(trimH, doorHInner + 0.5f); // 0.5m gap above door
            const Ogre::Real availH = wh - winStartY - 0.5f;

            auto addWindowRow = [&](const Ogre::Vector3& originBL, const Ogre::Vector3& faceRight, const Ogre::Vector3& faceNormal, Ogre::Real faceW, Ogre::Real faceH)
            {
                if (faceW < spacingX || faceH < spacingZ)
                {
                    return;
                }
                const int cols = std::max(1, static_cast<int>(faceW / spacingX));
                const int rows = std::max(1, static_cast<int>(faceH / spacingZ));
                const Ogre::Real stepX = faceW / static_cast<Ogre::Real>(cols);
                const Ogre::Real stepY = faceH / static_cast<Ogre::Real>(rows);
                const Ogre::Vector3 pushOut = faceNormal * winOff;

                for (int r = 0; r < rows; ++r)
                {
                    for (int c = 0; c < cols; ++c)
                    {
                        const Ogre::Real cx = (c + 0.5f) * stepX;
                        const Ogre::Real cy = winStartY + (r + 0.5f) * stepY;
                        const Ogre::Vector3 wc = originBL + faceRight * cx + (up * cy) + pushOut;
                        const Ogre::Vector3 wv0 = wc - faceRight * (winW * 0.5f) - (up * winH * 0.5f);
                        const Ogre::Vector3 wv1 = wc + faceRight * (winW * 0.5f) - (up * winH * 0.5f);
                        const Ogre::Vector3 wv2 = wc + faceRight * (winW * 0.5f) + (up * winH * 0.5f);
                        const Ogre::Vector3 wv3 = wc - faceRight * (winW * 0.5f) + (up * winH * 0.5f);
                        this->pushQuad(windowV, windowI, windowN, wv0, wv1, wv2, wv3, faceNormal, 1.f, 1.f);
                    }
                }
            };

            // Correct faceRight per face — matches v0->v1 direction of each wall pushQuad
            addWindowRow(flb, right, -wallDir, fW, availH);  // front
            addWindowRow(brb, -right, wallDir, fW, availH);  // back
            addWindowRow(blb, -wallDir, -right, fD, availH); // left
            addWindowRow(frb, wallDir, right, fD, availH);   // right
        }

        // ---- Front-face terrain sample — SHARED by door + stairs ------------
        // The door block and stairs block below used to
        // compute the IDENTICAL frontLocalX/frontLocalZ point and each fire
        // an independent this->getGroundHeight() raycast for it — two full
        // scene raycasts per building, every single call, for the same
        // point. Compute it ONCE here and cache it on the building instance
        // (mutable, so it survives through the const& parameter): the value
        // is a pure function of this building's fixed XZ position, so once
        // computed it never needs to be re-raycast for THIS building again —
        // not on the next X-delete of a different building, not on the next
        // "T"-mode extraSinkDepth nudge of this same building (extraSinkDepth
        // is a pure Y-offset applied AFTER this sample, it never changes the
        // sampled XZ point). rebuildBatchesFromStoredBuildings() regenerates
        // EVERY surviving building on every single edit, so for a
        // 200+-building city this collapses what used to be 400-500+
        // redundant raycasts per keystroke down to (at most) one raycast per
        // building, ever.
        const Ogre::Real frontLocalX = building.position.x + (-wallDir.x) * hd;
        const Ogre::Real frontLocalZ = building.position.z + (-wallDir.z) * hd;
        Ogre::Real frontTerrainY;
        if (true == building.hasFrontTerrainCache)
        {
            frontTerrainY = building.cachedFrontTerrainY;
        }
        else
        {
            frontTerrainY = this->getGroundHeight(Ogre::Vector3(frontLocalX, 0.f, frontLocalZ));
            building.cachedFrontTerrainY = frontTerrainY;
            building.hasFrontTerrainCache = true;
        }

        // ---- Door — slot 4 ---------------------------------------------------
        // One door per building, centred on the front face (-wallDir side).
        // Door sits on TOP of the stairs (raised by the total stair height),
        // now flush against the wall (doorOff reduced to a pure anti-z-fight
        // gap instead of a visible offset).
        {
            // Must match stairH/nSteps in the Stairs block below.
            const Ogre::Real stairStepHeight = 0.15f;
            const int stairStepCount = 3;
            const Ogre::Real stairsTotalHeight = stairStepHeight * static_cast<Ogre::Real>(stairStepCount);

            const Ogre::Real doorH = std::min(2.6f, wh * 0.5f);
            const Ogre::Real doorW = std::min(1.4f, fW * 0.28f);
            const Ogre::Real doorOff = 0.03f; // was 0.15 -- that was a visible gap, not a fit; door should lie flush against the wall (same order as winOff=0.04 for windows)
            const Ogre::Vector3 pushOut = (-wallDir) * doorOff;

            // Door base in local space: never lower than the actual front-face terrain,
            // then lifted by the stair height so the threshold sits on the top step.
            const Ogre::Real doorBaseLocal = std::max(base.y, frontTerrainY - CITY_SINK_DEPTH - building.extraSinkDepth) + stairsTotalHeight;

            const Ogre::Vector3 frontBaseCentre = Ogre::Vector3(base.x + (-wallDir.x) * hd, doorBaseLocal, base.z + (-wallDir.z) * hd);

            const Ogre::Vector3 dc = frontBaseCentre + right * 0.f // centred
                                     + (up * doorH * 0.5f)         // mid-height
                                     + pushOut;

            const Ogre::Vector3 dv0 = dc - right * (doorW * 0.5f) - (up * doorH * 0.5f);
            const Ogre::Vector3 dv1 = dc + right * (doorW * 0.5f) - (up * doorH * 0.5f);
            const Ogre::Vector3 dv2 = dc + right * (doorW * 0.5f) + (up * doorH * 0.5f);
            const Ogre::Vector3 dv3 = dc - right * (doorW * 0.5f) + (up * doorH * 0.5f);
            this->pushQuad(doorV, doorI, doorN, dv0, dv1, dv2, dv3, -wallDir, 1.f, 1.f);
        }

        // ---- Stairs — 3 steps in front of the door (wall geometry slot) ------
        // Steps run outward from the building front face in the -wallDir direction.
        // Step 0 = lowest/outermost, step 2 = highest/closest to door.
        // Each step has a TOP face (normal +up) and a FRONT face (normal -wallDir).
        // Width = doorW + 0.6m, height per step = 0.15m, depth per step = 0.28m.
        // Winding convention: Cross(e1,e2) = -intended_normal (same as all other faces).
        //
        // Winding proof (reusing house-wall convention):
        //   TOP face  (+up): FrontLeft,FrontRight,BackRight,BackLeft  → Cross = right×wallDir = -up ✓
        //   FRONT face(-wallDir): BotLeft,BotRight,TopRight,TopLeft  → Cross = right×up = +wallDir ✓
        {
            const Ogre::Real doorW = std::min(1.2f, fW * 0.25f);
            const Ogre::Real stairH = 0.15f;
            const Ogre::Real stairD = 0.28f;
            const int nSteps = 3;
            const Ogre::Real stairHW = doorW * 0.5f + 0.3f;

            // Reuses the SAME frontTerrainY computed once
            // above for the door block — was previously an independent
            // second raycast at the identical (frontLocalX, frontLocalZ)
            // point.
            const Ogre::Real doorBaseLocal2 = std::max(base.y, frontTerrainY - CITY_SINK_DEPTH - building.extraSinkDepth);

            // Use frontBase (= front-face centre at door-base Y) as stair origin.
            const Ogre::Vector3 frontBase(base.x + (-wallDir.x) * hd, doorBaseLocal2, base.z + (-wallDir.z) * hd);

            const Ogre::Vector3 rL = right * (-stairHW);
            const Ogre::Vector3 rR = right * stairHW;

            for (int s = 0; s < nSteps; ++s)
            {
                // Use RELATIVE heights above frontBase, not absolute local-Y values.
                // Old code used absolute botY/topY (~= base.y + steps) multiplied by the
                // tilted 'up' vector — this displaced stairs wildly on a planet.
                const Ogre::Real botRelH = static_cast<Ogre::Real>(s) * stairH;
                const Ogre::Real topRelH = static_cast<Ogre::Real>(s + 1) * stairH;

                // Outward distance FROM frontBase (outer = further from building)
                const Ogre::Real outDist = static_cast<Ogre::Real>(nSteps - s) * stairD;
                const Ogre::Real inDist = static_cast<Ogre::Real>(nSteps - s - 1) * stairD;

                const Ogre::Vector3 cOut = (-wallDir) * outDist;
                const Ogre::Vector3 cIn = (-wallDir) * inDist;

                // ---- TOP face (normal = up) ----------------------------------------
                const Ogre::Vector3 topFL = frontBase + rL + cOut + up * topRelH;
                const Ogre::Vector3 topFR = frontBase + rR + cOut + up * topRelH;
                const Ogre::Vector3 topBR = frontBase + rR + cIn + up * topRelH;
                const Ogre::Vector3 topBL = frontBase + rL + cIn + up * topRelH;
                this->pushQuad(wallV, wallI, wallN, topFL, topFR, topBR, topBL, up, stairHW * 2.f / 0.5f, stairD / 0.5f);

                // ---- FRONT face (normal = -wallDir) -----------------------------------
                const Ogre::Vector3 frBL = frontBase + rL + cOut + up * botRelH;
                const Ogre::Vector3 frBR = frontBase + rR + cOut + up * botRelH;
                const Ogre::Vector3 frTR = frontBase + rR + cOut + up * topRelH;
                const Ogre::Vector3 frTL = frontBase + rL + cOut + up * topRelH;
                this->pushQuad(wallV, wallI, wallN, frBL, frBR, frTR, frTL, -wallDir, stairHW * 2.f / 0.5f, stairH / 0.25f);

                // ---- SIDE faces -------------------------------------------------------
                const Ogre::Real sideTopRelH = static_cast<Ogre::Real>(s + 1) * stairH;

                // Left side (normal = -right)
                const Ogre::Vector3 lBI = frontBase + rL + cIn + up * 0.f;
                const Ogre::Vector3 lBO = frontBase + rL + cOut + up * 0.f;
                const Ogre::Vector3 lTO = frontBase + rL + cOut + up * sideTopRelH;
                const Ogre::Vector3 lTI = frontBase + rL + cIn + up * sideTopRelH;
                this->pushQuad(wallV, wallI, wallN, lBI, lBO, lTO, lTI, -right, stairD / 0.5f, sideTopRelH / 0.5f);

                // Right side (normal = +right)
                const Ogre::Vector3 rBI = frontBase + rR + cIn + up * 0.f;
                const Ogre::Vector3 rBO = frontBase + rR + cOut + up * 0.f;
                const Ogre::Vector3 rTO = frontBase + rR + cOut + up * sideTopRelH;
                const Ogre::Vector3 rTI = frontBase + rR + cIn + up * sideTopRelH;
                this->pushQuad(wallV, wallI, wallN, rBO, rBI, rTI, rTO, right, stairD / 0.5f, sideTopRelH / 0.5f);
            }
        }

        // ---- Garage — slot 5 (city_garage_01 datablock) ----------------------
        // Garage is attached DIRECTLY to the RIGHT face of the house (no gap),
        // at the FRONT of the house so the door faces the street.
        //
        // Space check: garage extends gd meters to the right of the house right wall.
        // If gd > hw (building half-width) the garage would overflow the lot → skip.
        //
        // Orientation reference (for normal/winding derivation, all CCW from outside):
        //   wallDir = +Z (depth axis, front face at -wallDir*hd)
        //   right   = +X (width axis)
        //   Y       = +Y (up)
        //
        // Derived normals:
        //   Door (front, -wallDir):  e1=Y  e2=right → Y×right=Y×X=-Z = -wallDir ✓
        //   Left wall (-right):      e1=Y  e2=wallDir → Y×Z = -X = -right ✓
        //   Right wall (+right):     e1=Y  e2=wallDir → same as left but reverse order → +right ✓
        //   Back wall (+wallDir):    e1=right e2=Y → X×Y = Z = +wallDir ✓
        //   Roof (+Y):               e1=wallDir e2=right → Z×X = Y ✓
        const bool isGarageType = (district.type == "Residential_Low" || district.type == "Residential_Mid" || district.type == "Mixed");
        const bool generateGarage = this->generateGarageAttr->getBool();

        // Space check: garage extends gd meters to the right of the house right wall.
        // building.lotHalfRight is the lot's half-width in the right direction (from the
        // building's local position ≈ lot center to the road boundary).
        // Available space = lotHalfRight - hw (building already occupies hw from center).
        // Use 1m safety margin so the garage never touches the sidewalk edge.
        const Ogre::Real spaceRight = std::max(0.f, building.lotHalfRight - hw - 1.0f);
        const Ogre::Real gd = std::min({4.0f, spaceRight, fW * 0.4f});

        const bool hasGarage = generateGarage && isGarageType && ((building.variantSeed % 10u) < 3u) && (gd >= 2.0f) && (fD > 5.f);
        if (hasGarage)
        {
            const Ogre::Real gw = std::min(4.5f, fD * 0.45f); // garage width (wallDir, from front)
            const Ogre::Real gh = std::min(2.8f, wh * 0.4f);  // garage height (lower than house)

            // Corner positions in local space.
            // Garage is at the FRONT of the house (at -wallDir*hd), extending +wallDir*gw inward.
            // FL/FR = front (near street), BL/BR = back (away from street).
            // NL/NR subscript: N=Near house wall (right*hw), F=Far (right*(hw+gd)).
            const Ogre::Vector3 FL = base + right * hw + (-wallDir) * hd;
            const Ogre::Vector3 FR = base + right * (hw + gd) + (-wallDir) * hd;
            const Ogre::Vector3 BL = base + right * hw + (-wallDir) * (hd - gw);
            const Ogre::Vector3 BR = base + right * (hw + gd) + (-wallDir) * (hd - gw);
            const Ogre::Vector3 TFL = FL + (up * gh);
            const Ogre::Vector3 TFR = FR + (up * gh);
            const Ogre::Vector3 TBL = BL + (up * gh);
            const Ogre::Vector3 TBR = BR + (up * gh);

            // 1. Garage DOOR (visible from street = -wallDir side)
            // Cross(FR-FL, TFR-FL) = Cross(right*gd, right*gd+Y*gh) = gd*gh*(right×Y) = +wallDir = -(-wallDir) ✓
            this->pushQuad(garageV, garageI, garageN, FL, FR, TFR, TFL, -wallDir, gd / wallTile, gh / wallTile);

            // 2. Left wall (visible from -right side = house side)
            // Cross(FL-BL, TFL-BL) = Cross(-wallDir*gw, -wallDir*gw+Y*gh) = gw*gh*(−wallDir×Y)=gw*gh*right = -(-right) ✓
            this->pushQuad(wallV, wallI, wallN, BL, FL, TFL, TBL, -right, gw / wallTile, gh / wallTile);

            // 3. Right wall (visible from +right side = outer side)
            // Cross(BR-FR, TBR-FR) = Cross(+wallDir*gw, wallDir*gw+Y*gh) = gw*gh*(wallDir×Y) = -right = -(+right) ✓
            this->pushQuad(wallV, wallI, wallN, FR, BR, TBR, TFR, right, gw / wallTile, gh / wallTile);

            // 4. Back wall (visible from +wallDir side = away from street)
            // Cross(BL-BR, TBL-BR) = Cross(-right*gd, -right*gd+Y*gh) = gd*gh*(-right×Y) = -wallDir = -(+wallDir) ✓
            this->pushQuad(wallV, wallI, wallN, BR, BL, TBL, TBR, wallDir, gd / wallTile, gh / wallTile);

            // 5. Roof (visible from +Y side)
            // Cross(TFR-TFL, TBR-TFL) = Cross(right*gd, right*gd+wallDir*gw) = gd*gw*(right×wallDir) = -Y ✓
            this->pushQuad(wallV, wallI, wallN, TFL, TFR, TBR, TBL, up, gd / wallTile, gw / wallTile);
        }
    }

    // =========================================================================
    // buildCityRoadNetwork — drives ProceduralRoadComponent for city roads
    // =========================================================================

    void ProceduralCityComponent::buildCityRoadNetwork(const std::vector<CityBlock>& blocks)
    {
        // Roads live on CityRoads_N GO (created in postInit) — NOT on city GO.
        // Always route through findRoadComponent() so we use the correct PRC.
        ProceduralRoadComponent* roadComp = this->findRoadComponent();
        if (nullptr == roadComp)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[ProceduralCityComponent] buildCityRoadNetwork: CityRoads GO (id=" + Ogre::StringConverter::toString(this->roadComponentId) + ") not found or has no ProceduralRoadComponent.");
            return;
        }

        roadComp->setRoadWidth(this->roadWidthAttr->getReal());
        roadComp->setCenterDatablock(this->roadDatablockAttr->getString());
        roadComp->setEdgeDatablock(this->curbDatablockAttr->getString());
        // Hand the city frame to the PRC BEFORE any
        // segment is added — without this the PRC raycasts along world -Y
        // (roadFrame == IDENTITY) and snaps all heights to the TOP hemisphere
        // while the XZ pattern stays correct (roads on top, buildings below).
        // cityFrame is already the radial frame here (captured/derived at the
        // top of generateCityLayout), and setRoadFrame clears the PRC height
        // cache on change.
        roadComp->setRoadFrame(this->cityFrame);

        // heightOffset is intentionally NOT reset to 0 here.
        // ProceduralRoadComponent::getGroundHeight() excludes its own roadItem,
        // so each addRoadSegment correctly samples terrain + heightOffset (0.1 by default)
        // without hitting the previously-built road mesh.  Resetting to 0 would move the
        // road flush to the terrain surface, causing z-fighting against the Terra mesh.

        // FIX 2: Always clear before re-generating.
        // clearAllSegments() early-outs if roadSegments is empty, so it is safe to call
        // unconditionally.  It also resets hasRoadOrigin so the next first segment
        // correctly establishes a new road origin.
        roadComp->clearAllSegments();
        this->organicRoadSegs.clear(); // reset road exclusion zones on each generation
        // Clear stored buildings on full regeneration so Segment mode starts fresh
        this->storedBuildings.clear();
        this->selectedBuildingIdx = -1;

        // Use the PERTURBED grid computed in generateCityLayout (stored in cityGridX/cityGridZ).
        // If not yet computed (e.g., first call before layout), fall back to base grid.
        if (this->cityGridX.size() < 2 || this->cityGridZ.size() < 2)
        {
            const Ogre::Vector4 cityBnds2 = this->cityBoundsAttr->getVector4();
            const Ogre::Real blockSz2 = this->blockSizeAttr->getReal();
            this->cityGridX.clear();
            this->cityGridZ.clear();
            for (Ogre::Real gx = cityBnds2.x; gx <= cityBnds2.z + blockSz2 * 0.01f; gx += blockSz2)
            {
                this->cityGridX.push_back(gx);
            }
            for (Ogre::Real gz = cityBnds2.y; gz <= cityBnds2.w + blockSz2 * 0.01f; gz += blockSz2)
            {
                this->cityGridZ.push_back(gz);
            }
        }
        const std::vector<Ogre::Real>& gridX = this->cityGridX;
        const std::vector<Ogre::Real>& gridZ = this->cityGridZ;
        const Ogre::Real blockSz = this->blockSizeAttr->getReal();

        // Batch mode: defers rebuildMesh() until endBatch() so junction detection runs
        // ONCE with all segments present, AND no road mesh exists during getGroundHeight
        // calls — eliminating the staircase-height bug even without the heightOffset=0 fix.
        // Requires ProceduralRoadComponent_BatchMode_patch.cpp to be applied first.
        // ALL grid lines are generated (outer boundary included).
        //
        // WHY we must include outer boundary roads:
        // Junction detection (line 1489 of ProceduralRoadComponent.cpp) requires
        // distinct.size() >= 3 at a shared endpoint to create a junction patch.
        // Example: without the outer vertical strips, the point (-60, 0, -60) where
        // horizontal strip A ends and strip B starts has only 2 distinct segments
        // → no junction patch → raw road end-caps face each other → visible V-gap.
        // With outer vertical strips present, every grid crossing has 3+ segments
        // meeting: only the 4 outermost corners have 2 endpoints → end-caps there,
        // which is acceptable (road ends at city boundary).
        // ---- Terrain sample interval -----------------------------------------
        // Shorter interval = more terrain subdivision points per segment = better
        // gradient tracking on hills (default ~5m; 2m follows every bump cleanly).
        auto* terrainIntervalAttr = roadComp->getAttribute(ProceduralRoadComponent::AttrTerrainSampleInterval());
        Ogre::Real savedTerrainInterval = 5.0f;
        if (nullptr != terrainIntervalAttr)
        {
            savedTerrainInterval = terrainIntervalAttr->getReal();
            terrainIntervalAttr->setValue(2.0f);
        }

        const Ogre::Real variance = this->roadVarianceAttr->getReal();

        // ---- Mode selection: organic (variance > 0.1) vs. perturbed grid ------
        // Organic: CityRoadGraph grows roads via tensor-field agent steps.
        // Grid:    perturbed grid with optional diagonal shortcuts.
        //
        // NOTE: variance must be in computeChecksum() so the binary city cache is
        // invalidated when the user changes this value.  Without that, Generate Now
        // after changing variance hits the cache and NEVER reaches this code.
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[ProceduralCityComponent] buildCityRoadNetwork: variance=" + Ogre::StringConverter::toString(variance) + (variance > 0.1f ? "  -> ORGANIC road graph mode" : "  -> GRID road mode"));

        // Collect ALL road segments (grid + diagonals) into one list,
        // then run CityFaceExtractor::buildPlanarGraph to split all segments
        // at their mutual crossing points.  Every crossing becomes a shared
        // endpoint → PRC creates proper junction patches everywhere.
        std::vector<std::pair<Ogre::Vector2, Ogre::Vector2>> allRoadSegs;

        // Skip the outermost boundary grid lines.
        const size_t zFirst = (gridZ.size() > 2) ? 1u : 0u;
        const size_t zLast = (gridZ.size() > 2) ? gridZ.size() - 1u : gridZ.size();
        for (size_t zi = zFirst; zi < zLast; ++zi)
        {
            const Ogre::Real zVal = gridZ[zi];
            for (size_t xi = 0; xi + 1 < gridX.size(); ++xi)
            {
                allRoadSegs.push_back({Ogre::Vector2(gridX[xi], zVal), Ogre::Vector2(gridX[xi + 1], zVal)});
            }
        }

        const size_t xFirst = (gridX.size() > 2) ? 1u : 0u;
        const size_t xLast = (gridX.size() > 2) ? gridX.size() - 1u : gridX.size();
        for (size_t xi = xFirst; xi < xLast; ++xi)
        {
            const Ogre::Real xVal = gridX[xi];
            for (size_t zi = 0; zi + 1 < gridZ.size(); ++zi)
            {
                allRoadSegs.push_back({Ogre::Vector2(xVal, gridZ[zi]), Ogre::Vector2(xVal, gridZ[zi + 1])});
            }
        }

        // ---- Diagonal roads ---------------------------------------------------
        // Each diagonal connects two non-adjacent inner grid junction points so
        // junction detection sees 5+ arms at both endpoints → proper patches.
        // Key constraint: both dx AND dz must be non-zero (true diagonal).
        // If dx==0 the road is vertical — identical to an existing grid road.
        // If dz==0 the road is horizontal — identical to an existing grid road.
        if (variance > 0.01f && gridX.size() >= 4 && gridZ.size() >= 4)
        {
            const size_t numDiags = static_cast<size_t>(variance * 3.f) + 1u;
            uint32_t seed = this->masterSeedAttr->getUInt() ^ 0xC17Bu;

            // Build list of inner junction points
            std::vector<std::pair<size_t, size_t>> jpts;
            for (size_t zi = zFirst; zi < zLast; ++zi)
            {
                for (size_t xi = xFirst; xi < xLast; ++xi)
                {
                    jpts.push_back(std::make_pair(xi, zi));
                }
            }

            for (size_t di = 0; di < numDiags && jpts.size() >= 4; ++di)
            {
                // Find pair (ia, ib) that is a TRUE DIAGONAL (dx≠0 AND dz≠0) and long enough
                seed = seed * 1664525u + 1013904223u;
                const size_t ia = seed % jpts.size();
                seed = seed * 1664525u + 1013904223u;
                size_t ib = seed % jpts.size();

                unsigned int attempts = 0;
                while (attempts < 64)
                {
                    const int dx = static_cast<int>(jpts[ib].first) - static_cast<int>(jpts[ia].first);
                    const int dz = static_cast<int>(jpts[ib].second) - static_cast<int>(jpts[ia].second);
                    // Must be diagonal (both non-zero) and span at least 2 grid cells in each direction
                    if (dx != 0 && dz != 0 && std::abs(dx) >= 2 && std::abs(dz) >= 2)
                    {
                        break;
                    }
                    seed = seed * 1664525u + 1013904223u;
                    ib = seed % jpts.size();
                    ++attempts;
                }

                const Ogre::Real sx = gridX[jpts[ia].first];
                const Ogre::Real sz = gridZ[jpts[ia].second];
                const Ogre::Real ex = gridX[jpts[ib].first];
                const Ogre::Real ez = gridZ[jpts[ib].second];
                if (std::abs(ex - sx) > 0.1f && std::abs(ez - sz) > 0.1f)
                {
                    allRoadSegs.push_back({Ogre::Vector2(sx, sz), Ogre::Vector2(ex, ez)});
                }
            }
        }

        // Add diagonal arteries to the segment list
        if (variance > 0.1f)
        {
            this->buildOrganicRoadNetwork(allRoadSegs, variance);
        }

        // Preprocess: find all mutual crossings, insert split nodes.
        // Result: a proper planar graph where every crossing is a shared endpoint.
        {
            CityFaceExtractor planarizer;
            planarizer.buildPlanarGraph(allRoadSegs);
            const auto& pNodes = planarizer.getNodes();
            const auto& pHalfEdges = planarizer.getHalfEdges();

            this->organicRoadSegs.clear();
            this->organicRoadSegs.reserve(pHalfEdges.size() / 2u);

            // When GradientAlignment is on (planet mode), look up terrain height per
            // node so PRC gets correct starting heights for AdaptToGround on a curved
            // surface.  Cache per node to avoid redundant raycasts (edges share nodes).
            // getGroundHeight returns LOCAL heights now (along
            // the frame's up axis, relative to cityOrigin) — they are converted to
            // world below together with the XZ grid coordinates.
            const bool usePlanetY = this->gradientAlignmentAttr->getBool();
            const bool onFoundPlanet = usePlanetY && nullptr != this->planetTerraComponent;
            std::vector<Ogre::Real> nodeY(pNodes.size(), 0.f);
            std::vector<char> nodeValid(pNodes.size(), 1);
            if (usePlanetY)
            {
                for (size_t ni = 0; ni < pNodes.size(); ++ni)
                {
                    const bool hasGround = this->tryGetGroundHeight(Ogre::Vector3(pNodes[ni].pos.x, 0.f, pNodes[ni].pos.y), nodeY[ni]);
                    nodeValid[ni] = (true == hasGround || false == onFoundPlanet) ? 1 : 0;
                }
            }

            // On a planet the road component samples its heights directly from the planet surface instead of raycasting every few metres
            if (true == onFoundPlanet)
            {
                roadComp->setGroundHeightProvider(
                    [this](const Ogre::Vector3& linePoint, const Ogre::Vector3& up, Ogre::Vector3& outWorldGround) -> bool
                    {
                        return this->samplePlanetAlongLine(linePoint, up, outWorldGround);
                    });
            }

            roadComp->beginBatch();
            for (size_t hi = 0; hi < pHalfEdges.size(); hi += 2u)
            {
                const auto& he = pHalfEdges[hi];
                const Ogre::Vector2& a = pNodes[static_cast<size_t>(he.from)].pos;
                const Ogre::Vector2& b = pNodes[static_cast<size_t>(he.to)].pos;
                if ((b - a).squaredLength() < 0.01f)
                {
                    continue;
                }
                // Road ends where the planet horizon of the city frame cuts the grid
                if (0 == nodeValid[static_cast<size_t>(he.from)] || 0 == nodeValid[static_cast<size_t>(he.to)])
                {
                    continue;
                }
                RoadSegXZ seg;
                seg.a = a;
                seg.b = b;
                this->organicRoadSegs.push_back(seg);
                const Ogre::Real ya = usePlanetY ? nodeY[static_cast<size_t>(he.from)] : 0.f;
                const Ogre::Real yb = usePlanetY ? nodeY[static_cast<size_t>(he.to)] : 0.f;
                // Grid coordinates and nodeY heights are LOCAL
                // to the city frame — ProceduralRoadComponent expects WORLD
                // coordinates, so this is the local→world boundary crossing.
                // With an unrotated node (cityFrame == IDENTITY) this reduces to
                // "cityOrigin + local", which is exactly the roads-start-at-the-node
                // fix; no PRC change is required for that case.
                const Ogre::Vector3 wa = this->cityOrigin + this->cityFrame * Ogre::Vector3(a.x, ya, a.y);
                const Ogre::Vector3 wb = this->cityOrigin + this->cityFrame * Ogre::Vector3(b.x, yb, b.y);
                roadComp->addRoadSegment(wa, wb);
            }
            roadComp->endBatch();
            roadComp->setGroundHeightProvider(nullptr);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Planar graph: " + Ogre::StringConverter::toString(static_cast<unsigned int>(pNodes.size())) + " nodes, " +
                                                                                    Ogre::StringConverter::toString(static_cast<unsigned int>(pHalfEdges.size() / 2)) + " edges from " +
                                                                                    Ogre::StringConverter::toString(static_cast<unsigned int>(allRoadSegs.size())) + " raw segments.");
        }

        // Restore terrain interval
        if (nullptr != terrainIntervalAttr)
        {
            terrainIntervalAttr->setValue(savedTerrainInterval);
        }

        const unsigned int numSegs = static_cast<unsigned int>(gridZ.size() * (gridX.size() > 0 ? gridX.size() - 1 : 0) + gridX.size() * (gridZ.size() > 0 ? gridZ.size() - 1 : 0));
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Road grid: " + Ogre::StringConverter::toString(numSegs) +
                                                                                " segments. heightOffset unchanged (PRC excludes own mesh in getGroundHeight, "
                                                                                "so terrain+heightOffset is sampled correctly without z-fighting).");
    }

    // =========================================================================
    // buildOrganicRoadNetwork
    // Adds diagonal arteries through the city.  Each artery is a straight line
    // between two boundary points, SPLIT at every grid-line crossing so PRC
    // gets proper shared endpoints at crossings → clean junction patches.
    // =========================================================================
    void ProceduralCityComponent::buildOrganicRoadNetwork(std::vector<std::pair<Ogre::Vector2, Ogre::Vector2>>& allRoadSegs, Ogre::Real variance)
    {
        const std::vector<Ogre::Real>& gX = this->cityGridX;
        const std::vector<Ogre::Real>& gZ = this->cityGridZ;
        if (gX.size() < 3u || gZ.size() < 3u)
        {
            return;
        }

        const unsigned int mSeed = this->masterSeedAttr->getUInt();
        std::mt19937 rng(mSeed ^ 0xB4D1A7C2u);

        const int nX = static_cast<int>(gX.size());
        const int nZ = static_cast<int>(gZ.size());

        // Previously "const int numArts = 1 + static_cast<int>(variance * 2.0f); // 1-3",
        // completely ignoring how many blocks the grid actually has. A city
        // with 3x the blocks in each direction has ~9x the area but got the
        // exact same 1-3 diagonals, so they visually thinned out at scale.
        // Scale with sqrt(nX * nZ) -- proportional to the grid's "linear"
        // size rather than raw block count, so artery density (diagonals per
        // visible city extent) stays roughly constant instead of the ABSOLUTE
        // count staying constant. Still gated by variance (0 variance = 0
        // diagonals, matches existing "Road Variance" semantics), and still
        // capped so an enormous city doesn't get an unreadable diagonal mess.
        const Ogre::Real gridScaleFactor = std::sqrt(static_cast<Ogre::Real>(nX * nZ));
        const int scaledArts = static_cast<int>(std::round(variance * gridScaleFactor * 0.6f));
        const int numArts = Ogre::Math::Clamp(scaledArts, (variance > 0.01f) ? 1 : 0, 24);

        std::uniform_int_distribution<int> dSide(0, 3);
        std::uniform_int_distribution<int> dX(1, nX - 2);
        std::uniform_int_distribution<int> dZ(1, nZ - 2);

        // Minimum separation between artery endpoints prevents arteries starting
        // near each other and converging into a junction cluster in the city interior.
        const Ogre::Real minSep = std::min(gX.back() - gX.front(), gZ.back() - gZ.front()) * 0.28f;
        std::vector<Ogre::Vector2> usedPts;

        int placed = 0;
        for (int attempt = 0; attempt < numArts * 6 && placed < numArts; ++attempt)
        {
            int sideA = dSide(rng);
            int sideB = (sideA + 2) % 4; // always pick the OPPOSITE side -> long cross-city arteries

            auto boundaryPt = [&](int side) -> Ogre::Vector2
            {
                if (side == 0)
                {
                    return Ogre::Vector2(gX[static_cast<size_t>(dX(rng))], gZ.front());
                }
                if (side == 1)
                {
                    return Ogre::Vector2(gX[static_cast<size_t>(dX(rng))], gZ.back());
                }
                if (side == 2)
                {
                    return Ogre::Vector2(gX.front(), gZ[static_cast<size_t>(dZ(rng))]);
                }
                return Ogre::Vector2(gX.back(), gZ[static_cast<size_t>(dZ(rng))]);
            };

            const Ogre::Vector2 ptA = boundaryPt(sideA);
            const Ogre::Vector2 ptB = boundaryPt(sideB);
            if ((ptB - ptA).squaredLength() < 1.f)
            {
                continue;
            }

            bool tooClose = false;
            for (const auto& p : usedPts)
            {
                if ((ptA - p).length() < minSep || (ptB - p).length() < minSep)
                {
                    tooClose = true;
                    break;
                }
            }
            if (tooClose)
            {
                continue;
            }

            usedPts.push_back(ptA);
            usedPts.push_back(ptB);
            allRoadSegs.push_back({ptA, ptB});
            ++placed;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralCityComponent] buildOrganicRoadNetwork: placed " + Ogre::StringConverter::toString(placed) + "/" + Ogre::StringConverter::toString(numArts) +
                                                                               " diagonal arteries (grid " + Ogre::StringConverter::toString(nX) + "x" + Ogre::StringConverter::toString(nZ) + ").");
    }

    // =========================================================================
    // connectExternalRoad
    // =========================================================================

    void ProceduralCityComponent::connectExternalRoad(const std::vector<CityBlock>& blocks)
    {
        ProceduralRoadComponent* roadComp = this->findRoadComponent();
        if (nullptr == roadComp)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] roadComponentId=" + Ogre::StringConverter::toString(this->roadComponentId) + " set but component not found.");
            return;
        }

        // getRoadConnectionPoint / getRoadApproachDirection must be added to
        // ProceduralRoadComponent — see the separate ProceduralRoadComponent patch
        // below. Both expose existing private members (roadOrigin / loadedRoadEndpoint)
        // with no new data.
        const Ogre::Vector3 roadEndpt = roadComp->getRoadConnectionPoint(this->roadConnectionAtStart);

        // cityBounds are LOCAL to the city frame — bring the
        // WORLD road endpoint into local space first, clamp against the local
        // bounds, then transform the resulting entry point back to world for the
        // PRC call.  With cityFrame == IDENTITY this is just "minus cityOrigin".
        const Ogre::Vector3 localEndpt = this->cityFrame.Inverse() * (roadEndpt - this->cityOrigin);

        const Ogre::Vector4 bounds = this->cityBoundsAttr->getVector4();
        const float dxNeg = std::abs(localEndpt.x - bounds.x);
        const float dxPos = std::abs(localEndpt.x - bounds.z);
        const float dzNeg = std::abs(localEndpt.z - bounds.y);
        const float dzPos = std::abs(localEndpt.z - bounds.w);
        const float minDist = std::min({dxNeg, dxPos, dzNeg, dzPos});

        Ogre::Vector3 boundaryEntry;
        if (minDist == dxNeg)
        {
            boundaryEntry.x = bounds.x;
            boundaryEntry.z = Ogre::Math::Clamp(localEndpt.z, bounds.y, bounds.w);
        }
        else if (minDist == dxPos)
        {
            boundaryEntry.x = bounds.z;
            boundaryEntry.z = Ogre::Math::Clamp(localEndpt.z, bounds.y, bounds.w);
        }
        else if (minDist == dzNeg)
        {
            boundaryEntry.z = bounds.y;
            boundaryEntry.x = Ogre::Math::Clamp(localEndpt.x, bounds.x, bounds.z);
        }
        else
        {
            boundaryEntry.z = bounds.w;
            boundaryEntry.x = Ogre::Math::Clamp(localEndpt.x, bounds.x, bounds.z);
        }
        boundaryEntry.y = this->getGroundHeight(boundaryEntry); // LOCAL height

        roadComp->setRoadWidth(this->roadWidthAttr->getReal());
        // local -> world boundary crossing for the PRC call.
        const Ogre::Vector3 worldEntry = this->cityOrigin + this->cityFrame * boundaryEntry;
        roadComp->addRoadSegment(roadEndpt, worldEntry);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Connected road to city boundary at " + Ogre::StringConverter::toString(worldEntry));
    }

    // =========================================================================
    // createCityOnRenderThread
    // =========================================================================

    void ProceduralCityComponent::createCityOnRenderThread(std::vector<CityBatch>&& batches, bool skipCollisionRebuild)
    {
        GraphicsModule::RenderCommand cmd = [this, batches = std::move(batches), skipCollisionRebuild]() mutable
        {
            Ogre::Root* root = Ogre::Root::getSingletonPtr();
            Ogre::VaoManager* vm = root->getRenderSystem()->getVaoManager();
            if (nullptr != vm)
            {
                vm->_update();
            }

            Ogre::SceneManager* sm = this->gameObjectPtr->getSceneManager();
            Ogre::HlmsManager* hlms = root->getHlmsManager();

            // ----------------------------------------------------------------
            // Helper: expand one batch's 8-float vertices to 12-float GPU
            // layout (pos3 + normal3 + tangent4 + uv2), build VBO+IBO+VAO,
            // and attach as a SubMesh on the given mesh.
            // Empty batches get a 1-vertex dummy VAO so the SubMesh count
            // stays constant and submesh indices always match material slots.
            // ----------------------------------------------------------------
            auto buildSubMesh = [&](Ogre::MeshPtr& mesh, CityBatch& batch, Ogre::Vector3& minB, Ogre::Vector3& maxB)
            {
                Ogre::VertexElement2Vec elems;
                elems.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
                elems.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
                elems.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
                elems.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

                Ogre::SubMesh* sub = mesh->createSubMesh();

                if (batch.rawVertices.empty() || 0u == batch.numVertices)
                {
                    // Dummy VAO -- keeps SubMesh index stable.
                    float dummyV[12] = {};
                    Ogre::VertexBufferPackedVec dv;
                    dv.push_back(vm->createVertexBuffer(elems, 1u, Ogre::BT_IMMUTABLE, dummyV, false));
                    Ogre::VertexArrayObject* dVao = vm->createVertexArrayObject(dv, nullptr, Ogre::OT_TRIANGLE_LIST);
                    sub->mVao[Ogre::VpNormal].push_back(dVao);
                    sub->mVao[Ogre::VpShadow].push_back(dVao);
                    return;
                }

                const size_t numV = batch.numVertices;
                const size_t srcStride = 8u;
                const size_t dstStride = 12u;

                float* dst = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(numV * dstStride * sizeof(float), Ogre::MEMCATEGORY_GEOMETRY));

                for (size_t vi = 0; vi < numV; ++vi)
                {
                    const size_t s = vi * srcStride;
                    const size_t d = vi * dstStride;

                    // Position
                    dst[d + 0] = batch.rawVertices[s + 0];
                    dst[d + 1] = batch.rawVertices[s + 1];
                    dst[d + 2] = batch.rawVertices[s + 2];
                    minB.makeFloor(Ogre::Vector3(dst[d + 0], dst[d + 1], dst[d + 2]));
                    maxB.makeCeil(Ogre::Vector3(dst[d + 0], dst[d + 1], dst[d + 2]));

                    // Normal
                    dst[d + 3] = batch.rawVertices[s + 3];
                    dst[d + 4] = batch.rawVertices[s + 4];
                    dst[d + 5] = batch.rawVertices[s + 5];

                    // Tangent (computed from normal)
                    Ogre::Vector3 n(dst[d + 3], dst[d + 4], dst[d + 5]);
                    Ogre::Vector3 t;
                    if (std::abs(n.y) < 0.9f)
                    {
                        t = Ogre::Vector3::UNIT_Y.crossProduct(n).normalisedCopy();
                    }
                    else
                    {
                        t = n.crossProduct(Ogre::Vector3::UNIT_X).normalisedCopy();
                    }
                    dst[d + 6] = t.x;
                    dst[d + 7] = t.y;
                    dst[d + 8] = t.z;
                    dst[d + 9] = 1.f;

                    // UV
                    dst[d + 10] = batch.rawVertices[s + 6];
                    dst[d + 11] = batch.rawVertices[s + 7];
                }

                Ogre::VertexBufferPacked* vb = nullptr;
                try
                {
                    vb = vm->createVertexBuffer(elems, numV, Ogre::BT_IMMUTABLE, dst, true);
                }
                catch (Ogre::Exception& e)
                {
                    OGRE_FREE_SIMD(dst, Ogre::MEMCATEGORY_GEOMETRY);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] VB fail slot " + Ogre::StringConverter::toString(batch.materialSlot) + ": " + e.getDescription());
                    return;
                }

                const size_t numIdx = batch.rawIndices.size();
                Ogre::uint32* idxData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(numIdx * sizeof(Ogre::uint32), Ogre::MEMCATEGORY_GEOMETRY));
                memcpy(idxData, batch.rawIndices.data(), numIdx * sizeof(Ogre::uint32));

                Ogre::IndexBufferPacked* ib = nullptr;
                try
                {
                    ib = vm->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, numIdx, Ogre::BT_IMMUTABLE, idxData, true);
                }
                catch (Ogre::Exception& e)
                {
                    OGRE_FREE_SIMD(idxData, Ogre::MEMCATEGORY_GEOMETRY);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] IB fail slot " + Ogre::StringConverter::toString(batch.materialSlot) + ": " + e.getDescription());
                    return;
                }

                Ogre::VertexBufferPackedVec vbVec;
                vbVec.push_back(vb);
                Ogre::VertexArrayObject* vao = vm->createVertexArrayObject(vbVec, ib, Ogre::OT_TRIANGLE_LIST);
                sub->mVao[Ogre::VpNormal].push_back(vao);
                sub->mVao[Ogre::VpShadow].push_back(vao);
            };

            // ----------------------------------------------------------------
            // Build ONE unified mesh containing ALL geometry:
            //   SubMeshes 0..(NUM_BUILDING_VARIANTS*SLOTS_PER_VARIANT - 1)
            //       -> building geometry (4 variants x SLOTS_PER_VARIANT slots)
            //   SubMeshes N..N+1
            //       -> infrastructure (road slot, curb slot)
            //
            // Having a single Ogre::Item means PhysicsArtifactComponent
            // iterates ALL submeshes when building the TreeCollision hull,
            // so every building and road surface gets collision.
            //
            // Previously: 4 separate building Items + 1 infra Item, only
            // the first Item was passed to gameObjectPtr->init(), so only
            // 1/5th of the geometry had collision.
            // ----------------------------------------------------------------
            const Ogre::String id = Ogre::StringConverter::toString(this->gameObjectPtr->getId());
            const Ogre::String unifiedMeshName = "CityUnified_" + id;

            // Remove any stale mesh from a previous generation.
            {
                Ogre::MeshManager& mm = Ogre::MeshManager::getSingleton();
                Ogre::MeshPtr ex = mm.getByName(unifiedMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
                if (false == ex.isNull())
                {
                    mm.remove(ex->getHandle());
                }
            }

            Ogre::MeshPtr unifiedMesh = Ogre::MeshManager::getSingleton().createManual(unifiedMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, &NOWA::gDummyMeshLoader);

            Ogre::Vector3 uMinB(std::numeric_limits<float>::max());
            Ogre::Vector3 uMaxB(-std::numeric_limits<float>::max());

            // --- Building slots (variants x slots each) ---
            const unsigned int buildingSlotCount = NUM_BUILDING_VARIANTS * SLOTS_PER_VARIANT;
            for (unsigned int s = 0u; s < buildingSlotCount; ++s)
            {
                buildSubMesh(unifiedMesh, batches[s], uMinB, uMaxB);
            }

            // --- Infrastructure slots (road + curb) ---
            for (unsigned int s = 0u; s < 2u; ++s)
            {
                buildSubMesh(unifiedMesh, batches[INFRA_BATCH_OFFSET + s], uMinB, uMaxB);
            }

            if (uMinB.x > uMaxB.x)
            {
                uMinB = Ogre::Vector3(-1.f);
                uMaxB = Ogre::Vector3(1.f);
            }
            Ogre::Aabb uAabb;
            uAabb.setExtents(uMinB, uMaxB);
            unifiedMesh->_setBounds(uAabb, false);
            unifiedMesh->_setBoundingSphereRadius(uAabb.getRadius());

            Ogre::Item* unifiedItem = sm->createItem(unifiedMesh, Ogre::SCENE_STATIC);

            // ----------------------------------------------------------------
            // Apply datablocks -- submesh index follows the same slot order
            // as the buildSubMesh loop above.
            // ----------------------------------------------------------------
            const unsigned int numDistricts = static_cast<unsigned int>(this->districts.size());
            const unsigned int d0 = (numDistricts > 0u) ? 0u : static_cast<unsigned int>(-1);

            unsigned int subIdx = 0u;

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] === Datablock assignment (subMesh -> slot -> datablock) ===");

            auto applyDb = [&](const Ogre::String& dbName, const char* slotLabel)
            {
                // Log every assignment so wrong datablocks can be traced
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent]  subMesh " + Ogre::StringConverter::toString(subIdx) + "  slot=" + Ogre::String(slotLabel) + "  datablock='" + dbName + "'");

                if (false == dbName.empty())
                {
                    Ogre::HlmsDatablock* db = hlms->getDatablockNoDefault(dbName);
                    if (nullptr != db)
                    {
                        unifiedItem->getSubItem(subIdx)->setDatablock(db);
                    }
                    else
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                            "[ProceduralCityComponent]  *** DATABLOCK NOT FOUND: '" + dbName + "' (subMesh " + Ogre::StringConverter::toString(subIdx) + " slot=" + Ogre::String(slotLabel) + ") ***");
                    }
                }
                ++subIdx;
            };

            for (unsigned int vi = 0u; vi < NUM_BUILDING_VARIANTS; ++vi)
            {
                const Ogre::String doorDb = (vi % 2u == 0u) ? this->doorDatablockAttr->getString() : Ogre::String("city_door_02");
                const Ogre::String garageDb = this->garageDatablockAttr->getString();

                // Submesh order per variant: face(0), roof(1), window(2), trim(3), door(4), garage(5)
                // Slot 0 contains the building outer face geometry (formerly "wall").
                // wallDatablocks was removed from CityDistrict — use roofDatablocks[0] as
                // a solid PBR material for the outer faces until a dedicated facade attribute is added.
                if (d0 < numDistricts)
                {
                    // slot 0 — main building faces (from trimH to roofline). Randomly varied per variant.
                    // Uses roofDatablocks as facade material pool (solid PBR stone/brick textures).
                    // TODO: add dedicated DistrictFacadeDatablock attributes for full control.
                    applyDb(this->districts[d0].faceDatablocks[vi % 6], "face");     // slot 0 — main faces
                    applyDb(this->districts[d0].roofDatablocks[vi % 3], "roof");     // slot 1 — roof
                    applyDb(this->districts[d0].windowDatablocks[vi % 4], "window"); // slot 2 — windows
                    // slot 3 — trim: the thin ground-level plinth band (max 1.5m tall).
                    // Uses trimDatablocks which contain stone/cobblestone textures as accent.
                    applyDb(this->districts[d0].trimDatablocks[vi % 2], "trim"); // slot 3 — base plinth
                }
                else
                {
                    subIdx += 4u; // skip face + roof + window + trim
                }
                applyDb(doorDb, "door");     // slot 4
                applyDb(garageDb, "garage"); // slot 5
            }

            // Infrastructure submeshes (road, curb)
            applyDb(this->roadDatablockAttr->getString(), "road");
            applyDb(this->curbDatablockAttr->getString(), "curb");

            // ----------------------------------------------------------------
            // Attach to scene
            // ----------------------------------------------------------------
            Ogre::SceneNode* cityNode = sm->getRootSceneNode(Ogre::SCENE_STATIC)->createChildSceneNode(Ogre::SCENE_STATIC);
            cityNode->setPosition(this->cityOrigin);
            // Apply the captured city frame.
            // Quaternion::IDENTITY here silently discarded the frame: the LOCAL
            // city map (built with heights along the RADIAL up axis) was attached
            // to the world WITHOUT the rotation.  On the underside that flips the
            // whole height field relative to the surface — the city bowl curves
            // AWAY from the planet instead of hugging it, and roofs point AT the
            // planet: exactly the "mirrored / upside down" look.  This single
            // line is the local→world rotation for the entire building mesh.
            cityNode->setOrientation(this->cityFrame);
            cityNode->setScale(Ogre::Vector3::UNIT_SCALE);
            cityNode->attachObject(unifiedItem);
            sm->notifyStaticAabbDirty(unifiedItem);
            sm->notifyStaticDirty(sm->getRootSceneNode(Ogre::SCENE_STATIC));

            if (nullptr != vm)
            {
                vm->_update();
            }

            // Store for lifecycle management (clear, regenerate, destroy).
            // Use slot 0 of the first batch as the canonical storage location.
            // All other batch slots are left with their geometry data intact
            // for any future per-batch queries but hold no Items/Nodes.
            this->cityBatches = std::move(batches);
            this->cityBatches[0].items.push_back(unifiedItem);
            this->cityBatches[0].nodes.push_back(cityNode);

            // ----------------------------------------------------------------
            // Register the unified Item so PhysicsArtifactComponent builds
            // its TreeCollision from the complete mesh -- ALL submeshes
            // (every building variant + road + curb) are included.
            //
            // Previously only the first building variant Item was registered,
            // so collision covered only ~1/5 of the actual geometry.
            // ----------------------------------------------------------------
            this->gameObjectPtr->init(unifiedItem);
            this->gameObjectPtr->setDoNotDestroyMovableObject(true);

            // This rebuild of the Newton TreeCollision hull
            // (optimize=true, full BVH build over the ENTIRE unified
            // buildings+road+curb mesh) is exactly the "1-5 seconds" cost
            // the comment in rebuildBatchesFromStoredBuildings already warns
            // about -- and it scales with city size. Interactive Segment-mode
            // editing (X-delete, "T" sink-nudge) calls this function on
            // every single keystroke via rebuildBatchesFromStoredBuildings;
            // without a way to skip it, every keystroke pays this full cost
            // synchronously (enqueueAndWait blocks the logic thread), which
            // is what turned a single delete into a ~30s stall and made "T"
            // nudging feel completely unresponsive. skipCollisionRebuild
            // (default false, so every OTHER call site -- generateCity,
            // loadOrGenerateCity, generateBuildingsOnly -- is completely
            // unaffected) lets rebuildBatchesFromStoredBuildings opt out; the
            // hull is rebuilt exactly once, when Segment mode is actually
            // left (see updateModificationState below).
            if (false == skipCollisionRebuild && nullptr != this->physicsArtifactComponent && true == this->buildingCollisionAttr->getBool())
            {
                const auto collisionStart = std::chrono::high_resolution_clock::now();
                this->physicsArtifactComponent->reCreateCollision();
                const double collisionMs = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - collisionStart).count();
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Timing: building collision (TreeCollision): " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(collisionMs)) + " ms");
            }

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralCityComponent] Created unified city mesh '" + unifiedMeshName + "' with " + Ogre::StringConverter::toString(unifiedMesh->getNumSubMeshes()) +
                                                                                   " submeshes. Bounds: min=" + Ogre::StringConverter::toString(uMinB) + " max=" + Ogre::StringConverter::toString(uMaxB));
        };

        GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "ProceduralCityComponent::Create");
    }

    // =========================================================================
    // destroyCityOnRenderThread
    // =========================================================================

    void ProceduralCityComponent::destroyCityOnRenderThread(void)
    {
        Ogre::SceneManager* sm = this->gameObjectPtr->getSceneManager();
        for (auto& batch : this->cityBatches)
        {
            for (size_t i = 0; i < batch.items.size(); ++i)
            {
                if (nullptr != batch.nodes[i])
                {
                    batch.nodes[i]->detachAllObjects();
                    GraphicsModule::getInstance()->removeTrackedNode(batch.nodes[i]);
                    sm->destroySceneNode(batch.nodes[i]);
                    batch.nodes[i] = nullptr;
                }
                if (nullptr != batch.items[i])
                {
                    Ogre::MeshPtr m = batch.items[i]->getMesh();
                    sm->destroyItem(batch.items[i]);
                    batch.items[i] = nullptr;
                    if (false == m.isNull())
                    {
                        const Ogre::String& mn = m->getName();
                        if (mn.find("CityBuildings_") != Ogre::String::npos || mn.find("CityInfra_") != Ogre::String::npos || mn.find("CityCollision_") != Ogre::String::npos)
                        {
                            Ogre::MeshManager::getSingleton().remove(m->getHandle());
                        }
                    }
                }
            }
            batch.items.clear();
            batch.nodes.clear();
            batch.rawVertices.clear();
            batch.rawIndices.clear();
            batch.numVertices = 0;
            batch.instances.clear();
        }
        this->cityBatches.clear();
        sm->notifyStaticDirty(sm->getRootSceneNode(Ogre::SCENE_STATIC));
        this->destroyPlanetPlaceholderOnRenderThread();
        // Important: if  this->gameObjectPtr->setDoNotDestroyMovableObject(true); is called, then movable object must be nulled!
        this->gameObjectPtr->nullMovableObject();
    }

    void ProceduralCityComponent::ensurePlanetPlaceholderOnRenderThread(void)
    {
        Ogre::SceneNode* cityNode = this->gameObjectPtr->getSceneNode();
        if (nullptr == cityNode)
        {
            return;
        }
        if (nullptr == this->planetPlaceholderItem)
        {
            Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
            const Ogre::SceneMemoryMgrTypes sceneType = true == cityNode->isStatic() ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC;
            this->planetPlaceholderItem = sceneManager->createItem("Node.mesh", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, sceneType);
            this->planetPlaceholderItem->setQueryFlags(0);
            this->planetPlaceholderItem->setCastShadows(false);
            cityNode->attachObject(this->planetPlaceholderItem);
        }
        if (this->gameObjectPtr->getMovableObject() != this->planetPlaceholderItem)
        {
            this->gameObjectPtr->setDoNotDestroyMovableObject(true);
            this->gameObjectPtr->init(this->planetPlaceholderItem);
        }
        // Only after attachObject / init (they make it visible again): never rendered, never picked
        this->planetPlaceholderItem->setVisible(false);
        this->planetPlaceholderItem->setVisibilityFlags(0);
    }

    void ProceduralCityComponent::destroyPlanetPlaceholderOnRenderThread(void)
    {
        if (nullptr == this->planetPlaceholderItem)
        {
            return;
        }
        if (this->gameObjectPtr->getMovableObject() == this->planetPlaceholderItem)
        {
            this->gameObjectPtr->nullMovableObject();
        }
        if (nullptr != this->planetPlaceholderItem->getParentSceneNode())
        {
            this->planetPlaceholderItem->getParentSceneNode()->detachObject(this->planetPlaceholderItem);
        }
        this->gameObjectPtr->getSceneManager()->destroyItem(this->planetPlaceholderItem);
        this->planetPlaceholderItem = nullptr;
    }

    // =========================================================================
    // Cache file
    // =========================================================================

    Ogre::String ProceduralCityComponent::getCityDataFilePath(void) const
    {
        Ogre::String p = this->gameObjectPtr->getGlobal() ? Core::getSingletonPtr()->getCurrentProjectPath() : Core::getSingletonPtr()->getCurrentProjectPath() + "/" + Core::getSingletonPtr()->getSceneName();
        return p + "/City_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + ".citydata";
    }

    uint64_t ProceduralCityComponent::computeChecksum(void) const
    {
        uint64_t cs = 1469598103934665603ULL;
        cityHashCombine(cs, static_cast<uint64_t>(this->masterSeedAttr->getUInt()));
        cityHashCombine(cs, cityHashReal(this->blockSizeAttr->getReal()));
        cityHashCombine(cs, cityHashReal(this->roadWidthAttr->getReal()));
        cityHashCombine(cs, cityHashReal(this->sidewalkWidthAttr->getReal()));
        cityHashCombine(cs, cityHashReal(this->curbHeightAttr->getReal()));
        cityHashCombine(cs, static_cast<uint64_t>(this->generateRoadsAttr->getBool() ? 1u : 0u));
        // Gradient alignment changes the actual road/curb/intersection geometry (surface
        // tilt on a planet), so it must be in the checksum — otherwise toggling it hits the
        // cache and the road mesh is never rebuilt with the new tilt.
        cityHashCombine(cs, static_cast<uint64_t>(this->gradientAlignmentAttr->getBool() ? 1u : 0u));
        // Planet mode frames are derived from the real planet centre and heights come from the planet surface,
        // so caches written with the old (0,0,0) centre assumption must be regenerated.
        if (true == this->gradientAlignmentAttr->getBool())
        {
            cityHashCombine(cs, static_cast<uint64_t>(2u));
            // Planet layout on the cube sphere and its build rules
            cityHashCombine(cs, static_cast<uint64_t>(3u));
            cityHashCombine(cs, cityHashReal(this->coverageAngleAttr->getReal()));
            const Ogre::Vector4 mask = this->buildLayerMaskAttr->getVector4();
            cityHashCombine(cs, cityHashReal(mask.x));
            cityHashCombine(cs, cityHashReal(mask.y));
            cityHashCombine(cs, cityHashReal(mask.z));
            cityHashCombine(cs, cityHashReal(mask.w));
            cityHashCombine(cs, cityHashReal(this->maxBuildSlopeAttr->getReal()));
            cityHashCombine(cs, cityHashReal(this->maxRoadSlopeAttr->getReal()));
            cityHashCombine(cs, static_cast<uint64_t>(this->avoidWaterAttr->getBool() ? 1u : 0u));
            cityHashCombine(cs, cityHashString(this->roadStyleAttr->getListSelectedValue()));
        }
        // CRITICAL: road variance must be in checksum so the cache is invalidated when the
        // designer changes it.  Without this, changing variance from 0→0.5 hits the cache
        // and never reaches buildCityRoadNetwork/buildOrganicRoadNetwork.
        cityHashCombine(cs, cityHashReal(this->roadVarianceAttr->getReal()));
        cityHashCombine(cs, static_cast<uint64_t>(this->generateGarageAttr->getBool() ? 1u : 0u));
        cityHashCombine(cs, cityHashString(this->doorDatablockAttr->getString()));
        const Ogre::Vector4 b = this->cityBoundsAttr->getVector4();
        cityHashCombine(cs, cityHashReal(b.x));
        cityHashCombine(cs, cityHashReal(b.y));
        cityHashCombine(cs, cityHashReal(b.z));
        cityHashCombine(cs, cityHashReal(b.w));
        cityHashCombine(cs, static_cast<uint64_t>(this->districts.size()));
        for (const auto& d : this->districts)
        {
            cityHashCombine(cs, cityHashString(d.type));
            cityHashCombine(cs, cityHashReal(d.minHeight));
            cityHashCombine(cs, cityHashReal(d.maxHeight));
            cityHashCombine(cs, cityHashReal(d.minFootprint.x));
            cityHashCombine(cs, cityHashReal(d.minFootprint.y));
            cityHashCombine(cs, cityHashReal(d.maxFootprint.x));
            cityHashCombine(cs, cityHashReal(d.maxFootprint.y));
            cityHashCombine(cs, cityHashReal(d.density));
            for (int v = 0; v < 6; ++v)
            {
                cityHashCombine(cs, cityHashString(d.faceDatablocks[v]));
            }
            for (int v = 0; v < 3; ++v)
            {
                cityHashCombine(cs, cityHashString(d.roofDatablocks[v]));
            }
            for (int v = 0; v < 4; ++v)
            {
                cityHashCombine(cs, cityHashString(d.windowDatablocks[v]));
            }
            for (int v = 0; v < 2; ++v)
            {
                cityHashCombine(cs, cityHashString(d.trimDatablocks[v]));
            }
        }
        return cs;
    }

    bool ProceduralCityComponent::saveCityDataToFile(const std::vector<CityBatch>& batches)
    {
        std::ofstream out(this->getCityDataFilePath().c_str(), std::ios::binary);
        if (false == out.is_open())
        {
            return false;
        }
        const char mg[4] = {'C', 'I', 'T', 'Y'};
        const uint32_t ver = CITY_CACHE_VERSION;
        const uint64_t cs = this->computeChecksum();
        const uint32_t bc = static_cast<uint32_t>(batches.size());
        out.write(mg, 4);
        out.write(reinterpret_cast<const char*>(&ver), sizeof(ver));
        out.write(reinterpret_cast<const char*>(&cs), sizeof(cs));
        out.write(reinterpret_cast<const char*>(&bc), sizeof(bc));
        for (const auto& batch : batches)
        {
            const uint32_t slot = batch.materialSlot;
            const uint64_t di = static_cast<uint64_t>(batch.districtIdx);
            const uint64_t ic = static_cast<uint64_t>(batch.instances.size());
            out.write(reinterpret_cast<const char*>(&slot), sizeof(slot));
            out.write(reinterpret_cast<const char*>(&di), sizeof(di));
            out.write(reinterpret_cast<const char*>(&ic), sizeof(ic));
            for (const auto& inst : batch.instances)
            {
                const float pos[3] = {inst.position.x, inst.position.y, inst.position.z};
                const float ori[4] = {inst.orientation.w, inst.orientation.x, inst.orientation.y, inst.orientation.z};
                const float fp[3] = {inst.footprint.x, inst.footprint.y, inst.footprint.z};
                const uint32_t arch = inst.archetypeIdx;
                const uint32_t vs = inst.variantSeed;
                const uint32_t rt = inst.roofType;
                const float rp = inst.roofPitch;
                const float gh = inst.groundHeight;
                // Persist the per-building nudge.
                const float esd = inst.extraSinkDepth;
                out.write(reinterpret_cast<const char*>(pos), sizeof(pos));
                out.write(reinterpret_cast<const char*>(ori), sizeof(ori));
                out.write(reinterpret_cast<const char*>(fp), sizeof(fp));
                out.write(reinterpret_cast<const char*>(&arch), sizeof(arch));
                out.write(reinterpret_cast<const char*>(&vs), sizeof(vs));
                out.write(reinterpret_cast<const char*>(&rt), sizeof(rt));
                out.write(reinterpret_cast<const char*>(&rp), sizeof(rp));
                out.write(reinterpret_cast<const char*>(&gh), sizeof(gh));
                out.write(reinterpret_cast<const char*>(&esd), sizeof(esd));
            }
        }
        return true;
    }

    bool ProceduralCityComponent::loadCityDataFromFile(std::vector<CityBatch>& outBatches)
    {
        std::ifstream in(this->getCityDataFilePath().c_str(), std::ios::binary);
        if (false == in.is_open())
        {
            return false;
        }
        char mg[4] = {};
        in.read(mg, 4);
        if (false == in.good() || mg[0] != 'C' || mg[1] != 'I' || mg[2] != 'T' || mg[3] != 'Y')
        {
            return false;
        }
        uint32_t ver = 0;
        in.read(reinterpret_cast<char*>(&ver), sizeof(ver));
        if (false == in.good() || ver != CITY_CACHE_VERSION)
        {
            return false;
        }
        uint64_t storedCs = 0;
        in.read(reinterpret_cast<char*>(&storedCs), sizeof(storedCs));
        if (false == in.good() || storedCs != this->computeChecksum())
        {
            return false;
        }
        uint32_t bc = 0;
        in.read(reinterpret_cast<char*>(&bc), sizeof(bc));
        if (false == in.good())
        {
            return false;
        }

        std::vector<CityBatch> loaded;
        loaded.reserve(bc);
        for (uint32_t bi = 0; bi < bc; ++bi)
        {
            CityBatch batch;
            uint32_t slot = 0;
            uint64_t di = 0;
            uint64_t ic = 0;
            in.read(reinterpret_cast<char*>(&slot), sizeof(slot));
            in.read(reinterpret_cast<char*>(&di), sizeof(di));
            in.read(reinterpret_cast<char*>(&ic), sizeof(ic));
            if (false == in.good())
            {
                return false;
            }
            batch.materialSlot = slot;
            batch.districtIdx = static_cast<size_t>(di);
            batch.instances.reserve(static_cast<size_t>(ic));
            for (uint64_t ii = 0; ii < ic; ++ii)
            {
                float pos[3] = {}, ori[4] = {1.f, 0.f, 0.f, 0.f}, fp[3] = {};
                uint32_t arch = 0, vs = 0, rt = 0;
                float rp = 0.f, gh = 0.f;
                in.read(reinterpret_cast<char*>(pos), sizeof(pos));
                in.read(reinterpret_cast<char*>(ori), sizeof(ori));
                in.read(reinterpret_cast<char*>(fp), sizeof(fp));
                in.read(reinterpret_cast<char*>(&arch), sizeof(arch));
                in.read(reinterpret_cast<char*>(&vs), sizeof(vs));
                in.read(reinterpret_cast<char*>(&rt), sizeof(rt));
                in.read(reinterpret_cast<char*>(&rp), sizeof(rp));
                in.read(reinterpret_cast<char*>(&gh), sizeof(gh));
                // Read the per-building nudge saved by
                // saveCityDataToFile above.
                float esd = 0.f;
                in.read(reinterpret_cast<char*>(&esd), sizeof(esd));
                if (false == in.good())
                {
                    return false;
                }
                BuildingInstance inst;
                inst.position = Ogre::Vector3(pos[0], pos[1], pos[2]);
                inst.orientation = Ogre::Quaternion(ori[0], ori[1], ori[2], ori[3]);
                inst.footprint = Ogre::Vector3(fp[0], fp[1], fp[2]);
                inst.archetypeIdx = arch;
                inst.variantSeed = vs;
                inst.roofType = rt;
                inst.roofPitch = rp;
                inst.groundHeight = gh;
                inst.extraSinkDepth = esd;
                batch.instances.push_back(inst);
            }
            loaded.push_back(std::move(batch));
        }

        // Rebuild storedBuildings from the instances just read
        // from disk, BEFORE 'loaded' is touched further or moved out. Only
        // the base+0 slot of each variant group actually carries instances
        // (that's the only slot generateCityLayout ever pushed into when the
        // city was first generated / saved) — the loop below simply collects
        // whatever each batch's instances vector holds, empty or not, so it
        // needs no knowledge of that layout.
        this->storedBuildings.clear();
        this->selectedBuildingIdx = -1;
        for (const auto& batch : loaded)
        {
            for (const auto& inst : batch.instances)
            {
                this->storedBuildings.push_back(inst);
            }
        }

        // Regenerate geometry from saved instances.
        // Slots 0..INFRA_BATCH_OFFSET-1 are building slots (4 variants × 5 slots each),
        // regenerated from BuildingInstance data.  Infra slots (road/curb/wall) have
        // no BuildingInstances and must be regenerated from scratch if changed.
        // Planet layout: no geometry here, the tiles build it when they are streamed in
        const bool skipBuildingGeometry = this->isPlanetLayout();
        for (auto& batch : loaded)
        {
            if (batch.materialSlot >= INFRA_BATCH_OFFSET || true == skipBuildingGeometry)
            {
                continue;
            }
            // Each variant batch only stores instances in its wall-slot (base+0).
            // The other 4 slots in the same variant group are regenerated by routing
            // the same building data to the right output buffers.
            for (const auto& inst : batch.instances)
            {
                if (inst.archetypeIdx >= this->districts.size())
                {
                    continue;
                }
                const CityDistrict& d = this->districts[inst.archetypeIdx];
                std::vector<float> wV, rV, winV, tV, dV;
                std::vector<Ogre::uint32> wI, rI, winI, tI, dI;
                size_t wN = 0, rN = 0, winN = 0, tN = 0, dN = 0;
                std::vector<float> gV;
                std::vector<Ogre::uint32> gI;
                size_t gN = 0;
                this->generateBuildingGeometry(inst, d, this->cityOrigin, wV, wI, wN, rV, rI, rN, winV, winI, winN, tV, tI, tN, dV, dI, dN, gV, gI, gN);

                // Route to the correct variant batch group
                const unsigned int vi = inst.variantSeed % NUM_BUILDING_VARIANTS;
                const unsigned int batchBase = vi * SLOTS_PER_VARIANT;

                auto ap = [](std::vector<float>& dstV, std::vector<Ogre::uint32>& dstI, size_t& dstN, const std::vector<float>& srcV, const std::vector<Ogre::uint32>& srcI, size_t srcN)
                {
                    const Ogre::uint32 base = static_cast<Ogre::uint32>(dstN);
                    dstV.insert(dstV.end(), srcV.begin(), srcV.end());
                    for (auto idx : srcI)
                    {
                        dstI.push_back(idx + base);
                    }
                    dstN += srcN;
                };

                // Only accumulate if this batch is the wall-slot of its variant group
                // (the other 4 slots were not stored in the cache as separate batch entries
                // with instances — they need to be re-accumulated here from the wall-slot instances)
                if (batch.materialSlot == batchBase + 0)
                {
                    ap(batch.rawVertices, batch.rawIndices, batch.numVertices, wV, wI, wN);
                }
                // Find the matching sibling batches in the loaded list and fill them too
                for (auto& sibling : loaded)
                {
                    if (sibling.materialSlot == batchBase + 1)
                    {
                        ap(sibling.rawVertices, sibling.rawIndices, sibling.numVertices, rV, rI, rN);
                    }
                    else if (sibling.materialSlot == batchBase + 2)
                    {
                        ap(sibling.rawVertices, sibling.rawIndices, sibling.numVertices, winV, winI, winN);
                    }
                    else if (sibling.materialSlot == batchBase + 3)
                    {
                        ap(sibling.rawVertices, sibling.rawIndices, sibling.numVertices, tV, tI, tN);
                    }
                    else if (sibling.materialSlot == batchBase + 4)
                    {
                        ap(sibling.rawVertices, sibling.rawIndices, sibling.numVertices, dV, dI, dN);
                    }
                    else if (sibling.materialSlot == batchBase + 5)
                    {
                        ap(sibling.rawVertices, sibling.rawIndices, sibling.numVertices, gV, gI, gN);
                    }
                }
            }
        }
        outBatches = std::move(loaded);
        return true;
    }

    void ProceduralCityComponent::deleteCityDataFile(void)
    {
        std::remove(this->getCityDataFilePath().c_str());
    }

    // =========================================================================
    // getGroundHeight — ProceduralRoadComponent / FoliageVolumeComponent pattern
    // =========================================================================

    Ogre::Real ProceduralCityComponent::getGroundHeight(const Ogre::Vector3& position) const
    {
        Ogre::Real height = position.y;
        this->tryGetGroundHeight(position, height);
        return height;
    }

    bool ProceduralCityComponent::tryGetGroundHeight(const Ogre::Vector3& position, Ogre::Real& outHeight) const
    {
        outHeight = position.y;

        // Planet mode: read the surface directly from the planet along the vertical line of the city frame (no raycast)
        if (true == this->gradientAlignmentAttr->getBool() && nullptr != this->planetTerraComponent)
        {
            const Ogre::Vector3 up = this->cityFrame * Ogre::Vector3::UNIT_Y;
            const Ogre::Vector3 linePoint = this->cityOrigin + this->cityFrame * Ogre::Vector3(position.x, 0.0f, position.z);
            Ogre::Vector3 worldSurface;
            if (true == this->samplePlanetAlongLine(linePoint, up, worldSurface))
            {
                outHeight = up.dotProduct(worldSurface - this->cityOrigin);
                return true;
            }
            // Beyond the planet horizon of the city frame: no ground, height stays on the frame plane
            outHeight = 0.0f;
            return false;
        }

        if (nullptr == this->groundQuery)
        {
            return false;
        }

        // Build the ray in the city frame.
        const Ogre::Vector3 up = this->cityFrame * Ogre::Vector3::UNIT_Y;
        const Ogre::Vector3 worldXZ = this->cityOrigin + this->cityFrame * Ogre::Vector3(position.x, 0.0f, position.z);
        const Ogre::Vector3 rayStart = worldXZ + up * 1000.f;
        Ogre::Ray ray(rayStart, -up);
        this->groundQuery->setRay(ray);

        std::vector<Ogre::MovableObject*> exclude;
        for (const auto& b : this->cityBatches)
        {
            for (auto* item : b.items)
            {
                if (nullptr != item)
                {
                    exclude.push_back(item);
                }
            }
        }

        Ogre::Vector3 hp;
        Ogre::MovableObject* ho = nullptr;
        Ogre::Real hd = 0.f;
        Ogre::Vector3 hn;
        bool hit = MathHelper::getInstance()->getRaycastFromPoint(this->groundQuery, AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera(), hp, (size_t&)ho, hd, hn, &exclude);

        if (hit && nullptr != ho)
        {
            // Reject editor helper objects: Ogre::Light node meshes (LightDirectional.mesh etc.),
            // Ogre::Camera helpers, node.mesh gizmos. These are visible in the editor as indicator
            // objects but are NOT terrain — hitting them returns the gizmo altitude instead of the
            // actual terrain height, causing buildings/roads to appear at wrong Y positions.
            const Ogre::String& movType = ho->getMovableType();

            bool isEditorHelper = (movType == "Light" || movType == "Camera");
            if (false == isEditorHelper && movType == "Item")
            {
                Ogre::Item* hitItem = static_cast<Ogre::Item*>(ho);
                if (false == hitItem->getMesh().isNull())
                {
                    const Ogre::String& mName = hitItem->getMesh()->getName();
                    isEditorHelper = mName.find("Light") != Ogre::String::npos || mName.find("light") != Ogre::String::npos || mName.find("Camera") != Ogre::String::npos || mName.find("camera") != Ogre::String::npos ||
                                     mName.find("node.") != Ogre::String::npos || mName.find("Node.") != Ogre::String::npos || mName.find("arrow") != Ogre::String::npos || mName.find("Arrow") != Ogre::String::npos ||
                                     mName.find("gizmo") != Ogre::String::npos || mName.find("Gizmo") != Ogre::String::npos;
                }
            }

            if (false == isEditorHelper)
            {
                // Accept the hit if it is within 2000m ALONG THE RAY.
                // Measured along the ray direction instead of
                // as a world-Y difference — a world-Y delta is meaningless once the
                // ray no longer points along world -Y (rotated node / underside).
                // hp = rayStart - up * t  →  t = (rayStart - hp) · up
                const Ogre::Real hitDist = (rayStart - hp).dotProduct(up);
                if (hitDist < 0.f || hitDist > 2000.f)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralCityComponent] getGroundHeight: hit dist=" + Ogre::StringConverter::toString(hitDist) + " rejected (behind ray start or >2000m away).");
                }
                else
                {
                    // LOCAL height along the frame's up axis,
                    // relative to cityOrigin (was: world hp.y).
                    outHeight = up.dotProduct(hp - this->cityOrigin);
                    return true;
                }
            }
            // else fall through to ground plane fallback below
        }

        // Fallback plane through cityOrigin with normal 'up'
        // — the direct generalization of the fixed groundPlane(UNIT_Y, 0), which
        // was a world-space plane and wrong for any placed/rotated node.
        Ogre::Plane framePlane(up, this->cityOrigin);
        std::pair<bool, Ogre::Real> res = ray.intersects(framePlane);
        if (res.first && res.second > 0.f)
        {
            const Ogre::Vector3 p = ray.getPoint(res.second);
            outHeight = up.dotProduct(p - this->cityOrigin);
        }
        return false;
    }

    void ProceduralCityComponent::updatePlanetInfo(void)
    {
        this->planetTerraComponent = nullptr;
        this->planetCenter = Ogre::Vector3::ZERO;
        this->planetOrientation = Ogre::Quaternion::IDENTITY;
        this->planetScale = Ogre::Vector3::UNIT_SCALE;
        this->planetRadius = 0.0f;

        if (false == this->gradientAlignmentAttr->getBool() || nullptr == this->gameObjectPtr)
        {
            return;
        }

        const Ogre::Vector3 cityPosition = this->gameObjectPtr->getSceneNode()->_getDerivedPositionUpdated();

        // The planet the city stands on = the one whose surface (radius) is nearest to the city node
        Ogre::Real bestSurfaceDistance = std::numeric_limits<Ogre::Real>::max();
        const auto planetGameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromComponent(PlanetTerraComponent::getStaticClassName());
        for (const auto& planetGameObject : planetGameObjects)
        {
            if (nullptr == planetGameObject)
            {
                continue;
            }
            auto planetCompPtr = NOWA::makeStrongPtr(planetGameObject->getComponent<PlanetTerraComponent>());
            if (nullptr == planetCompPtr)
            {
                continue;
            }

            const Ogre::Vector3 center = planetGameObject->getSceneNode()->_getDerivedPositionUpdated();
            const Ogre::Vector3 scale = planetGameObject->getSceneNode()->_getDerivedScaleUpdated();
            const Ogre::Real averageScale = (std::abs(scale.x) + std::abs(scale.y) + std::abs(scale.z)) / 3.0f;
            const Ogre::Real radius = planetCompPtr->getRadius() * averageScale;
            const Ogre::Real surfaceDistance = std::abs((cityPosition - center).length() - radius);
            if (surfaceDistance < bestSurfaceDistance)
            {
                bestSurfaceDistance = surfaceDistance;
                this->planetTerraComponent = planetCompPtr.get();
                this->planetCenter = center;
                this->planetOrientation = planetGameObject->getSceneNode()->_getDerivedOrientationUpdated();
                this->planetScale = scale;
                this->planetRadius = radius;
            }
        }

        if (nullptr != this->planetTerraComponent)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralCityComponent] Planet mode: planet centre " + Ogre::StringConverter::toString(this->planetCenter) + ", radius " +
                                                                                   Ogre::StringConverter::toString(this->planetRadius) + " for city '" + this->gameObjectPtr->getName() + "'.");
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[ProceduralCityComponent] Gradient Alignment is on, but no PlanetTerraComponent was found for city '" + this->gameObjectPtr->getName() + "'. Falling back to planet centre (0,0,0) and ground raycasts.");
        }
    }

    bool ProceduralCityComponent::samplePlanetAlongLine(const Ogre::Vector3& linePoint, const Ogre::Vector3& up, Ogre::Vector3& outWorldSurface) const
    {
        if (nullptr == this->planetTerraComponent || this->planetRadius <= 0.0f)
        {
            return false;
        }

        const Ogre::Quaternion inversePlanetOrientation = this->planetOrientation.Inverse();
        const Ogre::Real averageScale = (std::abs(this->planetScale.x) + std::abs(this->planetScale.y) + std::abs(this->planetScale.z)) / 3.0f;

        // Intersect the line linePoint + up * t with a sphere around the planet centre, take the near (upper) hit,
        // then refine the sphere radius with the real surface radius in that direction. Converges in a few steps.
        const Ogre::Vector3 d = linePoint - this->planetCenter;
        const Ogre::Real b = d.dotProduct(up);
        const Ogre::Real dd = d.squaredLength();
        Ogre::Real radius = this->planetRadius;
        Ogre::Vector3 worldSurface = Ogre::Vector3::ZERO;
        bool found = false;

        for (int iteration = 0; iteration < 4; ++iteration)
        {
            const Ogre::Real discriminant = b * b - (dd - radius * radius);
            if (discriminant < 0.0f)
            {
                return false;
            }
            const Ogre::Real t = -b + std::sqrt(discriminant);
            const Ogre::Vector3 onSphere = linePoint + up * t;

            const Ogre::Vector3 dirLocal = inversePlanetOrientation * ((onSphere - this->planetCenter) / this->planetScale);
            Ogre::Vector3 localSurface;
            if (false == this->planetTerraComponent->sampleEditorSurfaceLocal(dirLocal, localSurface))
            {
                return false;
            }

            worldSurface = this->planetCenter + this->planetOrientation * (localSurface * this->planetScale);
            const Ogre::Real newRadius = localSurface.length() * averageScale;
            found = true;
            if (std::abs(newRadius - radius) < 0.01f)
            {
                break;
            }
            radius = newRadius;
        }

        if (false == found)
        {
            return false;
        }

        // Near the horizon the vertical line grazes the planet: buildings would stand at a steep angle to the frame, leave that area empty
        const Ogre::Vector3 radial = (worldSurface - this->planetCenter).normalisedCopy();
        if (radial.dotProduct(up) < 0.17f)
        {
            return false;
        }

        outWorldSurface = worldSurface;
        return true;
    }

    // =========================================================================
    // findRoadComponent / event handlers
    // =========================================================================

    void ProceduralCityComponent::clearPlanetOccupancy(void)
    {
        if (0ul == this->occupancyPlanetId || nullptr == this->gameObjectPtr)
        {
            this->occupancyPlanetId = 0ul;
            return;
        }

        GameObjectPtr planetGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->occupancyPlanetId);
        if (nullptr != planetGameObject)
        {
            auto planetCompPtr = NOWA::makeStrongPtr(planetGameObject->getComponent<PlanetTerraComponent>());
            if (nullptr != planetCompPtr)
            {
                planetCompPtr->clearCityOccupiedAreas(this->gameObjectPtr->getId());
            }
        }
        this->occupancyPlanetId = 0ul;
        this->occupancyRoadSegmentCount = -1;
    }

    void ProceduralCityComponent::updatePlanetOccupancy(void)
    {
        // A city that moved to another planet (or lost planet mode) leaves nothing behind on the old one
        const unsigned long planetId = nullptr != this->planetTerraComponent && nullptr != this->planetTerraComponent->getOwner() ? this->planetTerraComponent->getOwner()->getId() : 0ul;
        if (this->occupancyPlanetId != planetId)
        {
            this->clearPlanetOccupancy();
        }
        if (0ul == planetId || nullptr == this->gameObjectPtr)
        {
            return;
        }

        // World -> planet-local (the space of the PlanetTerraComponent queries): metres are divided by the planet scale
        const Ogre::Quaternion inversePlanetOrientation = this->planetOrientation.Inverse();
        const Ogre::Real averageScale = std::max(0.0001f, (std::abs(this->planetScale.x) + std::abs(this->planetScale.y) + std::abs(this->planetScale.z)) / 3.0f);
        auto toLocalDirection = [this, &inversePlanetOrientation](const Ogre::Vector3& worldPosition) -> Ogre::Vector3
        {
            return (inversePlanetOrientation * (worldPosition - this->planetCenter)).normalisedCopy();
        };

        std::vector<PlanetTerraComponent::OccupiedArea> areas;
        areas.reserve(this->storedBuildings.size() + 256u);

        // Every area also levels the planet terrain (planet-local metres)
        const bool flatten = this->flattenTerrainAttr->getBool();
        const Ogre::Real flattenFalloff = this->flattenFalloffAttr->getReal() / averageScale;

        // Buildings: footprint plus a small margin, so no tree grows right against a wall
        const Ogre::Real buildingMargin = 1.5f;
        for (const BuildingInstance& building : this->storedBuildings)
        {
            const Ogre::Vector3 worldPosition = this->cityOrigin + this->cityFrame * Ogre::Vector3(building.position.x, building.groundHeight, building.position.z);
            const Ogre::Vector3 worldAxis = this->cityFrame * (building.orientation * Ogre::Vector3::UNIT_X);

            PlanetTerraComponent::OccupiedArea area;
            area.centreDir = toLocalDirection(worldPosition);
            area.axisU = inversePlanetOrientation * worldAxis;
            area.halfU = (building.footprint.x * 0.5f + buildingMargin) / averageScale;
            area.halfV = (building.footprint.z * 0.5f + buildingMargin) / averageScale;
            area.flatten = flatten;
            area.flattenFalloff = flattenFalloff;
            areas.push_back(area);
        }

        // Planet layout: its own streets, junctions and plazas (already planet-local)
        for (const PlanetLayoutArea& layoutArea : this->planetLayoutAreas)
        {
            PlanetTerraComponent::OccupiedArea area;
            area.centreDir = layoutArea.centreDir;
            area.axisU = layoutArea.axisU;
            area.halfU = layoutArea.halfU;
            area.halfV = layoutArea.halfV;
            area.flatten = flatten;
            area.flattenFalloff = flattenFalloff;
            areas.push_back(area);
        }

        // Streets incl. sidewalks: rectangles of at most 16 m along every road segment (short pieces follow the curvature)
        int segmentCount = 0;
        ProceduralRoadComponent* roadComp = this->findRoadComponent();
        if (nullptr != roadComp)
        {
            segmentCount = roadComp->getSegmentCount();
            const Ogre::Real halfWidth = roadComp->getRoadWidth() * 0.5f + roadComp->getEdgeWidth() + 0.5f;
            const Ogre::Real maxPieceLength = 16.0f;

            std::vector<std::vector<Ogre::Vector3>> polylines;
            roadComp->getSegmentWorldPolylines(polylines);
            for (const std::vector<Ogre::Vector3>& polyline : polylines)
            {
                for (size_t i = 1; i < polyline.size(); ++i)
                {
                    const Ogre::Vector3 a = polyline[i - 1];
                    const Ogre::Vector3 b = polyline[i];
                    const Ogre::Real length = a.distance(b);
                    if (length < 0.01f)
                    {
                        continue;
                    }
                    const Ogre::Vector3 worldAxis = (b - a) / length;
                    const int pieces = std::max(1, static_cast<int>(std::ceil(length / maxPieceLength)));
                    const Ogre::Real pieceLength = length / static_cast<Ogre::Real>(pieces);
                    for (int p = 0; p < pieces; ++p)
                    {
                        const Ogre::Vector3 centre = a + worldAxis * (pieceLength * (static_cast<Ogre::Real>(p) + 0.5f));

                        PlanetTerraComponent::OccupiedArea area;
                        area.centreDir = toLocalDirection(centre);
                        area.axisU = inversePlanetOrientation * worldAxis;
                        // Half a road width longer at both ends: covers the junctions
                        area.halfU = (pieceLength * 0.5f + halfWidth * 0.5f) / averageScale;
                        area.halfV = halfWidth / averageScale;
                        area.flatten = flatten;
                        area.flattenFalloff = flattenFalloff;
                        areas.push_back(area);
                    }
                }
            }
        }

        this->planetTerraComponent->setCityOccupiedAreas(this->gameObjectPtr->getId(), areas);
        this->occupancyPlanetId = planetId;
        this->occupancyRoadSegmentCount = segmentCount;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralCityComponent] Registered " + Ogre::StringConverter::toString(areas.size()) + " occupied areas (" + Ogre::StringConverter::toString(this->storedBuildings.size()) +
                                                                               " buildings, " + Ogre::StringConverter::toString(segmentCount) + " road segments) at the planet for city '" + this->gameObjectPtr->getName() + "'.");
    }

    void ProceduralCityComponent::reportOrphanCityRoads(void) const
    {
        GameObjectController* controller = AppStateManager::getSingletonPtr()->getGameObjectController();
        if (nullptr == controller)
        {
            return;
        }

        std::set<unsigned long> usedRoadIds;
        for (const GameObjectPtr& cityGameObject : controller->getGameObjectsFromComponent(ProceduralCityComponent::getStaticClassName()))
        {
            if (nullptr == cityGameObject)
            {
                continue;
            }
            const auto cityCompPtr = NOWA::makeStrongPtr(cityGameObject->getComponent<ProceduralCityComponent>());
            if (nullptr != cityCompPtr)
            {
                usedRoadIds.insert(cityCompPtr->getRoadComponentId());
            }
        }

        for (const GameObjectPtr& roadGameObject : controller->getGameObjectsFromComponent(ProceduralRoadComponent::getStaticClassName()))
        {
            if (nullptr == roadGameObject || 0 != roadGameObject->getName().find("CityRoads_") || usedRoadIds.find(roadGameObject->getId()) != usedRoadIds.end())
            {
                continue;
            }
            const auto roadCompPtr = NOWA::makeStrongPtr(roadGameObject->getComponent<ProceduralRoadComponent>());
            const int segmentCount = nullptr != roadCompPtr ? roadCompPtr->getSegmentCount() : 0;
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] WARNING: '" + roadGameObject->getName() + "' (id=" + Ogre::StringConverter::toString(roadGameObject->getId()) +
                                                                                    ") is a CityRoads game object that no city uses (" + Ogre::StringConverter::toString(segmentCount) +
                                                                                    " segments). Its road mesh stays in the scene: delete this game object.");
        }
    }

    ProceduralRoadComponent* ProceduralCityComponent::findRoadComponent(void) const
    {
        if (0 == this->roadComponentId)
        {
            return nullptr;
        }
        GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->roadComponentId);
        if (!go)
        {
            return nullptr;
        }
        auto comp = NOWA::makeStrongPtr(go->getComponent<ProceduralRoadComponent>());
        return comp ? comp.get() : nullptr;
    }

    // Planet mode (gradientAlignment on): frame = radial basis at 'origin',
    // keeping only the node's heading (forward projected onto the tangent
    // plane).  Terrain mode: the node orientation passes through unchanged.
    // Deterministic: same (origin, nodeOrientation) -> same frame, on
    // generate AND on load — that is what keeps the .citydata cache valid.
    // ------------------------------------------------------------------------
    Ogre::Quaternion ProceduralCityComponent::deriveCityFrame(const Ogre::Vector3& origin, const Ogre::Quaternion& nodeOrientation) const
    {
        const Ogre::Vector3 fromCenter = origin - this->planetCenter;
        if (false == this->gradientAlignmentAttr->getBool() || fromCenter.squaredLength() <= 1.f)
        {
            return nodeOrientation;
        }

        // Radial axis from the real planet centre (updatePlanetInfo), (0,0,0) if no planet was found
        const Ogre::Vector3 radialUp = fromCenter.normalisedCopy();
        // Preserve the node's heading: project its forward axis onto the
        // tangent plane of the planet at the node position.
        const Ogre::Vector3 nodeForward = nodeOrientation * Ogre::Vector3::UNIT_Z;
        Ogre::Vector3 tangentForward = nodeForward - radialUp * nodeForward.dotProduct(radialUp);
        if (tangentForward.squaredLength() < 1e-6f)
        {
            // Node forward is parallel to the radial — pick any stable tangent.
            tangentForward = radialUp.perpendicular();
        }
        tangentForward.normalise();
        // Right-handed orthonormal basis: X = Y cross Z.
        Ogre::Vector3 tangentRight = radialUp.crossProduct(tangentForward);
        tangentRight.normalise();
        return Ogre::Quaternion(tangentRight, radialUp, tangentForward);
    }

    bool ProceduralCityComponent::isEditFocusOwner(void) const
    {
        if (true == this->editFocusOwner.empty())
        {
            return true;
        }
        return this->editFocusOwner == ProceduralCityComponent::getStaticClassName();
    }

    void ProceduralCityComponent::handleMeshModifyMode(NOWA::EventDataPtr eventData)
    {
        auto castEventData = boost::static_pointer_cast<EventDataEditorMode>(eventData);

        this->isEditorMeshModifyMode = (castEventData->getManipulationMode() == EditorManager::EDITOR_MESH_MODIFY_MODE);

        if (true == castEventData->hasEditFocusClaim() && castEventData->getGameObjectId() == this->gameObjectPtr->getId())
        {
            this->editFocusOwner = castEventData->getComponentClassName();
        }

        this->updateModificationState();
    }

    void ProceduralCityComponent::handleComponentManuallyDeleted(NOWA::EventDataPtr eventData)
    {
        auto data = boost::static_pointer_cast<EventDataDeleteComponent>(eventData);
        if (data->getGameObjectId() == this->gameObjectPtr->getId())
        {
            this->deleteCityDataFile();
        }
        // The deleted component may belong to a DIFFERENT
        // GameObject -- specifically, the CityRoads_N this city currently
        // references. This happens when ProceduralRoadComponent::
        // mergeOtherRoadIntoThis() absorbs and deletes a road GameObject
        // that happened to be this city's own road (e.g. the user manually
        // connected it to some other, unrelated road network). Without this
        // branch, roadComponentId keeps pointing at a GameObject that no
        // longer exists, and findRoadComponent() silently returns nullptr
        // forever after.
        else if (0ul != this->roadComponentId && data->getGameObjectId() == this->roadComponentId && ProceduralRoadComponent::getStaticClassName() == data->getComponentName())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Referenced CityRoads GO (id=" + Ogre::StringConverter::toString(this->roadComponentId) +
                                                                                    ") was deleted externally (e.g. merged into another road network) -- resetting roadComponentId to 0. "
                                                                                    "Press 'Generate Now' to create a fresh CityRoads_N for this city.");
            this->roadComponentId = 0ul;
            this->roadComponentIdAttr->setValue(Ogre::String("0"));
        }
    }

    // =========================================================================
    // Edit-mode event handlers (mirrors ProceduralRoadComponent pattern)
    // =========================================================================

    void ProceduralCityComponent::handleGameObjectSelected(NOWA::EventDataPtr eventData)
    {
        auto data = boost::static_pointer_cast<EventDataGameObjectSelected>(eventData);
        if (data->getGameObjectId() == this->gameObjectPtr->getId())
        {
            this->isSelected = data->getIsSelected();
        }
        else if (data->getIsSelected())
        {
            this->isSelected = false;
        }
        this->updateModificationState();
    }

    void ProceduralCityComponent::updateModificationState(void)
    {
        const bool shouldBeActive = this->isEditorMeshModifyMode && this->isSelected && this->isEditFocusOwner();

        // Only call addInputListener / removeInputListener when the state CHANGES.
        // Calling them every frame causes O(n) map operations in InputDeviceCore.
        if (shouldBeActive)
        {
            this->addInputListener();
        }
        else
        {
            this->removeInputListener();
            this->selectedBuildingIdx = -1;
            this->isTranslatingBuilding = false;
            this->updateSelectionOverlay();

            // This is the "once when the user explicitly
            // leaves Segment mode" moment the comment in
            // rebuildBatchesFromStoredBuildings always referred to. Every
            // X-delete / "T"-nudge while INSIDE Segment mode now skips
            // collision rebuild entirely (see createCityOnRenderThread's
            // skipCollisionRebuild parameter) -- so the physics hull can be
            // briefly stale relative to the visual mesh WHILE actively
            // editing. Leaving Segment mode brings it back in sync exactly
            // once, regardless of how many deletes/nudges happened in
            // between.
            // Planet layout has no unified mesh (tiles), its collision comes from the collision ring around the player
            if (nullptr != this->physicsArtifactComponent && true == this->buildingCollisionAttr->getBool() && false == this->isPlanetLayout())
            {
                this->physicsArtifactComponent->reCreateCollision();
            }
        }
    }

    void ProceduralCityComponent::addInputListener(void)
    {
        const Ogre::String name = ProceduralCityComponent::getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        if (auto* core = InputDeviceCore::getSingletonPtr())
        {
            core->addKeyListener(this, name);
            core->addMouseListener(this, name);
        }
    }

    void ProceduralCityComponent::removeInputListener(void)
    {
        const Ogre::String name = ProceduralCityComponent::getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        if (auto* core = InputDeviceCore::getSingletonPtr())
        {
            core->removeKeyListener(name);
            core->removeMouseListener(name);
        }
    }

    // =========================================================================
    // OIS::MouseListener
    // =========================================================================
    bool ProceduralCityComponent::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
    {
        if (id != OIS::MB_Left)
        {
            return true;
        }
        if (nullptr != NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget())
        {
            return true;
        }
        if (this->editModeAttr->getListSelectedValue() != "Segment")
        {
            return true;
        }

        const int idx = this->findBuildingAtScreenPos(evt.state.X.abs, evt.state.Y.abs);
        this->selectedBuildingIdx = idx;
        this->isTranslatingBuilding = false;
        this->updateSelectionOverlay();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[ProceduralCityComponent] Segment click: building " + (idx >= 0 ? Ogre::StringConverter::toString(idx) + " selected — press X to delete" : "not found (clicked empty space)"));
        return false;
    }

    bool ProceduralCityComponent::mouseReleased(const OIS::MouseEvent& /*evt*/, OIS::MouseButtonID /*id*/)
    {
        return true;
    }

    bool ProceduralCityComponent::mouseMoved(const OIS::MouseEvent& /*evt*/)
    {
        return true;
    }

    // =========================================================================
    // OIS::KeyListener
    // =========================================================================

    bool ProceduralCityComponent::keyPressed(const OIS::KeyEvent& evt)
    {
        if (this->editModeAttr->getListSelectedValue() != "Segment")
        {
            return true;
        }

        if (evt.key == OIS::KC_T && this->selectedBuildingIdx >= 0)
        {
            this->isTranslatingBuilding = !this->isTranslatingBuilding;
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Sink-adjust mode " + Ogre::String(this->isTranslatingBuilding ? "ON" : "OFF") + " for building " +
                                                                                    Ogre::StringConverter::toString(this->selectedBuildingIdx) + (this->isTranslatingBuilding ? " -- Up/Down arrows to nudge, T or Escape to exit." : ""));
            return false;
        }

        if (true == this->isTranslatingBuilding && this->selectedBuildingIdx >= 0 && static_cast<size_t>(this->selectedBuildingIdx) < this->storedBuildings.size())
        {
            if (evt.key == OIS::KC_ESCAPE)
            {
                this->isTranslatingBuilding = false;
                return false;
            }

            if (evt.key == OIS::KC_UP || evt.key == OIS::KC_DOWN)
            {
                BuildingInstance& b = this->storedBuildings[static_cast<size_t>(this->selectedBuildingIdx)];
                const Ogre::Real step = 0.1f;
                const Ogre::Real maxSink = b.footprint.y * 0.6f;
                b.extraSinkDepth = Ogre::Math::Clamp(b.extraSinkDepth + (evt.key == OIS::KC_UP ? step : -step), -0.5f, maxSink);

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[ProceduralCityComponent] Building " + Ogre::StringConverter::toString(this->selectedBuildingIdx) + " extraSinkDepth = " + Ogre::StringConverter::toString(b.extraSinkDepth));

                this->rebuildBatchesFromStoredBuildings();
                this->updateSelectionOverlay();
                return false;
            }
        }

        if (evt.key == OIS::KC_X && this->selectedBuildingIdx >= 0)
        {
            this->deleteSelectedBuilding();
            return false;
        }

        return true;
    }

    bool ProceduralCityComponent::keyReleased(const OIS::KeyEvent& /*evt*/)
    {
        return true;
    }

    // =========================================================================
    // findBuildingAtScreenPos
    // Cast a ray and return the index of the nearest building whose XZ footprint
    // it passes through.  We do a simple cylinder (circle in XZ) test per building
    // which is fast and accurate enough for interactive selection.
    // =========================================================================
    int ProceduralCityComponent::findBuildingAtScreenPos(int screenXabs, int screenYabs)
    {
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        if (nullptr == camera)
        {
            return -1;
        }

        Ogre::Real nx = 0.f, ny = 0.f;
        MathHelper::getInstance()->mouseToViewPort(screenXabs, screenYabs, nx, ny, Core::getSingletonPtr()->getOgreRenderWindow());

        const Ogre::Ray ray = camera->getCameraToViewportRay(nx, ny);
        const Ogre::Vector3& ro = ray.getOrigin();
        const Ogre::Vector3& rd = ray.getDirection();

        int bestIdx = -1;
        float bestDist = std::numeric_limits<float>::max();

        for (size_t i = 0; i < this->storedBuildings.size(); ++i)
        {
            const BuildingInstance& b = this->storedBuildings[i];

            // Stored positions/heights are LOCAL to the city
            // frame — transform to world before intersecting with the (world-space)
            // camera ray, otherwise Segment-mode picking selects thin air on a
            // placed node.
            const Ogre::Vector3 upAxis = true == this->isPlanetLayout() ? b.orientation * Ogre::Vector3::UNIT_Y : Ogre::Vector3::UNIT_Y;
            const Ogre::Vector3 centre = this->cityOrigin + this->cityFrame * (Ogre::Vector3(b.position.x, b.groundHeight, b.position.z) + upAxis * (b.footprint.y * 0.5f));

            // Selection radius = max(footprint half-width, half-depth) + small margin
            const float radius = std::max(b.footprint.x, b.footprint.z) * 0.6f + 1.0f;

            // Ray-sphere test (approximate — spheres are simpler than OBBs for mouse pick)
            const Ogre::Vector3 oc = ro - centre;
            const float a = rd.dotProduct(rd);
            const float b2 = 2.f * oc.dotProduct(rd);
            const float c = oc.dotProduct(oc) - radius * radius;
            const float discriminant = b2 * b2 - 4.f * a * c;
            if (discriminant < 0.f)
            {
                continue;
            }

            const float dist = (-b2 - std::sqrt(discriminant)) / (2.f * a);
            if (dist < 0.01f || dist > bestDist)
            {
                continue;
            }
            bestDist = dist;
            bestIdx = static_cast<int>(i);
        }
        return bestIdx;
    }

    // =========================================================================
    // deleteSelectedBuilding — push undo snapshot, erase, rebuild batches
    // =========================================================================
    void ProceduralCityComponent::deleteSelectedBuilding(void)
    {
        if (this->selectedBuildingIdx < 0 || static_cast<size_t>(this->selectedBuildingIdx) >= this->storedBuildings.size())
        {
            return;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] Deleted building " + Ogre::StringConverter::toString(this->selectedBuildingIdx) +
                                                                                " (pos=" + Ogre::StringConverter::toString(this->storedBuildings[static_cast<size_t>(this->selectedBuildingIdx)].position) + "). Ctrl+Z to undo.");

        this->storedBuildings.erase(this->storedBuildings.begin() + this->selectedBuildingIdx);
        this->selectedBuildingIdx = -1;
        this->isTranslatingBuilding = false;
        this->updateSelectionOverlay();
        this->rebuildBatchesFromStoredBuildings();
    }

    void ProceduralCityComponent::rebuildBatchesFromStoredBuildings(void)
    {
        this->updatePlanetInfo();

        std::vector<CityBatch> batches(TOTAL_CITY_BATCHES);
        for (unsigned int s = 0; s < TOTAL_CITY_BATCHES; ++s)
        {
            batches[s].materialSlot = s;
        }

        if (true == this->isPlanetLayout())
        {
            // Planet layout: store the instances, then only the tiles whose buildings changed are built again (the others stay visible)
            for (const auto& building : this->storedBuildings)
            {
                const unsigned int vi = building.variantSeed % NUM_BUILDING_VARIANTS;
                batches[vi * SLOTS_PER_VARIANT].instances.push_back(building);
            }
            this->saveCityDataToFile(batches);
            this->ensurePlanetInfrastructure();
            this->buildPlanetTiles(true);
            this->updatePlanetOccupancy();
            return;
        }

        const Ogre::Vector3& localOrigin = this->cityOrigin;

        for (const auto& building : this->storedBuildings)
        {
            if (building.archetypeIdx >= this->districts.size())
            {
                continue;
            }
            const CityDistrict& district = this->districts[building.archetypeIdx];
            const unsigned int vi = building.variantSeed % NUM_BUILDING_VARIANTS;
            const unsigned int base = vi * SLOTS_PER_VARIANT;
            this->generateBuildingGeometry(building, district, localOrigin, batches[base + 0].rawVertices, batches[base + 0].rawIndices, batches[base + 0].numVertices, batches[base + 1].rawVertices, batches[base + 1].rawIndices,
                batches[base + 1].numVertices, batches[base + 2].rawVertices, batches[base + 2].rawIndices, batches[base + 2].numVertices, batches[base + 3].rawVertices, batches[base + 3].rawIndices, batches[base + 3].numVertices,
                batches[base + 4].rawVertices, batches[base + 4].rawIndices, batches[base + 4].numVertices, batches[base + 5].rawVertices, batches[base + 5].rawIndices, batches[base + 5].numVertices);

            // Persist the surviving building into its batch's
            // instance list — this is the exact list saveCityDataToFile()
            // serializes. Without this line every batch always had ZERO
            // instances here regardless of what storedBuildings contained.
            batches[base + 0].instances.push_back(building);
        }

        // Write the deletion (or sink-depth nudge) to the .citydata cache
        // file BEFORE the batches are moved into the render-thread lambda.
        // saveCityDataToFile takes a const std::vector<CityBatch>&, so this
        // is safe to call here — the render thread still gets its own moved
        // copy right after. Without this call, deleteSelectedBuilding() never
        // touched the cache at all: the file on disk still described the
        // pre-deletion city, and the next scene load would silently restore
        // every "deleted" building.
        this->saveCityDataToFile(batches);

        // Merge both render-thread operations into a SINGLE enqueueAndWait.
        // Previously: two sequential enqueueAndWait calls -- the logic thread
        // blocked twice, doubling the stall time.
        // Now: one round-trip to the render thread does destroy + create atomically.
        //
        // Also: skip reCreateCollision during interactive editing. Newton
        // TreeCollision rebuild on a large merged mesh takes 1-5 seconds and
        // is only needed for gameplay, not for the editor Segment delete workflow.
        // Collision is rebuilt once when the user explicitly leaves Segment mode.
        // "true" actually wires up the skip described in the
        // comment above -- previously createCityOnRenderThread had no
        // parameter to honor it and always rebuilt collision anyway.
        GraphicsModule::getInstance()->enqueueAndWait(
            [this, batches = std::move(batches)]() mutable
            {
                this->destroyCityOnRenderThread();
                this->createCityOnRenderThread(std::move(batches), true);
            },
            "ProceduralCityComponent::RebuildFromStoredBuildings");

        this->updatePlanetOccupancy();
    }

    // =========================================================================
    // setDistrictCount
    // =========================================================================

    void ProceduralCityComponent::setDistrictCount(unsigned int count)
    {
        this->districtCountAttr->setValue(count);
        const size_t old = this->districts.size();
        this->districts.resize(count);

        this->districtNameAttrs.resize(count, nullptr);
        this->districtTypeAttrs.resize(count, nullptr);
        this->districtMinHeightAttrs.resize(count, nullptr);
        this->districtMaxHeightAttrs.resize(count, nullptr);
        this->districtMinFootprintAttrs.resize(count, nullptr);
        this->districtMaxFootprintAttrs.resize(count, nullptr);
        this->districtDensityAttrs.resize(count, nullptr);
        this->districtFaceDbAttrs.resize(count), this->districtRoofDbAttrs.resize(count);
        this->districtWindowDbAttrs.resize(count);
        this->districtTrimDbAttrs.resize(count);

        struct TD
        {
            Ogre::Real minH, maxH, minFP, maxFP;
        };
        static const TD td[] = {
            {4.f, 9.f, 6.f, 12.f},    // Residential_Low
            {8.f, 18.f, 8.f, 16.f},   // Residential_Mid
            {6.f, 15.f, 10.f, 20.f},  // Commercial
            {20.f, 60.f, 12.f, 24.f}, // Tower
            {5.f, 12.f, 15.f, 30.f},  // Industrial
            {4.f, 15.f, 8.f, 18.f}    // Mixed
        };
        static const char* typeNames[] = {"Residential_Low", "Residential_Mid", "Commercial", "Tower", "Industrial", "Mixed"};

        // Real datablock names from user's asset collection
        // Defaults: use full HLMS datablock names from the user's asset collection.
        // 6 face variants map to the 4 roofDatablocks[] slots — each building gets
        // the wall for its variant group (variantSeed % 4).
        static const char* faceDef[6] = {"/dural/structures/moraf_stone_wall/texture", "/dural/structures/rezpa_wall/texture", "/dural/structures/ossyja_wall_cobblestone/texture", "/dural/structures/moraf_timber_wall/texture",
            "/dural/structures/ossyja_inner_walls/texture", "/dural/structures/rezpa_inner_walls/texture"};

        static const char* roofDef[3] = {
            "city_roof_01",                                // from generated PNG
            "/dural/structures/moraf_roof_bottom/texture", // real asset
            "M_rooftiles_01"                               // real asset
        };

        static const char* winDef[4] = {"city_window_01", "city_window_02", "city_window_03", "city_window_04"};
        static const char* trimDef[2] = {"/dural/structures/ossyja_inner_walls/texture", "/dural/structures/rezpa_inner_walls/texture"};

        for (size_t i = old; i < count; ++i)
        {
            Ogre::String idx = Ogre::StringConverter::toString(i);
            const TD& t = td[i % 6];

            this->districts[i].minHeight = t.minH;
            this->districts[i].maxHeight = t.maxH;
            this->districts[i].minFootprint.x = this->districts[i].minFootprint.y = t.minFP;
            this->districts[i].maxFootprint.x = this->districts[i].maxFootprint.y = t.maxFP;
            this->districts[i].type = typeNames[i % 6];
            this->districts[i].name = Ogre::String("District_") + idx;

            auto mkS = [&](Variant*& ptr, const Ogre::String& name, const Ogre::String& val, const Ogre::String& desc = "")
            {
                if (nullptr == ptr)
                {
                    ptr = new Variant(name, val, this->attributes);
                    if (!desc.empty())
                    {
                        ptr->setDescription(desc);
                    }
                }
            };
            auto mkR = [&](Variant*& ptr, const Ogre::String& name, Ogre::Real val, Ogre::Real lo, Ogre::Real hi, const Ogre::String& desc = "")
            {
                if (nullptr == ptr)
                {
                    ptr = new Variant(name, val, this->attributes);
                    ptr->setConstraints(lo, hi);
                    if (!desc.empty())
                    {
                        ptr->setDescription(desc);
                    }
                }
            };
            auto mkV2 = [&](Variant*& ptr, const Ogre::String& name, const Ogre::Vector2& val)
            {
                if (nullptr == ptr)
                {
                    ptr = new Variant(name, val, this->attributes);
                }
            };

            mkS(this->districtNameAttrs[i], AttrDistrictName() + idx, this->districts[i].name, "Display name for district.");
            mkS(this->districtTypeAttrs[i], AttrDistrictType() + idx, Ogre::String(this->districts[i].type), "Residential_Low / Residential_Mid / Commercial / Tower / Industrial / Mixed");
            mkR(this->districtMinHeightAttrs[i], AttrDistrictMinHeight() + idx, t.minH, 1.f, 200.f, "Min building height (m).");
            mkR(this->districtMaxHeightAttrs[i], AttrDistrictMaxHeight() + idx, t.maxH, 1.f, 200.f, "Max building height (m). AAA variance: random per building.");
            mkV2(this->districtMinFootprintAttrs[i], AttrDistrictMinFootprint() + idx, Ogre::Vector2(t.minFP, t.minFP));
            mkV2(this->districtMaxFootprintAttrs[i], AttrDistrictMaxFootprint() + idx, Ogre::Vector2(t.maxFP, t.maxFP));
            mkR(this->districtDensityAttrs[i], AttrDistrictDensity() + idx, 0.85f, 0.f, 1.f, "Lot occupancy [0..1].");

            std::array<int, 6> faceIndices = {0, 1, 2, 3, 4, 5};
            std::shuffle(faceIndices.begin(), faceIndices.end(), std::mt19937(std::random_device{}()));

            for (unsigned int v = 0; v < 6u; ++v)
            {
                if (nullptr == this->districtFaceDbAttrs[i][v])
                {
                    Ogre::String key = AttrDistrictFaceDatablock() + idx + "_" + Ogre::StringConverter::toString(v);

                    const char* datablock = faceDef[faceIndices[v]];

                    this->districtFaceDbAttrs[i][v] = new Variant(key, Ogre::String(datablock), this->attributes);
                    this->districtFaceDbAttrs[i][v]->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");
                    this->districtFaceDbAttrs[i][v]->setDescription("Building facade material variant " + Ogre::StringConverter::toString(v) + ".");
                    this->districts[i].faceDatablocks[v] = datablock;
                }
            }

            for (unsigned int v = 0; v < 3u; ++v)
            {
                if (nullptr == this->districtRoofDbAttrs[i][v])
                {
                    Ogre::String key = AttrDistrictRoofDatablock() + idx + "_" + Ogre::StringConverter::toString(v);
                    this->districtRoofDbAttrs[i][v] = new Variant(key, Ogre::String(roofDef[v]), this->attributes);
                    this->districtRoofDbAttrs[i][v]->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");
                    this->districtRoofDbAttrs[i][v]->setDescription("Roof material variant " + Ogre::StringConverter::toString(v) + ".");

                    this->districts[i].roofDatablocks[v] = roofDef[v];
                }
            }
            for (unsigned int v = 0; v < 4u; ++v)
            {
                if (nullptr == this->districtWindowDbAttrs[i][v])
                {
                    Ogre::String key = AttrDistrictWindowDatablock() + idx + "_" + Ogre::StringConverter::toString(v);
                    this->districtWindowDbAttrs[i][v] = new Variant(key, Ogre::String(winDef[v]), this->attributes);
                    this->districtWindowDbAttrs[i][v]->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");
                    this->districtWindowDbAttrs[i][v]->setDescription("Window material variant " + Ogre::StringConverter::toString(v) + ".");
                    this->districts[i].windowDatablocks[v] = winDef[v];
                }
            }
            for (unsigned int v = 0; v < 2u; ++v)
            {
                if (nullptr == this->districtTrimDbAttrs[i][v])
                {
                    Ogre::String key = AttrDistrictTrimDatablock() + idx + "_" + Ogre::StringConverter::toString(v);
                    this->districtTrimDbAttrs[i][v] = new Variant(key, Ogre::String(trimDef[v]), this->attributes);
                    this->districtTrimDbAttrs[i][v]->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");
                    this->districtTrimDbAttrs[i][v]->setDescription("Building face material variant " + Ogre::StringConverter::toString(v) + ". Used for lower building facade elements.");
                    this->districts[i].trimDatablocks[v] = trimDef[v];

                    if (v == 1)
                    {
                        this->districtTrimDbAttrs[i][v]->addUserData(GameObject::AttrActionSeparator());
                    }
                }
            }
        }
    }

    // =========================================================================
    // Setters / getters
    // =========================================================================

    void ProceduralCityComponent::setCityBounds(const Ogre::Vector4& v)
    {
        this->cityBoundsAttr->setValue(v);
    }
    Ogre::Vector4 ProceduralCityComponent::getCityBounds(void) const
    {
        return this->cityBoundsAttr->getVector4();
    }
    void ProceduralCityComponent::setMasterSeed(unsigned int v)
    {
        this->masterSeedAttr->setValue(v);
    }
    unsigned int ProceduralCityComponent::getMasterSeed(void) const
    {
        return this->masterSeedAttr->getUInt();
    }
    void ProceduralCityComponent::setBlockSize(Ogre::Real v)
    {
        this->blockSizeAttr->setValue(Ogre::Math::Clamp(v, 10.f, 200.f));
    }
    Ogre::Real ProceduralCityComponent::getBlockSize(void) const
    {
        return this->blockSizeAttr->getReal();
    }
    void ProceduralCityComponent::setRoadWidth(Ogre::Real v)
    {
        this->roadWidthAttr->setValue(Ogre::Math::Clamp(v, 2.f, 20.f));
    }
    Ogre::Real ProceduralCityComponent::getRoadWidth(void) const
    {
        return this->roadWidthAttr->getReal();
    }
    void ProceduralCityComponent::setSidewalkWidth(Ogre::Real v)
    {
        this->sidewalkWidthAttr->setValue(Ogre::Math::Clamp(v, 0.f, 10.f));
    }
    Ogre::Real ProceduralCityComponent::getSidewalkWidth(void) const
    {
        return this->sidewalkWidthAttr->getReal();
    }
    void ProceduralCityComponent::setCurbHeight(Ogre::Real v)
    {
        this->curbHeightAttr->setValue(Ogre::Math::Clamp(v, 0.f, 1.f));
    }
    Ogre::Real ProceduralCityComponent::getCurbHeight(void) const
    {
        return this->curbHeightAttr->getReal();
    }
    void ProceduralCityComponent::setGenerateRoads(bool v)
    {
        this->generateRoadsAttr->setValue(v);
    }
    bool ProceduralCityComponent::getGenerateRoads(void) const
    {
        return this->generateRoadsAttr->getBool();
    }
    void ProceduralCityComponent::setCoverageAngle(Ogre::Real coverageAngle)
    {
        this->coverageAngleAttr->setValue(Ogre::Math::Clamp(coverageAngle, 0.0f, 180.0f));
    }
    Ogre::Real ProceduralCityComponent::getCoverageAngle(void) const
    {
        return this->coverageAngleAttr->getReal();
    }
    void ProceduralCityComponent::setBuildLayerMask(const Ogre::Vector4& buildLayerMask)
    {
        this->buildLayerMaskAttr->setValue(buildLayerMask);
    }
    Ogre::Vector4 ProceduralCityComponent::getBuildLayerMask(void) const
    {
        return this->buildLayerMaskAttr->getVector4();
    }
    void ProceduralCityComponent::setMaxBuildSlope(Ogre::Real maxBuildSlope)
    {
        this->maxBuildSlopeAttr->setValue(Ogre::Math::Clamp(maxBuildSlope, 0.0f, 90.0f));
    }
    Ogre::Real ProceduralCityComponent::getMaxBuildSlope(void) const
    {
        return this->maxBuildSlopeAttr->getReal();
    }
    void ProceduralCityComponent::setMaxRoadSlope(Ogre::Real maxRoadSlope)
    {
        this->maxRoadSlopeAttr->setValue(Ogre::Math::Clamp(maxRoadSlope, 0.0f, 90.0f));
    }
    Ogre::Real ProceduralCityComponent::getMaxRoadSlope(void) const
    {
        return this->maxRoadSlopeAttr->getReal();
    }
    void ProceduralCityComponent::setAvoidWater(bool avoidWater)
    {
        this->avoidWaterAttr->setValue(avoidWater);
    }
    bool ProceduralCityComponent::getAvoidWater(void) const
    {
        return this->avoidWaterAttr->getBool();
    }
    void ProceduralCityComponent::setTileSize(Ogre::Real tileSize)
    {
        this->tileSizeAttr->setValue(Ogre::Math::Clamp(tileSize, 16.0f, 2048.0f));
    }
    Ogre::Real ProceduralCityComponent::getTileSize(void) const
    {
        return this->tileSizeAttr->getReal();
    }
    void ProceduralCityComponent::setLod0Distance(Ogre::Real lod0Distance)
    {
        this->lod0DistanceAttr->setValue(std::max(0.0f, lod0Distance));
    }
    Ogre::Real ProceduralCityComponent::getLod0Distance(void) const
    {
        return this->lod0DistanceAttr->getReal();
    }
    void ProceduralCityComponent::setLod1Distance(Ogre::Real lod1Distance)
    {
        this->lod1DistanceAttr->setValue(std::max(0.0f, lod1Distance));
    }
    Ogre::Real ProceduralCityComponent::getLod1Distance(void) const
    {
        return this->lod1DistanceAttr->getReal();
    }
    void ProceduralCityComponent::setTilesPerFrame(unsigned int tilesPerFrame)
    {
        this->tilesPerFrameAttr->setValue(std::max(1u, std::min(64u, tilesPerFrame)));
    }
    unsigned int ProceduralCityComponent::getTilesPerFrame(void) const
    {
        return this->tilesPerFrameAttr->getUInt();
    }
    void ProceduralCityComponent::setMaxVisibleDistance(Ogre::Real maxVisibleDistance)
    {
        this->maxVisibleDistanceAttr->setValue(std::max(0.0f, maxVisibleDistance));
    }
    Ogre::Real ProceduralCityComponent::getMaxVisibleDistance(void) const
    {
        return this->maxVisibleDistanceAttr->getReal();
    }
    void ProceduralCityComponent::setRoadStyle(const Ogre::String& roadStyle)
    {
        this->roadStyleAttr->setListSelectedValue(roadStyle);
    }
    Ogre::String ProceduralCityComponent::getRoadStyle(void) const
    {
        return this->roadStyleAttr->getListSelectedValue();
    }
    void ProceduralCityComponent::setFlattenTerrain(bool flattenTerrain)
    {
        this->flattenTerrainAttr->setValue(flattenTerrain);
        // Registered areas carry the flatten flag: publish them again, the planet rebuilds its terrain
        if (0ul != this->occupancyPlanetId && nullptr != this->planetTerraComponent)
        {
            this->updatePlanetOccupancy();
        }
    }
    bool ProceduralCityComponent::getFlattenTerrain(void) const
    {
        return this->flattenTerrainAttr->getBool();
    }
    void ProceduralCityComponent::setFlattenFalloff(Ogre::Real flattenFalloff)
    {
        this->flattenFalloffAttr->setValue(Ogre::Math::Clamp(flattenFalloff, 0.0f, 200.0f));
        if (0ul != this->occupancyPlanetId && nullptr != this->planetTerraComponent)
        {
            this->updatePlanetOccupancy();
        }
    }
    Ogre::Real ProceduralCityComponent::getFlattenFalloff(void) const
    {
        return this->flattenFalloffAttr->getReal();
    }
    void ProceduralCityComponent::setCollisionDistance(Ogre::Real collisionDistance)
    {
        this->collisionDistanceAttr->setValue(Ogre::Math::Clamp(collisionDistance, 0.0f, 2000.0f));
    }
    Ogre::Real ProceduralCityComponent::getCollisionDistance(void) const
    {
        return this->collisionDistanceAttr->getReal();
    }
    void ProceduralCityComponent::setRoadDatablock(const Ogre::String& v)
    {
        this->roadDatablockAttr->setValue(v);
    }
    Ogre::String ProceduralCityComponent::getRoadDatablock(void) const
    {
        return this->roadDatablockAttr->getString();
    }
    void ProceduralCityComponent::setCurbDatablock(const Ogre::String& v)
    {
        this->curbDatablockAttr->setValue(v);
    }
    Ogre::String ProceduralCityComponent::getCurbDatablock(void) const
    {
        return this->curbDatablockAttr->getString();
    }

    void ProceduralCityComponent::setDoorDatablock(const Ogre::String& v)
    {
        this->doorDatablockAttr->setValue(v);
    }
    Ogre::String ProceduralCityComponent::getDoorDatablock(void) const
    {
        return this->doorDatablockAttr->getString();
    }

    void ProceduralCityComponent::setGarageDatablock(const Ogre::String& v)
    {
        this->garageDatablockAttr->setValue(v);
    }
    Ogre::String ProceduralCityComponent::getGarageDatablock(void) const
    {
        return this->garageDatablockAttr->getString();
    }

    void ProceduralCityComponent::setRoadComponentId(unsigned long id)
    {
        this->roadComponentId = id;
        this->roadComponentIdAttr->setValue(Ogre::StringConverter::toString(id));
    }
    unsigned long ProceduralCityComponent::getRoadComponentId(void) const
    {
        return this->roadComponentId;
    }

    void ProceduralCityComponent::setRoadConnectionAtStart(bool v)
    {
        this->roadConnectionAtStart = v;
        this->roadConnectionAtStartAttr->setValue(v);
    }
    bool ProceduralCityComponent::getRoadConnectionAtStart(void) const
    {
        return this->roadConnectionAtStart;
    }

    unsigned int ProceduralCityComponent::getDistrictCount(void) const
    {
        return this->districtCountAttr->getUInt();
    }

    void ProceduralCityComponent::setDistrictName(unsigned int i, const Ogre::String& v)
    {
        if (i < this->districts.size())
        {
            this->districts[i].name = v;
            if (this->districtNameAttrs[i])
            {
                this->districtNameAttrs[i]->setValue(v);
            }
        }
    }
    Ogre::String ProceduralCityComponent::getDistrictName(unsigned int i) const
    {
        return (i < this->districts.size()) ? this->districts[i].name : "";
    }

    void ProceduralCityComponent::setDistrictType(unsigned int i, const Ogre::String& v)
    {
        if (i < this->districts.size())
        {
            this->districts[i].type = v;
            if (this->districtTypeAttrs[i])
            {
                this->districtTypeAttrs[i]->setValue(v);
            }
        }
    }
    Ogre::String ProceduralCityComponent::getDistrictType(unsigned int i) const
    {
        return (i < this->districts.size()) ? this->districts[i].type : "";
    }

    void ProceduralCityComponent::setDistrictMinHeight(unsigned int i, Ogre::Real v)
    {
        if (i < this->districts.size())
        {
            this->districts[i].minHeight = v;
            if (this->districtMinHeightAttrs[i])
            {
                this->districtMinHeightAttrs[i]->setValue(v);
            }
        }
    }
    Ogre::Real ProceduralCityComponent::getDistrictMinHeight(unsigned int i) const
    {
        return (i < this->districts.size()) ? this->districts[i].minHeight : 4.f;
    }

    void ProceduralCityComponent::setDistrictMaxHeight(unsigned int i, Ogre::Real v)
    {
        if (i < this->districts.size())
        {
            this->districts[i].maxHeight = v;
            if (this->districtMaxHeightAttrs[i])
            {
                this->districtMaxHeightAttrs[i]->setValue(v);
            }
        }
    }
    Ogre::Real ProceduralCityComponent::getDistrictMaxHeight(unsigned int i) const
    {
        return (i < this->districts.size()) ? this->districts[i].maxHeight : 9.f;
    }

    void ProceduralCityComponent::setDistrictMinFootprint(unsigned int i, const Ogre::Vector2& v)
    {
        if (i < this->districts.size())
        {
            this->districts[i].minFootprint = v;
            if (this->districtMinFootprintAttrs[i])
            {
                this->districtMinFootprintAttrs[i]->setValue(v);
            }
        }
    }
    Ogre::Vector2 ProceduralCityComponent::getDistrictMinFootprint(unsigned int i) const
    {
        return (i < this->districts.size()) ? this->districts[i].minFootprint : Ogre::Vector2(6.f, 6.f);
    }

    void ProceduralCityComponent::setDistrictMaxFootprint(unsigned int i, const Ogre::Vector2& v)
    {
        if (i < this->districts.size())
        {
            this->districts[i].maxFootprint = v;
            if (this->districtMaxFootprintAttrs[i])
            {
                this->districtMaxFootprintAttrs[i]->setValue(v);
            }
        }
    }
    Ogre::Vector2 ProceduralCityComponent::getDistrictMaxFootprint(unsigned int i) const
    {
        return (i < this->districts.size()) ? this->districts[i].maxFootprint : Ogre::Vector2(12.f, 12.f);
    }

    void ProceduralCityComponent::setDistrictDensity(unsigned int i, Ogre::Real v)
    {
        if (i < this->districts.size())
        {
            this->districts[i].density = Ogre::Math::Clamp(v, 0.f, 1.f);
            if (this->districtDensityAttrs[i])
            {
                this->districtDensityAttrs[i]->setValue(this->districts[i].density);
            }
        }
    }
    Ogre::Real ProceduralCityComponent::getDistrictDensity(unsigned int i) const
    {
        return (i < this->districts.size()) ? this->districts[i].density : 0.85f;
    }

    void ProceduralCityComponent::setDistrictFaceDatablock(unsigned int districtIdx, unsigned int variantIdx, const Ogre::String& name)
    {
        if (districtIdx < this->districts.size() && variantIdx < 6u)
        {
            this->districts[districtIdx].faceDatablocks[variantIdx] = name;
            if (this->districtFaceDbAttrs[districtIdx][variantIdx])
            {
                this->districtFaceDbAttrs[districtIdx][variantIdx]->setValue(name);
            }
        }
    }

    Ogre::String ProceduralCityComponent::getDistrictFaceDatablock(unsigned int districtIdx, unsigned int variantIdx) const
    {
        return (districtIdx < this->districts.size() && variantIdx < 6u) ? this->districts[districtIdx].faceDatablocks[variantIdx] : "";
    }

    void ProceduralCityComponent::setDistrictRoofDatablock(unsigned int di, unsigned int v, const Ogre::String& name)
    {
        if (di < this->districts.size() && v < 3u)
        {
            this->districts[di].roofDatablocks[v] = name;
            if (this->districtRoofDbAttrs[di][v])
            {
                this->districtRoofDbAttrs[di][v]->setValue(name);
            }
        }
    }
    Ogre::String ProceduralCityComponent::getDistrictRoofDatablock(unsigned int di, unsigned int v) const
    {
        return (di < this->districts.size() && v < 3u) ? this->districts[di].roofDatablocks[v] : "";
    }

    void ProceduralCityComponent::setDistrictWindowDatablock(unsigned int di, unsigned int v, const Ogre::String& name)
    {
        if (di < this->districts.size() && v < 4u)
        {
            this->districts[di].windowDatablocks[v] = name;
            if (this->districtWindowDbAttrs[di][v])
            {
                this->districtWindowDbAttrs[di][v]->setValue(name);
            }
        }
    }
    Ogre::String ProceduralCityComponent::getDistrictWindowDatablock(unsigned int di, unsigned int v) const
    {
        return (di < this->districts.size() && v < 4u) ? this->districts[di].windowDatablocks[v] : "";
    }

    void ProceduralCityComponent::setDistrictTrimDatablock(unsigned int di, unsigned int v, const Ogre::String& name)
    {
        if (di < this->districts.size() && v < 2u)
        {
            this->districts[di].trimDatablocks[v] = name;
            if (this->districtTrimDbAttrs[di][v])
            {
                this->districtTrimDbAttrs[di][v]->setValue(name);
            }
        }
    }
    Ogre::String ProceduralCityComponent::getDistrictTrimDatablock(unsigned int di, unsigned int v) const
    {
        return (di < this->districts.size() && v < 2u) ? this->districts[di].trimDatablocks[v] : "";
    }

    // =========================================================================
    // Selection overlay — wireframe box around the selected building
    // =========================================================================

    void ProceduralCityComponent::createSelectionOverlay(void)
    {
        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                this->selOverlayNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();
                this->selOverlayObject = this->gameObjectPtr->getSceneManager()->createManualObject();
                this->selOverlayObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                this->selOverlayObject->setName("CitySelOverlay_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()));
                this->selOverlayObject->setQueryFlags(0u);
                this->selOverlayObject->setCastShadows(false);
                this->selOverlayNode->attachObject(this->selOverlayObject);
                this->selOverlayNode->setVisible(false);
            },
            "ProceduralCityComponent::createSelectionOverlay");
    }

    void ProceduralCityComponent::destroySelectionOverlay(void)
    {
        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                if (nullptr == this->selOverlayNode)
                {
                    return;
                }
                this->selOverlayNode->detachAllObjects();
                if (this->selOverlayObject)
                {
                    this->gameObjectPtr->getSceneManager()->destroyManualObject(this->selOverlayObject);
                    this->selOverlayObject = nullptr;
                }
                this->selOverlayNode->getParentSceneNode()->removeAndDestroyChild(this->selOverlayNode);
                this->selOverlayNode = nullptr;
            },
            "ProceduralCityComponent::destroySelectionOverlay");
    }

    void ProceduralCityComponent::updateSelectionOverlay(void)
    {
        if (nullptr == this->selOverlayObject || nullptr == this->selOverlayNode)
        {
            return;
        }
        if (AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            return;
        }

        // Collect lines for the selected building's wireframe box
        // Each line = two 3D positions + one colour.  Format mirrors PRC's overlay.
        struct OverlayVert
        {
            Ogre::Vector3 pos;
            Ogre::ColourValue col;
        };
        std::vector<OverlayVert> lines;

        if (this->selectedBuildingIdx >= 0 && static_cast<size_t>(this->selectedBuildingIdx) < this->storedBuildings.size())
        {
            const BuildingInstance& b = this->storedBuildings[static_cast<size_t>(this->selectedBuildingIdx)];

            const Ogre::Real hw = b.footprint.x * 0.5f;
            const Ogre::Real hd = b.footprint.z * 0.5f;
            const Ogre::Real ht = b.footprint.y;
            // Match generateBuildingGeometry's actual
            // base.y exactly (CITY_SINK_DEPTH + the per-building
            // extraSinkDepth), so the selection wireframe visually tracks
            // every "T"-mode nudge instead of floating at the un-adjusted
            // groundHeight.
            const Ogre::Real y0 = b.groundHeight - CITY_SINK_DEPTH - b.extraSinkDepth;
            const Ogre::Real y1 = y0 + ht;

            // Build oriented corners in local space then rotate by orientation
            const Ogre::Vector3 cx = b.orientation * Ogre::Vector3(hw, 0.f, 0.f);
            const Ogre::Vector3 cz = b.orientation * Ogre::Vector3(0.f, 0.f, hd);
            // Planet layout: the building stands along its own up axis (any side of the planet), otherwise along the city Y axis
            const Ogre::Vector3 upAxis = true == this->isPlanetLayout() ? b.orientation * Ogre::Vector3::UNIT_Y : Ogre::Vector3::UNIT_Y;
            const Ogre::Vector3 ctr = Ogre::Vector3(b.position.x, b.groundHeight, b.position.z) + upAxis * (y0 - b.groundHeight);

            // 4 bottom corners, 4 top corners
            const Ogre::Vector3 b0 = ctr - cx - cz;
            const Ogre::Vector3 b1 = ctr + cx - cz;
            const Ogre::Vector3 b2 = ctr + cx + cz;
            const Ogre::Vector3 b3 = ctr - cx + cz;
            const Ogre::Vector3 t0 = b0 + upAxis * ht;
            const Ogre::Vector3 t1 = b1 + upAxis * ht;
            const Ogre::Vector3 t2 = b2 + upAxis * ht;
            const Ogre::Vector3 t3 = b3 + upAxis * ht;

            const Ogre::ColourValue col(1.f, 0.85f, 0.f, 1.f); // yellow selection
            // Corners above are LOCAL to the city frame —
            // the overlay ManualObject lives on a world-space node, so transform
            // every point on its way into the line buffer.
            auto toWorld = [this](const Ogre::Vector3& localP)
            {
                return this->cityOrigin + this->cityFrame * localP;
            };
            auto addLine = [&](const Ogre::Vector3& a, const Ogre::Vector3& bv)
            {
                lines.push_back({toWorld(a), col});
                lines.push_back({toWorld(bv), col});
            };
            // Bottom quad
            addLine(b0, b1);
            addLine(b1, b2);
            addLine(b2, b3);
            addLine(b3, b0);
            // Top quad
            addLine(t0, t1);
            addLine(t1, t2);
            addLine(t2, t3);
            addLine(t3, t0);
            // Vertical edges
            addLine(b0, t0);
            addLine(b1, t1);
            addLine(b2, t2);
            addLine(b3, t3);
        }

        GraphicsModule::getInstance()->enqueue(
            [this, lines = std::move(lines)]()
            {
                if (nullptr == this->selOverlayObject)
                {
                    return;
                }
                this->selOverlayObject->clear();
                if (lines.empty())
                {
                    if (this->selOverlayNode)
                    {
                        this->selOverlayNode->setVisible(false);
                    }
                    return;
                }
                try
                {
                    this->selOverlayObject->begin("WhiteNoLightingBackground", Ogre::OT_LINE_LIST);
                    Ogre::uint32 idx2 = 0u;
                    for (const auto& v : lines)
                    {
                        this->selOverlayObject->position(v.pos);
                        this->selOverlayObject->colour(v.col);
                        this->selOverlayObject->index(idx2++);
                    }
                    this->selOverlayObject->end();
                }
                catch (Ogre::Exception& e)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralCityComponent] selOverlay begin() failed: " + e.getDescription());
                }
                if (this->selOverlayNode)
                {
                    this->selOverlayNode->setVisible(true);
                }
            },
            "ProceduralCityComponent::selOverlay_draw");
    }

} // namespace NOWA