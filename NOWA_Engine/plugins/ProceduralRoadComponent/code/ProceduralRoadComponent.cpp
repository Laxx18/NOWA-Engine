/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#include "NOWAPrecompiled.h"
#include "ProceduralRoadComponent.h"
#include "editor/EditorManager.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/GameObjectTitleComponent.h"
#include "gameobject/NodeComponent.h"
#include "gameobject/PhysicsArtifactComponent.h"
#include "gameobject/PlanetTerraComponentBase.h"
#include "gameobject/TerraComponent.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/InputDeviceCore.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/Helper.h"
#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

#include "RenderQueueEnums.h"

#include "OgreHlmsManager.h"
#include "OgreHlmsPbs.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreItem.h"
#include "OgreMesh2.h"
#include "OgreMesh2Serializer.h"
#include "OgreMeshManager2.h"
#include "OgreSubMesh2.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

#include "OgreAbiUtils.h"

#include <filesystem>
#include <fstream>
#include <system_error>

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    ProceduralRoadComponent::ProceduralRoadComponent() :
        RoadComponentBase(),
        name("ProceduralRoadComponent"),
        activated(new Variant(ProceduralRoadComponent::AttrActivated(), true, this->attributes)),
        roadWidth(new Variant(ProceduralRoadComponent::AttrRoadWidth(), 4.0f, this->attributes)),
        edgeWidth(new Variant(ProceduralRoadComponent::AttrEdgeWidth(), 0.5f, this->attributes)),
        curbHeight(new Variant(ProceduralRoadComponent::AttrCurbHeight(), 0.01f, this->attributes)),
        roadStyle(new Variant(ProceduralRoadComponent::AttrRoadStyle(), {"Paved", "Highway", "Trail", "Dirt", "Cobblestone"}, this->attributes)),
        editMode(new Variant(ProceduralRoadComponent::AttrEditMode(), std::vector<Ogre::String>{"Object", "Segment"}, this->attributes)),
        snapToGrid(new Variant(ProceduralRoadComponent::AttrSnapToGrid(), false, this->attributes)),
        gridSize(new Variant(ProceduralRoadComponent::AttrGridSize(), 1.0f, this->attributes)),
        adaptToGround(new Variant(ProceduralRoadComponent::AttrAdaptToGround(), true, this->attributes)),
        heightOffset(new Variant(ProceduralRoadComponent::AttrHeightOffset(), 0.1f, this->attributes)),
        maxGradient(new Variant(ProceduralRoadComponent::AttrMaxGradient(), 30.0f, this->attributes)),
        smoothingFactor(new Variant(ProceduralRoadComponent::AttrSmoothingFactor(), 0.5f, this->attributes)),
        enableBanking(new Variant(ProceduralRoadComponent::AttrEnableBanking(), false, this->attributes)),
        bankingAngle(new Variant(ProceduralRoadComponent::AttrBankingAngle(), 5.0f, this->attributes)),
        curveSubdivisions(new Variant(ProceduralRoadComponent::AttrCurveSubdivisions(), 10, this->attributes)),
        centerDatablock(new Variant(ProceduralRoadComponent::AttrCenterDatablock(), Ogre::String("proceduralWall1"), this->attributes)),
        edgeDatablock(new Variant(ProceduralRoadComponent::AttrEdgeDatablock(), Ogre::String("Stone 4"), this->attributes)),
        junctionDatablock(new Variant(ProceduralRoadComponent::AttrJunctionDatablock(), Ogre::String("city_road_02"), this->attributes)),
        centerUVTiling(new Variant(ProceduralRoadComponent::AttrCenterUVTiling(), Ogre::Vector2(1.0f, 1.0f), this->attributes)),
        edgeUVTiling(new Variant(ProceduralRoadComponent::AttrEdgeUVTiling(), Ogre::Vector2(1.0f, 1.0f), this->attributes)),
        terrainSampleInterval(new Variant(ProceduralRoadComponent::AttrTerrainSampleInterval(), 2.0f, this->attributes)),
        convertToMesh(new Variant(ProceduralRoadComponent::AttrConvertToMesh(), Ogre::String("Convert to Mesh"), this->attributes)),
        conformTerrainToRoad(new Variant(ProceduralRoadComponent::AttrConformTerrainToRoad(), Ogre::String("Conform Terrain To Road"), this->attributes)),
        terrainBlendMargin(new Variant(ProceduralRoadComponent::AttrTerrainBlendMargin(), 3.0f, this->attributes)),
        sourceTerraLayer(new Variant(ProceduralRoadComponent::AttrSourceTerraLayer(), static_cast<Ogre::uint32>(2), this->attributes)),
        traceStepMeters(new Variant(ProceduralRoadComponent::AttrTraceStepMeters(), 3.0f, this->attributes)),
        traceThreshold(new Variant(ProceduralRoadComponent::AttrTraceThreshold(), static_cast<Ogre::uint32>(64), this->attributes)),
        generateFromLayer(new Variant(ProceduralRoadComponent::AttrGenerateFromLayer(), Ogre::String("Generate From Layer"), this->attributes)),
        generateWaypoints(new Variant(ProceduralRoadComponent::AttrGenerateWaypoints(), Ogre::String("Generate Waypoints"), this->attributes)),
        generateSplitWaypoints(new Variant(ProceduralRoadComponent::AttrGenerateSplitWaypoints(), Ogre::String("Generate Split Waypoints"), this->attributes)),
        invertWaypoints(new Variant(ProceduralRoadComponent::AttrInvertWaypoints(), false, this->attributes)),
        isEditorMeshModifyMode(false),
        isSelected(false),
        currentCenterVertexIndex(0),
        currentEdgeVertexIndex(0),
        roadItem(nullptr),
        previewItem(nullptr),
        previewNode(nullptr),
        isShiftPressed(true),
        isCtrlPressed(false),
        continuousMode(false),
        hasRoadOrigin(false),
        groundQuery(nullptr),
        otherRoadQuery(nullptr),
        originPositionSet(false),
        hasLoadedRoadEndpoint(false),
        loadedRoadEndpointHeight(0.0f),
        selectedSegmentIndex(-1),
        segOverlayNode(nullptr),
        segOverlayObject(nullptr),
        currentJunctionVertexIndex(0),
        cachedNumJunctionVertices(0),
        buildState(BuildState::IDLE),
        pendingMergeOtherRoad(nullptr),
        physicsArtifactComponent(nullptr),
        isSnapToRoad(false),
        snapToRoadPoint(Ogre::Vector3::ZERO),
        snapToRoadSegmentIdx(-1),
        snapToRoadT(0.0f),
        snapRadius(0.0f),
        isExtendingFromSegment(false),
        bBatchMode(false),
        roadLoadedFromScene(false),
        roadFrame(Ogre::Quaternion::IDENTITY),
        roadFrameSet(false),
        pendingCrossNetworkSnap(false)
    {
        this->roadStyle->setDescription("Style of the road to generate");
        this->roadWidth->setDescription("Width of the main road surface (meters)");
        this->edgeWidth->setDescription("Width of the curb/edge strips on each side (meters)");
        this->heightOffset->setDescription("Height above terrain surface (meters)");
        this->maxGradient->setDescription("Maximum allowed slope angle (degrees)");
        this->smoothingFactor->setDescription("Amount of height smoothing (0-1, higher = smoother gradients)");
        this->enableBanking->setDescription("Enable road banking on curves");
        this->bankingAngle->setDescription("Maximum banking angle for curves (degrees)");
        this->curveSubdivisions->setDescription("Number of segments for curved roads (higher = smoother)");
        this->curbHeight->setDescription("Height of the curb edges above the road surface (meters). Set 0 for flat edges.");
        this->terrainSampleInterval->setDescription("Distance between terrain height samples along the road (meters). Lower = better terrain following but more geometry.");

        this->centerDatablock->setDescription("The center road datablock to set.");
        this->centerDatablock->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");
        this->edgeDatablock->setDescription("PBS datablock for road curb edge.");
        this->edgeDatablock->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");
        this->junctionDatablock->setDescription("PBS datablock for junction/crossing fill surfaces (where 3+ arms meet). "
                                                "Kept separate from Center Datablock because a directional texture "
                                                "(e.g. dashed centre line) has no single consistent forward direction "
                                                "at a junction fan.");
        this->junctionDatablock->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");

        this->editMode->setDescription("Object: click-drag to build roads.\n"
                                       "Segment: LMB to select a segment, X to delete it.");
        this->editMode->addUserData(GameObject::AttrActionNoUndo());

        this->convertToMesh->setDescription("Converts this procedural road to a static mesh file. "
                                            "This is a ONE-WAY operation! After conversion:\n"
                                            "- The road mesh is exported to the Procedural resource folder\n"
                                            "- This ProceduralRoadComponent is removed\n"
                                            "- The GameObject will use the static mesh file\n"
                                            "- You can no longer edit the road procedurally\n"
                                            "- The mesh will benefit from Ogre's graphics caching (no FPS drops)\n\n"
                                            "Use this when you're finished designing the road and want optimal performance.");

        this->convertToMesh->addUserData(GameObject::AttrActionExec());
        this->convertToMesh->addUserData(GameObject::AttrActionNeedRefresh());
        this->convertToMesh->addUserData(GameObject::AttrActionExecId(), "ProceduralRoadComponent.ConvertToMesh");

        this->terrainBlendMargin->setDescription("How far beyond the road's own width (including edges) the terrain "
                                                 "conform operation blends back to the original terrain height (meters). "
                                                 "Larger = gentler, wider slope into the surrounding ground; smaller = "
                                                 "a sharper transition close to the road.");

        this->conformTerrainToRoad->setDescription("Deforms the underlying Terra heightmap to match this road: flattens "
                                                   "the terrain to the road's own (already terrain-following) height "
                                                   "directly under the road, then blends smoothly back to the original "
                                                   "terrain over 'Terrain Blend Margin' meters. Use this to close gaps "
                                                   "where the road floats above a dip or gets buried in a hill/ridge "
                                                   "that's narrower than the road. This modifies the Terra GameObject "
                                                   "in the scene, not just this road - undo/redo applies to the "
                                                   "terrain edit like any other terrain modification.");
        this->conformTerrainToRoad->addUserData(GameObject::AttrActionExec());
        this->conformTerrainToRoad->addUserData(GameObject::AttrActionNeedRefresh());
        this->conformTerrainToRoad->addUserData(GameObject::AttrActionExecId(), "ProceduralRoadComponent.ConformTerrainToRoad");

        this->sourceTerraLayer->setDescription("Terra blend layer to trace as road centerline (0=layer1 .. 3=layer4). "
                                               "Paint the road path on terrain with the Terra brush first, then click Generate.");
        this->traceStepMeters->setDescription("Distance in meters between generated road waypoints. "
                                              "Lower = more precise curves but more segments.");
        this->traceThreshold->setDescription("Minimum layer value (0-255) for a pixel to count as road. "
                                             "64 = 25%, 128 = 50%, 200 = 78%.");
        this->generateFromLayer->addUserData(GameObject::AttrActionExec());
        this->generateFromLayer->addUserData(GameObject::AttrActionNeedRefresh());
        this->generateFromLayer->addUserData(GameObject::AttrActionExecId(), "ProceduralRoadComponent.GenerateFromLayer");

        this->generateWaypoints->addUserData(GameObject::AttrActionExec());
        this->generateWaypoints->addUserData(GameObject::AttrActionExecId(), ProceduralRoadComponent::ActionGenerateWaypoints());
        this->generateFromLayer->addUserData(GameObject::AttrActionNeedRefresh());
        this->generateWaypoints->addUserData(GameObject::AttrActionNoUndo());
        this->generateWaypoints->setDescription("Creates one centered waypoint GameObject per road segment.");

        this->generateSplitWaypoints->addUserData(GameObject::AttrActionExec());
        this->generateSplitWaypoints->addUserData(GameObject::AttrActionExecId(), ProceduralRoadComponent::ActionGenerateSplitWaypoints());
        this->generateFromLayer->addUserData(GameObject::AttrActionNeedRefresh());
        this->generateSplitWaypoints->addUserData(GameObject::AttrActionNoUndo());
        this->generateSplitWaypoints->setDescription("Creates two waypoints per segment (right-hand traffic). "
                                                     "Forward direction ordered A->B, reverse ordered B->A.");

        this->invertWaypoints->setDescription("If true, the forward and reverse waypoint lanes are swapped.");
    }

    ProceduralRoadComponent::~ProceduralRoadComponent()
    {
    }

    void ProceduralRoadComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<ProceduralRoadComponent>(ProceduralRoadComponent::getStaticClassId(), ProceduralRoadComponent::getStaticClassName());
    }

    void ProceduralRoadComponent::initialise()
    {
    }

    void ProceduralRoadComponent::shutdown()
    {
    }

    void ProceduralRoadComponent::uninstall()
    {
    }

    const Ogre::String& ProceduralRoadComponent::getName() const
    {
        return this->name;
    }

    void ProceduralRoadComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool ProceduralRoadComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        this->roadLoadedFromScene = true;

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrRoadWidth())
        {
            this->roadWidth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 4.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrEdgeWidth())
        {
            this->edgeWidth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrRoadStyle())
        {
            this->roadStyle->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrSnapToGrid())
        {
            this->snapToGrid->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrGridSize())
        {
            this->gridSize->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrAdaptToGround())
        {
            this->adaptToGround->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrHeightOffset())
        {
            this->heightOffset->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.1f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrMaxGradient())
        {
            this->maxGradient->setValue(XMLConverter::getAttribReal(propertyElement, "data", 15.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrSmoothingFactor())
        {
            this->smoothingFactor->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrEnableBanking())
        {
            this->enableBanking->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrBankingAngle())
        {
            this->bankingAngle->setValue(XMLConverter::getAttribReal(propertyElement, "data", 5.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrCurveSubdivisions())
        {
            this->curveSubdivisions->setValue(XMLConverter::getAttribInt(propertyElement, "data", 10));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrCenterDatablock())
        {
            this->centerDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrEdgeDatablock())
        {
            this->edgeDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrJunctionDatablock())
        {
            this->junctionDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrCenterUVTiling())
        {
            this->centerUVTiling->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrEdgeUVTiling())
        {
            this->edgeUVTiling->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrCurbHeight())
        {
            this->curbHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.15f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrTerrainSampleInterval())
        {
            this->terrainSampleInterval->setValue(XMLConverter::getAttribReal(propertyElement, "data", 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrSourceTerraLayer())
        {
            this->sourceTerraLayer->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 2));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrTraceStepMeters())
        {
            this->traceStepMeters->setValue(XMLConverter::getAttribReal(propertyElement, "data", 3.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrTraceThreshold())
        {
            this->traceThreshold->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 64));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralRoadComponent::AttrGenerateFromLayer())
        {
            this->generateFromLayer->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    GameObjectCompPtr ProceduralRoadComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        // ProceduralRoadComponentPtr clonedCompPtr(boost::make_shared<ProceduralRoadComponent>());

        // clonedCompPtr->setActivated(this->activated->getBool());
        // clonedCompPtr->setRoadWidth(this->roadWidth->getReal());
        // clonedCompPtr->setEdgeWidth(this->edgeWidth->getReal());
        // clonedCompPtr->setRoadStyle(this->roadStyle->getListSelectedValue());
        // clonedCompPtr->setSnapToGrid(this->snapToGrid->getBool());
        // clonedCompPtr->setGridSize(this->gridSize->getReal());
        // clonedCompPtr->setAdaptToGround(this->adaptToGround->getBool());
        // clonedCompPtr->setHeightOffset(this->heightOffset->getReal());
        // clonedCompPtr->setMaxGradient(this->maxGradient->getReal());
        // clonedCompPtr->setSmoothingFactor(this->smoothingFactor->getReal());
        // clonedCompPtr->setEnableBanking(this->enableBanking->getBool());
        // clonedCompPtr->setBankingAngle(this->bankingAngle->getReal());
        // clonedCompPtr->setCurveSubdivisions(this->curveSubdivisions->getInt());
        // clonedCompPtr->setCenterDatablock(this->centerDatablock->getString());
        // clonedCompPtr->setEdgeDatablock(this->edgeDatablock->getString());
        // clonedCompPtr->setCenterUVTiling(this->centerUVTiling->getVector2());
        // clonedCompPtr->setEdgeUVTiling(this->edgeUVTiling->getVector2());
        // clonedCompPtr->setCurbHeight(this->curbHeight->getReal());
        // clonedCompPtr->setTerrainSampleInterval(this->terrainSampleInterval->getReal());
        // clonedCompPtr->setSourceTerraLayer(this->sourceTerraLayer->getUInt());
        // clonedCompPtr->setTraceStepMeters(this->traceStepMeters->getReal());
        // clonedCompPtr->setTraceThreshold(this->traceThreshold->getUInt());
        //// clonedCompPtr->setGenerateFromLayer(this->generateFromLayer->getString());

        // clonedGameObjectPtr->addComponent(clonedCompPtr);
        // clonedCompPtr->setOwner(clonedGameObjectPtr);

        // GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        // return clonedCompPtr;

        return nullptr;
    }

    bool ProceduralRoadComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Init road component for game object: " + this->gameObjectPtr->getName());

        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralRoadComponent::handleMeshModifyMode), NOWA::EventDataEditorMode::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralRoadComponent::handleGameObjectSelected), NOWA::EventDataGameObjectSelected::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralRoadComponent::handleComponentManuallyDeleted), EventDataDeleteComponent::getStaticEventType());

        this->gameObjectPtr->changeCategory("Road");

        // Create raycast query for ground detection
        this->groundQuery = this->gameObjectPtr->getSceneManager()->createRayQuery(Ogre::Ray(), AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId("All-City"));
        this->groundQuery->setSortByDistance(true);

        // Separate query, ALL_CATEGORIES_ID, so it
        // can see ANY other GameObject's road item regardless of category —
        // deliberately independent of groundQuery's "All-City" scope, which
        // I don't want to touch or risk for the existing ground-sampling
        // behavior. Used only by findOtherRoadNearby().
        this->otherRoadQuery = this->gameObjectPtr->getSceneManager()->createRayQuery(Ogre::Ray(), GameObjectController::ALL_CATEGORIES_ID);
        this->otherRoadQuery->setSortByDistance(true);

        // Setup fallback ground plane at Y=0
        this->groundPlane = Ogre::Plane(Ogre::Vector3::UNIT_Y, 0.0f);

        // Create preview scene node
        this->previewNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();

        // Start with add road mode by default
        this->isShiftPressed = true;

        if (true == this->roadLoadedFromScene)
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

            this->roadLoadedFromScene = false;

            AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralRoadComponent::handleSceneParsed), EventDataSceneParsed::getStaticEventType());
        }

        this->createSegmentOverlay();

        // Adjust snapradius here
        this->snapRadius = this->roadWidth->getReal() * 0.4f;

        return true;
    }

    void ProceduralRoadComponent::handleSceneParsed(NOWA::EventDataPtr eventData)
    {
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralRoadComponent::handleSceneParsed), EventDataSceneParsed::getStaticEventType());

        // Restore the road frame from the saved node
        // orientation BEFORE any load / ground sampling happens.
        this->roadFrame = this->gameObjectPtr->getSceneNode()->_getDerivedOrientationUpdated();
        this->roadFrameSet = true;

        // Load wall data from file
        if (true == this->loadRoadDataFromFile())
        {
            // Get PhysicsArtifactComponent if exists
            const auto& physicsArtifactCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsArtifactComponent>());
            if (physicsArtifactCompPtr)
            {
                this->physicsArtifactComponent = physicsArtifactCompPtr.get();
                if (nullptr != this->physicsArtifactComponent)
                {
                    this->physicsArtifactComponent->reCreateCollision();
                }
            }

            // If we successfully loaded segments, rebuild the mesh
            if (false == this->roadSegments.empty())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Successfully loaded and rebuilt road with " + Ogre::StringConverter::toString(this->roadSegments.size()) + " segments");
            }
        }
    }

    bool ProceduralRoadComponent::connect(void)
    {
        if (this->segOverlayNode)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this]()
            {
                if (this->segOverlayNode)
                {
                    this->segOverlayNode->setVisible(false);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "ProceduralRoadComponent::connect::hideSegOverlay");
        }

        return true;
    }

    bool ProceduralRoadComponent::disconnect(void)
    {
        this->destroyPreviewMesh();
        this->buildState = BuildState::IDLE;

        return true;
    }

    bool ProceduralRoadComponent::onCloned(void)
    {
        return true;
    }

    void ProceduralRoadComponent::onAddComponent(void)
    {
        boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(NOWA::EditorManager::EDITOR_MESH_MODIFY_MODE, this->gameObjectPtr->getId(), ProceduralRoadComponent::getStaticClassName()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);

        // Causes correct road selection, if new road game object is added so that roads can be merged together
        boost::shared_ptr<NOWA::EventDataGameObjectSelected> eventDataGameObjectSelected(new NOWA::EventDataGameObjectSelected(this->gameObjectPtr->getId(), true, false));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGameObjectSelected);

        this->isSelected = true;
        this->addInputListener();
    }

    void ProceduralRoadComponent::onRemoveComponent(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Destructor road component for game object: " + this->gameObjectPtr->getName());

        this->pendingMergeOtherRoad = nullptr;
        this->physicsArtifactComponent = nullptr;

        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralRoadComponent::handleMeshModifyMode), NOWA::EventDataEditorMode::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralRoadComponent::handleGameObjectSelected), NOWA::EventDataGameObjectSelected::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralRoadComponent::handleComponentManuallyDeleted), EventDataDeleteComponent::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralRoadComponent::handleSceneParsed), EventDataSceneParsed::getStaticEventType());

        if (nullptr != this->groundQuery)
        {
            this->gameObjectPtr->getSceneManager()->destroyQuery(this->groundQuery);
            this->groundQuery = nullptr;
        }

        // Destroy the query added in postInit.
        if (nullptr != this->otherRoadQuery)
        {
            this->gameObjectPtr->getSceneManager()->destroyQuery(this->otherRoadQuery);
            this->otherRoadQuery = nullptr;
        }

        InputDeviceCore::getSingletonPtr()->removeKeyListener(ProceduralRoadComponent::getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()));
        InputDeviceCore::getSingletonPtr()->removeMouseListener(ProceduralRoadComponent::getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()));

        this->destroyRoadMesh();
        this->destroyPreviewMesh();
        this->destroySegmentOverlay();

        if (nullptr != this->previewNode)
        {
            NOWA::GraphicsModule::getInstance()->removeTrackedNode(this->previewNode);
            this->gameObjectPtr->getSceneManager()->destroySceneNode(this->previewNode);
            this->previewNode = nullptr;
        }

        GameObjectComponent::onRemoveComponent();
    }

    void ProceduralRoadComponent::onOtherComponentRemoved(unsigned int index)
    {
        if (nullptr != this->physicsArtifactComponent && index == this->physicsArtifactComponent->getIndex())
        {
            this->physicsArtifactComponent = nullptr;
        }
    }

    void ProceduralRoadComponent::onOtherComponentAdded(unsigned int index)
    {
    }

    void ProceduralRoadComponent::update(Ogre::Real dt, bool notSimulating)
    {
    }

    void ProceduralRoadComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (ProceduralRoadComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (ProceduralRoadComponent::AttrRoadWidth() == attribute->getName())
        {
            this->setRoadWidth(attribute->getReal());
        }
        else if (ProceduralRoadComponent::AttrEdgeWidth() == attribute->getName())
        {
            this->setEdgeWidth(attribute->getReal());
        }
        else if (ProceduralRoadComponent::AttrRoadStyle() == attribute->getName())
        {
            this->setRoadStyle(attribute->getListSelectedValue());
        }
        else if (ProceduralRoadComponent::AttrSnapToGrid() == attribute->getName())
        {
            this->setSnapToGrid(attribute->getBool());
        }
        else if (ProceduralRoadComponent::AttrGridSize() == attribute->getName())
        {
            this->setGridSize(attribute->getReal());
        }
        else if (ProceduralRoadComponent::AttrAdaptToGround() == attribute->getName())
        {
            this->setAdaptToGround(attribute->getBool());
        }
        else if (ProceduralRoadComponent::AttrHeightOffset() == attribute->getName())
        {
            this->setHeightOffset(attribute->getReal());
        }
        else if (ProceduralRoadComponent::AttrMaxGradient() == attribute->getName())
        {
            this->setMaxGradient(attribute->getReal());
        }
        else if (ProceduralRoadComponent::AttrSmoothingFactor() == attribute->getName())
        {
            this->setSmoothingFactor(attribute->getReal());
        }
        else if (ProceduralRoadComponent::AttrEnableBanking() == attribute->getName())
        {
            this->setEnableBanking(attribute->getBool());
        }
        else if (ProceduralRoadComponent::AttrBankingAngle() == attribute->getName())
        {
            this->setBankingAngle(attribute->getReal());
        }
        else if (ProceduralRoadComponent::AttrCurveSubdivisions() == attribute->getName())
        {
            this->setCurveSubdivisions(attribute->getInt());
        }
        else if (ProceduralRoadComponent::AttrCenterDatablock() == attribute->getName())
        {
            this->setCenterDatablock(attribute->getString());
        }
        else if (ProceduralRoadComponent::AttrEdgeDatablock() == attribute->getName())
        {
            this->setEdgeDatablock(attribute->getString());
        }
        else if (ProceduralRoadComponent::AttrJunctionDatablock() == attribute->getName())
        {
            this->setJunctionDatablock(attribute->getString());
        }
        else if (ProceduralRoadComponent::AttrCenterUVTiling() == attribute->getName())
        {
            this->setCenterUVTiling(attribute->getVector2());
        }
        else if (ProceduralRoadComponent::AttrEdgeUVTiling() == attribute->getName())
        {
            this->setEdgeUVTiling(attribute->getVector2());
        }
        else if (ProceduralRoadComponent::AttrCurbHeight() == attribute->getName())
        {
            this->setCurbHeight(attribute->getReal());
        }
        else if (ProceduralRoadComponent::AttrTerrainSampleInterval() == attribute->getName())
        {
            this->setTerrainSampleInterval(attribute->getReal());
        }
        else if (ProceduralRoadComponent::AttrSourceTerraLayer() == attribute->getName())
        {
            this->setSourceTerraLayer(attribute->getUInt());
        }
        else if (ProceduralRoadComponent::AttrTraceStepMeters() == attribute->getName())
        {
            this->setTraceStepMeters(attribute->getReal());
        }
        else if (ProceduralRoadComponent::AttrTraceThreshold() == attribute->getName())
        {
            this->setTraceThreshold(attribute->getUInt());
        }
        else if (ProceduralRoadComponent::AttrTerrainBlendMargin() == attribute->getName())
        {
            this->terrainBlendMargin->setValue(attribute->getReal());
        }
        else if (ProceduralRoadComponent::AttrGenerateFromLayer() == attribute->getName())
        {
            this->setGenerateFromLayer(attribute->getString());
        }
        else if (ProceduralRoadComponent::AttrEditMode() == attribute->getName())
        {
            this->setEditMode(attribute->getListSelectedValue());
        }
        else if (ProceduralRoadComponent::AttrInvertWaypoints() == attribute->getName())
        {
            this->invertWaypoints->setValue(attribute->getBool());
        }
    }

    void ProceduralRoadComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrActivated().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrRoadWidth().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->roadWidth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrEdgeWidth().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->edgeWidth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrRoadStyle().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->roadStyle->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrSnapToGrid().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->snapToGrid->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrGridSize().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->gridSize->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrAdaptToGround().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->adaptToGround->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrHeightOffset().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->heightOffset->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrMaxGradient().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxGradient->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrSmoothingFactor().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->smoothingFactor->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrEnableBanking().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->enableBanking->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrBankingAngle().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->bankingAngle->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrCurveSubdivisions().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->curveSubdivisions->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrCenterDatablock().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->centerDatablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrEdgeDatablock().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->edgeDatablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrJunctionDatablock().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->junctionDatablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrCenterUVTiling().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->centerUVTiling->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrEdgeUVTiling().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->edgeUVTiling->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrCurbHeight().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->curbHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrTerrainSampleInterval().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->terrainSampleInterval->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrSourceTerraLayer().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->sourceTerraLayer->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrTraceStepMeters().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->traceStepMeters->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrTraceThreshold().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->traceThreshold->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralRoadComponent::AttrGenerateFromLayer().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->generateFromLayer->getString())));
        propertiesXML->append_node(propertyXML);

        this->saveRoadDataToFile();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    bool ProceduralRoadComponent::canStaticAddComponent(GameObject* gameObject)
    {
        return false;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Input Handling
    ///////////////////////////////////////////////////////////////////////////////////////////////

    // ------------------------------------------------------------------------
    // Convert the WORLD raycast hits to ROAD-LOCAL right
    // after the raycasts.  Everything downstream (snapToGridFunc — pure XZ
    // rounding, detectSnapToRoad, findNearestSegmentWithinRadius,
    // startRoadPlacement, updateRoadPreview, confirmRoad, loadedRoadEndpoint)
    // then runs uniformly in LOCAL space and needs ZERO further changes.
    // With roadFrame == IDENTITY the conversions are no-ops.
    // ------------------------------------------------------------------------
    bool ProceduralRoadComponent::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] mousePressed fired! editMode=" + this->editMode->getListSelectedValue() +
                                                                               " buildState=" + Ogre::StringConverter::toString(static_cast<int>(this->buildState)) + " activated=" + Ogre::StringConverter::toString(this->activated->getBool()));

        if (false == this->activated->getBool())
        {
            return true;
        }
        if (id != OIS::MB_Left)
        {
            return true;
        }
        if (nullptr != NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget())
        {
            return true;
        }

        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        if (nullptr == camera)
        {
            return true;
        }

        Ogre::Real screenX = 0.0f;
        Ogre::Real screenY = 0.0f;
        MathHelper::getInstance()->mouseToViewPort(evt.state.X.abs, evt.state.Y.abs, screenX, screenY, Core::getSingletonPtr()->getOgreRenderWindow());

        // ── SEGMENT MODE ──────────────────────────────────────────────────────
        if (this->getEditModeEnum() == EditMode::SEGMENT)
        {
            if (this->isExtendingFromSegment && this->buildState == BuildState::DRAGGING)
            {
                this->confirmRoad();
                return false;
            }

            Ogre::Vector3 hitPos = Ogre::Vector3::ZERO;
            bool hit = false;

            Ogre::MovableObject* hitObj = nullptr;
            Ogre::Real hitDist = 0.0f;
            Ogre::Vector3 hitNormal = Ogre::Vector3::ZERO;
            const OIS::MouseState& ms2 = NOWA::InputDeviceCore::getSingletonPtr()->getMouse()->getMouseState();
            hit = MathHelper::getInstance()->getRaycastFromPoint(ms2.X.abs, ms2.Y.abs, camera, Core::getSingletonPtr()->getOgreRenderWindow(), this->groundQuery, hitPos, (size_t&)hitObj, hitDist, hitNormal, nullptr, false);

            if (false == hit)
            {
                hit = this->raycastGround(screenX, screenY, hitPos);
            }

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Segment pick: hit=" + Ogre::StringConverter::toString(hit) + " pos=" + Ogre::StringConverter::toString(hitPos));

            if (hit)
            {
                hitPos = this->roadFrame.Inverse() * hitPos;

                const Ogre::Real radius = this->roadWidth->getReal() + this->edgeWidth->getReal() * 2.0f;
                this->selectedSegmentIndex = this->findNearestSegmentWithinRadius(hitPos, radius);

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[ProceduralRoadComponent] Segment pick result: idx=" + Ogre::StringConverter::toString(this->selectedSegmentIndex) + " radius=" + Ogre::StringConverter::toString(radius));
            }

            this->scheduleSegmentOverlayUpdate();
            return false;
        }

        // ── OBJECT MODE ───────────────────────────────────────────────────────
        Ogre::Vector3 internalHitPoint = Ogre::Vector3::ZERO;
        Ogre::MovableObject* hitMovableObject = nullptr;
        Ogre::Real closestDistance = 0.0f;
        Ogre::Vector3 normal = Ogre::Vector3::ZERO;
        std::vector<Ogre::MovableObject*> excludeMovableObjects;

        const OIS::MouseState& ms = NOWA::InputDeviceCore::getSingletonPtr()->getMouse()->getMouseState();
        bool hitFound = MathHelper::getInstance()->getRaycastFromPoint(ms.X.abs, ms.Y.abs, camera, Core::getSingletonPtr()->getOgreRenderWindow(), this->groundQuery, internalHitPoint, (size_t&)hitMovableObject, closestDistance, normal,
            &excludeMovableObjects, false);

        if (true == hitFound && this->buildState == BuildState::IDLE)
        {
            if (this->roadItem == hitMovableObject)
            {
                return true;
            }
            if (this->previewItem == hitMovableObject)
            {
                return true;
            }
        }

        Ogre::Vector3 hitPosition;
        if (this->raycastGround(screenX, screenY, hitPosition))
        {
            if (false == this->roadFrameSet && false == this->hasRoadOrigin && true == this->roadSegments.empty())
            {
                bool isPlanet = false;
                Ogre::Vector3 planetCenter = Ogre::Vector3::ZERO;
                if (true == hitFound && nullptr != hitMovableObject)
                {
                    const Ogre::Any& userAny = hitMovableObject->getUserObjectBindings().getUserAny();
                    if (false == userAny.isEmpty())
                    {
                        GameObject* hitGameObject = nullptr;
                        try
                        {
                            hitGameObject = Ogre::any_cast<GameObject*>(userAny);
                        }
                        catch (Ogre::Exception&)
                        {
                        }

                        if (nullptr != hitGameObject)
                        {
                            const auto& planetCompPtr = NOWA::makeStrongPtr(hitGameObject->getComponent<PlanetTerraComponentBase>());
                            if (planetCompPtr)
                            {
                                isPlanet = true;
                                planetCenter = hitGameObject->getSceneNode()->_getDerivedPositionUpdated();
                            }
                        }
                    }
                }

                this->roadFrame = this->deriveRoadFrame(hitPosition, this->roadFrame, isPlanet, planetCenter);
                this->roadFrameSet = true;
            }

            // Cross-network check for a DIFFERENT road's centerline. On a
            // hit, remember the endpoint AND (via dynamic_cast) the concrete
            // component -- confirmRoad() will merge its segments into this
            // road and delete it once the current segment is confirmed.
            Ogre::Vector3 otherRoadSnapWorld;
            RoadComponentBase* otherRoad = this->findOtherRoadNearby(hitPosition, this->snapRadius, otherRoadSnapWorld);
            if (nullptr != otherRoad)
            {
                hitPosition = otherRoadSnapWorld;
                this->pendingCrossNetworkSnap = true;
                this->pendingMergeOtherRoad = dynamic_cast<ProceduralRoadComponent*>(otherRoad);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Snapped to a DIFFERENT road network at " + Ogre::StringConverter::toString(otherRoadSnapWorld));
            }
            else
            {
                this->pendingCrossNetworkSnap = false;
                this->pendingMergeOtherRoad = nullptr;
            }

            hitPosition = this->roadFrame.Inverse() * hitPosition;

            if (this->snapToGrid->getBool() && nullptr == otherRoad)
            {
                hitPosition = this->snapToGridFunc(hitPosition);
            }

            if (this->buildState == BuildState::IDLE)
            {
                if (this->isShiftPressed && this->hasLoadedRoadEndpoint && false == this->roadSegments.empty())
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Continuing from existing endpoint");

                    RoadControlPoint startPoint;
                    startPoint.position = this->loadedRoadEndpoint;
                    startPoint.position.y = 0.0f;
                    startPoint.groundHeight = this->loadedRoadEndpointHeight;
                    startPoint.smoothedHeight = startPoint.groundHeight;
                    startPoint.bankingAngle = 0.0f;
                    startPoint.distFromStart = 0.0f;

                    this->currentSegment.controlPoints.clear();
                    this->currentSegment.controlPoints.push_back(startPoint);
                    this->currentSegment.isCurved = false;
                    this->currentSegment.curvature = 0.0f;

                    this->buildState = BuildState::DRAGGING;
                    this->lastValidPosition = startPoint.position;
                }
                else
                {
                    this->startRoadPlacement(hitPosition);
                    this->hasLoadedRoadEndpoint = false;
                }
            }
            else if (this->buildState == BuildState::DRAGGING)
            {
                this->confirmRoad();
            }

            return false;
        }

        return false;
    }

    bool ProceduralRoadComponent::mouseMoved(const OIS::MouseEvent& evt)
    {
        if (false == this->activated->getBool())
        {
            return true;
        }

        const bool wantPreview = (this->buildState == BuildState::DRAGGING) && (this->getEditModeEnum() == EditMode::OBJECT || this->isExtendingFromSegment);

        if (false == wantPreview)
        {
            return true;
        }

        Ogre::Real screenX = 0.0f;
        Ogre::Real screenY = 0.0f;
        MathHelper::getInstance()->mouseToViewPort(evt.state.X.abs, evt.state.Y.abs, screenX, screenY, Core::getSingletonPtr()->getOgreRenderWindow());

        Ogre::Vector3 hitPosition;
        if (this->raycastGround(screenX, screenY, hitPosition))
        {
            Ogre::Vector3 otherRoadSnapWorld;
            RoadComponentBase* otherRoad = this->findOtherRoadNearby(hitPosition, this->snapRadius, otherRoadSnapWorld);
            bool snappedToOtherRoad = false;
            if (nullptr != otherRoad)
            {
                hitPosition = otherRoadSnapWorld;
                snappedToOtherRoad = true;
            }

            hitPosition = this->roadFrame.Inverse() * hitPosition;

            if (true == this->snapToGrid->getBool() && false == snappedToOtherRoad)
            {
                hitPosition = this->snapToGridFunc(hitPosition);
            }

            Ogre::Vector3 previewPos = hitPosition;

            if (false == snappedToOtherRoad)
            {
                const Ogre::Real sr = this->roadWidth->getReal() * 0.4f;
                this->detectSnapToRoad(hitPosition, sr);
                previewPos = this->isSnapToRoad ? this->snapToRoadPoint : hitPosition;
                this->pendingCrossNetworkSnap = false;
                this->pendingMergeOtherRoad = nullptr;
            }
            else
            {
                // Reuse the existing snap-indicator state (isSnapToRoad /
                // snapToRoadPoint) for the cross-network case too -- no new
                // indicator state needed, see the earlier fix.
                this->isSnapToRoad = true;
                this->snapToRoadPoint = hitPosition;
                previewPos = hitPosition;

                this->pendingCrossNetworkSnap = true;
                this->pendingMergeOtherRoad = dynamic_cast<ProceduralRoadComponent*>(otherRoad);
            }

            this->updateRoadPreview(previewPos);
            this->scheduleSnapIndicatorUpdate();
        }

        return true;
    }

    bool ProceduralRoadComponent::mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
    {
        if (false == this->activated->getBool())
        {
            return true; // not handled -> bubble
        }

        if (id == OIS::MB_Right)
        {
            // Cancel current road segment in progress
            this->cancelRoad();
            // Cancel both normal drag and extend-from-segment drag
            this->isExtendingFromSegment = false;
            if (this->getEditModeEnum() != EditMode::SEGMENT)
            {
                // Remove listeners - user wants to stop building
                this->removeInputListener();
            }

            return false;
        }

        return true; // not handled -> bubble
    }

    bool ProceduralRoadComponent::keyPressed(const OIS::KeyEvent& evt)
    {
        if (false == this->activated->getBool())
        {
            return true;
        }

        if (evt.key == OIS::KC_LSHIFT || evt.key == OIS::KC_RSHIFT)
        {
            this->isShiftPressed = true;
            return false;
        }
        else if (evt.key == OIS::KC_LCONTROL || evt.key == OIS::KC_RCONTROL)
        {
            this->isCtrlPressed = true;
            return false;
        }

        // ── SEGMENT MODE key handling ─────────────────────────────────────────
        if (this->getEditModeEnum() == EditMode::SEGMENT)
        {
            if (evt.key == OIS::KC_X && this->selectedSegmentIndex >= 0)
            {
                this->deleteSelectedSegment();
                return false;
            }

            if (evt.key == OIS::KC_E && this->selectedSegmentIndex >= 0)
            {
                const RoadSegment& sel = this->roadSegments[this->selectedSegmentIndex];
                const RoadControlPoint& tail = sel.controlPoints.back();

                RoadControlPoint startPoint;
                startPoint.position = tail.position;
                startPoint.position.y = 0.0f;
                startPoint.groundHeight = tail.smoothedHeight;
                startPoint.smoothedHeight = tail.smoothedHeight;
                startPoint.bankingAngle = 0.0f;
                startPoint.distFromStart = 0.0f;

                this->currentSegment.controlPoints.clear();
                this->currentSegment.controlPoints.push_back(startPoint);
                this->currentSegment.isCurved = false;
                this->currentSegment.curvature = 0.0f;

                this->buildState = BuildState::DRAGGING;
                this->lastValidPosition = startPoint.position;
                this->isShiftPressed = true;         // auto-chain on confirm
                this->isExtendingFromSegment = true; // allow preview in segment mode

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[ProceduralRoadComponent] Branch drag started from segment " + Ogre::StringConverter::toString(this->selectedSegmentIndex) + " endpoint: " + Ogre::StringConverter::toString(tail.position));
                return false;
            }

            if (evt.key == OIS::KC_ESCAPE)
            {
                if (this->isExtendingFromSegment)
                {
                    this->isExtendingFromSegment = false;
                    this->buildState = BuildState::IDLE;
                    this->destroyPreviewMesh();
                }
                else
                {
                    this->selectedSegmentIndex = -1;
                    this->scheduleSegmentOverlayUpdate();
                }
                return false;
            }

            return true; // all other keys bubble in segment mode
        }

        // ── OBJECT MODE key handling ──────────────────────────────────────────
        if (evt.key == OIS::KC_Z && this->isCtrlPressed)
        {
            this->removeLastSegment();
            return false;
        }
        else if (evt.key == OIS::KC_ESCAPE)
        {
            this->cancelRoad();
            this->removeInputListener();
            return false;
        }

        return true;
    }

    bool ProceduralRoadComponent::keyReleased(const OIS::KeyEvent& evt)
    {
        if (false == this->activated->getBool())
        {
            return true;
        }

        if (evt.key == OIS::KC_LSHIFT || evt.key == OIS::KC_RSHIFT)
        {
            // cancelRoad does it
            this->isShiftPressed = false;
        }
        else if (evt.key == OIS::KC_LCONTROL || evt.key == OIS::KC_RCONTROL)
        {
            this->isCtrlPressed = false;
        }

        return false; // handled -> do not bubble
    }

    bool ProceduralRoadComponent::executeAction(const Ogre::String& actionId, NOWA::Variant* attribute)
    {
        if ("ProceduralRoadComponent.ConvertToMesh" == actionId)
        {
            return this->convertToMeshApply();
        }
        else if ("ProceduralRoadComponent.ConformTerrainToRoad" == actionId)
        {
            return this->conformTerrainToRoadApply();
        }
        else if ("ProceduralRoadComponent.GenerateFromLayer" == actionId)
        {
            this->generateRoadFromTerraLayer();
            return true;
        }
        else if (ProceduralRoadComponent::ActionGenerateWaypoints() == actionId)
        {
            this->createWaypointNodes(false);
            return true;
        }
        else if (ProceduralRoadComponent::ActionGenerateSplitWaypoints() == actionId)
        {
            this->createWaypointNodes(true);
            return true;
        }
        return true;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralRoadComponent::startRoadPlacement(const Ogre::Vector3& worldPosition)
    {
        Ogre::Vector3 startPos = this->snapToGrid->getBool() ? this->snapToGridFunc(worldPosition) : worldPosition;

        RoadControlPoint startPoint;
        startPoint.position = startPos;
        startPoint.position.y = 0.0f; // XZ only, height is separate
        startPoint.groundHeight = this->getGroundHeight(startPos);
        startPoint.smoothedHeight = startPoint.groundHeight;
        startPoint.bankingAngle = 0.0f;
        startPoint.distFromStart = 0.0f;

        this->currentSegment.controlPoints.clear();
        this->currentSegment.controlPoints.push_back(startPoint);
        this->currentSegment.isCurved = false;
        this->currentSegment.curvature = 0.0f;

        if (false == this->hasRoadOrigin)
        {
            this->roadOrigin = startPoint.position;
            this->roadOrigin.y = startPoint.groundHeight;
            this->hasRoadOrigin = true;

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Set road origin: " + Ogre::StringConverter::toString(this->roadOrigin));
        }

        this->buildState = BuildState::DRAGGING;
        this->lastValidPosition = startPoint.position;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[ProceduralRoadComponent] Started road placement at: " + Ogre::StringConverter::toString(startPos) + ", ground height: " + Ogre::StringConverter::toString(startPoint.groundHeight));
    }

    void ProceduralRoadComponent::updateRoadPreview(const Ogre::Vector3& worldPosition)
    {
        if (true == this->currentSegment.controlPoints.empty())
        {
            return;
        }

        // >>> FIX: if isSnapToRoad is already true (set by either
        // detectSnapToRoad for an own-network snap, or by mouseMoved for a
        // cross-network snap), worldPosition IS ALREADY the resolved,
        // exact snap point -- re-applying grid snapping here would silently
        // nudge it off that point again, discarding the precision of
        // whichever snap just ran. Only grid-snap when nothing was snapped.
        Ogre::Vector3 currentPos = (this->snapToGrid->getBool() && false == this->isSnapToRoad) ? this->snapToGridFunc(worldPosition) : worldPosition;

        // Constrain to axis if ctrl is held (like wall component)
        if (true == this->isCtrlPressed)
        {
            Ogre::Vector3 delta = currentPos - this->currentSegment.controlPoints.front().position;
            if (std::abs(delta.x) > std::abs(delta.z))
            {
                currentPos.z = this->currentSegment.controlPoints.front().position.z;
            }
            else
            {
                currentPos.x = this->currentSegment.controlPoints.front().position.x;
            }
        }

        RoadControlPoint endPoint;
        endPoint.position = currentPos;
        endPoint.position.y = 0.0f;
        endPoint.groundHeight = this->getGroundHeight(currentPos);
        endPoint.smoothedHeight = endPoint.groundHeight;
        endPoint.bankingAngle = 0.0f;
        endPoint.distFromStart = this->currentSegment.controlPoints.front().position.distance(currentPos);

        // Update or add the end point
        if (this->currentSegment.controlPoints.size() == 1)
        {
            this->currentSegment.controlPoints.push_back(endPoint);
        }
        else
        {
            this->currentSegment.controlPoints.back() = endPoint;
        }

        this->lastValidPosition = currentPos;

        // Create visual preview
        this->updatePreviewMesh();
    }

    void ProceduralRoadComponent::confirmRoad(void)
    {
        if (this->buildState != BuildState::DRAGGING)
        {
            return;
        }

        if (this->currentSegment.controlPoints.size() < 2)
        {
            return;
        }

        Ogre::Real length = this->currentSegment.controlPoints.front().position.distance(this->currentSegment.controlPoints.back().position);
        if (length < 0.1f)
        {
            this->cancelRoad();
            return;
        }

        // ── Snap-to-road: just override the endpoint position ─────────────────
        // isSnapToRoad alone gates this (covers both own-network snaps from
        // detectSnapToRoad and cross-network snaps from mouseMoved/
        // mousePressed) -- snapToRoadSegmentIdx is never read inside this
        // block, only used by the (unrelated) own-network confirm logic
        // elsewhere, so it is not required as a gate here.
        const bool wasSnapping = this->isSnapToRoad;

        if (wasSnapping)
        {
            RoadControlPoint& endCP = this->currentSegment.controlPoints.back();
            endCP.position = this->snapToRoadPoint;
            endCP.position.y = 0.0f;
            endCP.groundHeight = this->snapToRoadPoint.y;
            endCP.smoothedHeight = this->snapToRoadPoint.y;

            this->isSnapToRoad = false;
            this->snapToRoadSegmentIdx = -1;
            this->pendingCrossNetworkSnap = false;

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Road closed at snap point: " + Ogre::StringConverter::toString(this->snapToRoadPoint));
        }

        // ── Highway branch direction guard ────────────────────────────────────
        if (this->getRoadStyleEnum() == RoadStyle::HIGHWAY && this->currentSegment.controlPoints.size() == 2)
        {
            const Ogre::Real snapRadius2 = 0.15f;
            int parentIdx = this->findNearestSegmentWithinRadius(this->currentSegment.controlPoints.front().position, snapRadius2);

            if (parentIdx >= 0)
            {
                const RoadSegment& parent = this->roadSegments[parentIdx];
                Ogre::Vector3 parentDir = parent.controlPoints.back().position - parent.controlPoints.front().position;
                parentDir.y = 0.0f;
                if (parentDir.squaredLength() > 1e-6f)
                {
                    parentDir.normalise();
                }

                const Ogre::Vector3 parentRight = -(Ogre::Vector3::UNIT_Y.crossProduct(parentDir).normalisedCopy());

                Ogre::Vector3 branchDir = this->currentSegment.controlPoints.back().position - this->currentSegment.controlPoints.front().position;
                branchDir.y = 0.0f;
                if (branchDir.squaredLength() > 1e-6f)
                {
                    branchDir.normalise();
                }

                if (branchDir.dotProduct(parentRight) <= 0.0f)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Highway branch blocked: must exit to the RIGHT.");
                    this->cancelRoad();
                    return;
                }
            }
        }

        // Closing a loop always terminates — never keep chaining
        bool shouldChain = this->isShiftPressed && !wasSnapping;

        boost::shared_ptr<NOWA::EventDataCommandTransactionBegin> eventDataUndoBegin(new NOWA::EventDataCommandTransactionBegin("Add Road Segment"));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataUndoBegin);

        std::vector<unsigned char> oldData = this->getRoadData();

        this->smoothHeightTransitions(this->currentSegment.controlPoints);

        RoadControlPoint exactEndpoint = this->currentSegment.controlPoints.back();

        this->roadSegments.push_back(this->currentSegment);

        this->destroyPreviewMesh();
        if (this->previewNode)
        {
            this->previewNode->setPosition(Ogre::Vector3::ZERO);
        }

        this->rebuildMesh();

        std::vector<unsigned char> newData = this->getRoadData();

        boost::shared_ptr<EventDataRoadModifyEnd> eventDataRoadModifyEnd(new EventDataRoadModifyEnd(oldData, newData, this->gameObjectPtr->getId()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRoadModifyEnd);

        boost::shared_ptr<NOWA::EventDataCommandTransactionEnd> eventDataUndoEnd(new NOWA::EventDataCommandTransactionEnd());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataUndoEnd);

        this->updateContinuationPoint();

        if (shouldChain)
        {
            RoadControlPoint startPoint;
            startPoint.position = exactEndpoint.position;
            startPoint.position.y = 0.0f;
            startPoint.groundHeight = exactEndpoint.smoothedHeight;
            startPoint.smoothedHeight = exactEndpoint.smoothedHeight;
            startPoint.bankingAngle = 0.0f;
            startPoint.distFromStart = 0.0f;

            this->currentSegment.controlPoints.clear();
            this->currentSegment.controlPoints.push_back(startPoint);
            this->currentSegment.isCurved = false;
            this->currentSegment.curvature = 0.0f;

            this->buildState = BuildState::DRAGGING;
            this->lastValidPosition = startPoint.position;

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Shift-chained to: " + Ogre::StringConverter::toString(exactEndpoint.position));
        }
        else
        {
            this->buildState = BuildState::IDLE;
            this->currentSegment.controlPoints.clear();
            this->isExtendingFromSegment = false;
            this->removeInputListener();
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Confirmed road segment, total segments: " + Ogre::StringConverter::toString(this->roadSegments.size()));

        // >>> MERGE: if this confirm closed a cross-network snap, absorb the
        // other road's segments into this one and remove its GameObject.
        // Placed at the very end, after our own segment is fully committed
        // (pushed, meshed, undo-recorded), so the merge only ever touches an
        // already-consistent state.
        if (nullptr != this->pendingMergeOtherRoad)
        {
            ProceduralRoadComponent* otherRoad = this->pendingMergeOtherRoad;
            this->pendingMergeOtherRoad = nullptr;
            this->mergeOtherRoadIntoThis(otherRoad);
        }
    }

    void ProceduralRoadComponent::updateContinuationPoint(void)
    {
        if (!this->roadSegments.empty())
        {
            const RoadSegment& lastSegment = this->roadSegments.back();
            if (!lastSegment.controlPoints.empty())
            {
                const RoadControlPoint& lastCP = lastSegment.controlPoints.back();

                // Store the endpoint for potential continuation
                this->loadedRoadEndpoint = lastCP.position;
                this->loadedRoadEndpointHeight = lastCP.smoothedHeight;
                this->hasLoadedRoadEndpoint = true;

                /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[ProceduralRoadComponent] Updated continuation point: " + Ogre::StringConverter::toString(this->loadedRoadEndpoint) + ", height: " + Ogre::StringConverter::toString(this->loadedRoadEndpointHeight));*/
            }
        }
        else
        {
            this->hasLoadedRoadEndpoint = false;
        }
    }

    void ProceduralRoadComponent::cancelRoad(void)
    {
        this->destroyPreviewMesh();
        this->buildState = BuildState::IDLE;
        this->currentSegment.controlPoints.clear();

        // Reset modifier key flags when canceling
        this->isShiftPressed = false;
        this->isCtrlPressed = false;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Cancelled road placement");
    }

    void ProceduralRoadComponent::removeLastSegment(void)
    {
        if (true == this->roadSegments.empty())
        {
            return;
        }

        // ---- UNDO: Capture state BEFORE ----
        std::vector<unsigned char> oldData = this->getRoadData();

        this->roadSegments.pop_back();

        if (true == this->roadSegments.empty())
        {
            this->destroyRoadMesh();
            this->hasRoadOrigin = false;
            this->hasLoadedRoadEndpoint = false;
        }
        else
        {
            this->rebuildMesh();
            // Update continuation point after removing segment
            this->updateContinuationPoint();
        }

        // ---- UNDO: Capture state AFTER, fire event ----
        std::vector<unsigned char> newData = this->getRoadData();

        boost::shared_ptr<EventDataRoadModifyEnd> eventDataRoadModifyEnd(new EventDataRoadModifyEnd(oldData, newData, this->gameObjectPtr->getId()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRoadModifyEnd);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Removed last segment, remaining: " + Ogre::StringConverter::toString(this->roadSegments.size()));
    }

    void ProceduralRoadComponent::clearAllSegments(void)
    {
        // A road loaded from the .roaddata cache can carry a mesh without segments: it must be cleared as well,
        // otherwise the next save writes the old mesh back and it reappears on every scene load
        if (true == this->roadSegments.empty() && true == this->cachedCenterVertices.empty() && true == this->cachedEdgeVertices.empty() && true == this->cachedJunctionVertices.empty() && nullptr == this->roadItem)
        {
            return;
        }

        // ---- UNDO: Capture state BEFORE ----
        std::vector<unsigned char> oldData = this->getRoadData();

        this->roadSegments.clear();
        this->destroyRoadMesh();
        this->cachedCenterVertices.clear();
        this->cachedCenterIndices.clear();
        this->cachedEdgeVertices.clear();
        this->cachedEdgeIndices.clear();
        this->cachedJunctionVertices.clear();
        this->cachedJunctionIndices.clear();
        this->cachedNumCenterVertices = 0;
        this->cachedNumEdgeVertices = 0;
        this->cachedNumJunctionVertices = 0;
        this->hasRoadOrigin = false;
        this->hasLoadedRoadEndpoint = false;
        this->bBatchMode = false;
        // The next first build must re-place the node
        // with the (possibly new) frame — see comment above.
        this->originPositionSet = false;
        this->roadFrameSet = false;

        if (false == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            // ---- UNDO: Capture state AFTER (empty), fire event ----
            std::vector<unsigned char> newData; // Empty = cleared road

            boost::shared_ptr<EventDataRoadModifyEnd> eventDataRoadModifyEnd(new EventDataRoadModifyEnd(oldData, newData, this->gameObjectPtr->getId()));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRoadModifyEnd);
        }
    }

    void ProceduralRoadComponent::rebuildMesh(void)
    {
        this->centerVertices.clear();
        this->centerIndices.clear();
        this->currentCenterVertexIndex = 0;

        this->edgeVertices.clear();
        this->edgeIndices.clear();
        this->currentEdgeVertexIndex = 0;

        this->junctionVertices.clear();
        this->junctionIndices.clear();
        this->currentJunctionVertexIndex = 0;

        if (this->roadSegments.empty())
        {
            return;
        }

        Ogre::Vector3 originToUse = this->roadOrigin;
        const Ogre::Real halfW = this->roadWidth->getReal() * 0.5f;
        const Ogre::Real totalHalfW = halfW + this->edgeWidth->getReal();
        const Ogre::Real baseTrimDist = totalHalfW * 1.6f;

        struct QKey
        {
            int ix, iz;
            bool operator<(const QKey& o) const
            {
                return ix < o.ix || (ix == o.ix && iz < o.iz);
            }
        };
        auto quantise = [](float v) -> int
        {
            return static_cast<int>(std::round(v * 10.0f));
        };

        // ── Junction detection ─────────────────────────────────────────────────
        std::map<QKey, std::vector<size_t>> endpointMap;
        for (size_t si = 0; si < this->roadSegments.size(); ++si)
        {
            const RoadSegment& seg = this->roadSegments[si];
            if (seg.controlPoints.size() < 2)
            {
                continue;
            }
            for (const RoadControlPoint* cp : {&seg.controlPoints.front(), &seg.controlPoints.back()})
            {
                QKey k{quantise(cp->position.x), quantise(cp->position.z)};
                endpointMap[k].push_back(si);
            }
        }

        std::vector<JunctionPoint> junctions;
        std::set<QKey> seenJunctions;

        for (auto& [key, segs] : endpointMap)
        {
            std::set<size_t> distinct(segs.begin(), segs.end());
            if (distinct.size() < 3)
            {
                continue;
            }
            if (seenJunctions.count(key))
            {
                continue;
            }
            seenJunctions.insert(key);

            JunctionPoint jp;
            bool found = false;
            for (size_t si2 : distinct)
            {
                if (found)
                {
                    break;
                }
                for (const auto& cp : this->roadSegments[si2].controlPoints)
                {
                    if (quantise(cp.position.x) == key.ix && quantise(cp.position.z) == key.iz)
                    {
                        jp.worldPos = cp.position;
                        jp.worldPos.y = cp.smoothedHeight;
                        found = true;
                        break;
                    }
                }
            }

            jp.segIndices.assign(distinct.begin(), distinct.end());

            for (size_t si2 : distinct)
            {
                const RoadSegment& seg2 = this->roadSegments[si2];
                bool isStart = (quantise(seg2.controlPoints.front().position.x) == key.ix && quantise(seg2.controlPoints.front().position.z) == key.iz);
                Ogre::Vector3 other = isStart ? seg2.controlPoints.back().position : seg2.controlPoints.front().position;
                Ogre::Vector3 dir = other - jp.worldPos;
                dir.y = 0.0f;
                if (dir.squaredLength() > 1e-6f)
                {
                    dir.normalise();
                }
                jp.armDirs.push_back(dir);
                jp.armTrimDists.push_back(baseTrimDist);
            }

            const size_t nArms = jp.armDirs.size();
            if (nArms >= 2)
            {
                std::vector<std::pair<float, size_t>> angleIdx;
                angleIdx.reserve(nArms);
                for (size_t ai = 0; ai < nArms; ++ai)
                {
                    float ang = std::atan2(jp.armDirs[ai].z, jp.armDirs[ai].x);
                    angleIdx.push_back({ang, ai});
                }
                std::sort(angleIdx.begin(), angleIdx.end());

                for (size_t k = 0; k < nArms; ++k)
                {
                    const size_t ai = angleIdx[k].second;
                    const size_t kPrev = (k + nArms - 1) % nArms;
                    const size_t kNext = (k + 1) % nArms;

                    float gapPrev = angleIdx[k].first - angleIdx[kPrev].first;
                    if (gapPrev <= 0.0f)
                    {
                        gapPrev += Ogre::Math::TWO_PI;
                    }
                    float gapNext = angleIdx[kNext].first - angleIdx[k].first;
                    if (gapNext <= 0.0f)
                    {
                        gapNext += Ogre::Math::TWO_PI;
                    }

                    const float minGap = std::min(gapPrev, gapNext);
                    float safeDist = totalHalfW / std::max(0.01f, std::tan(minGap * 0.5f));
                    safeDist = Ogre::Math::Clamp(safeDist * 1.1f, baseTrimDist, totalHalfW * 6.0f);
                    jp.armTrimDists[ai] = safeDist;
                }
            }

            junctions.push_back(jp);
        }

        std::map<QKey, size_t> junctionByKey;
        for (size_t ji = 0; ji < junctions.size(); ++ji)
        {
            QKey k{quantise(junctions[ji].worldPos.x), quantise(junctions[ji].worldPos.z)};
            junctionByKey[k] = ji;
        }

        auto findArmIdx = [&](size_t ji, const Ogre::Vector3& outwardDir) -> int
        {
            float bestDot = -2.0f;
            int bestIdx = 0;
            for (size_t ai = 0; ai < junctions[ji].armDirs.size(); ++ai)
            {
                float dot = outwardDir.dotProduct(junctions[ji].armDirs[ai]);
                if (dot > bestDot)
                {
                    bestDot = dot;
                    bestIdx = static_cast<int>(ai);
                }
            }
            return bestIdx;
        };

        auto storePatchCorners = [&](size_t ji, const Ogre::Vector3& boundaryPosXZ, const Ogre::Vector3& armDirAtBoundary, Ogre::Real boundaryHeight)
        {
            Ogre::Vector3 up = Ogre::Vector3::UNIT_Y;
            if (this->adaptToGround->getBool())
            {
                const Ogre::Vector3 worldPos(boundaryPosXZ.x, boundaryHeight, boundaryPosXZ.z);
                if (worldPos.y > 50.0f && worldPos.squaredLength() > 2500.0f)
                {
                    Ogre::Vector3 pn = worldPos.normalisedCopy();
                    if (pn.dotProduct(Ogre::Vector3::UNIT_Y) > 0.05f)
                    {
                        up = pn;
                    }
                }
            }

            Ogre::Vector3 perp = up.crossProduct(armDirAtBoundary);
            if (perp.squaredLength() < 1e-6f)
            {
                perp = Ogre::Vector3::UNIT_X;
            }
            perp.normalise();

            const Ogre::Real worldY = boundaryHeight;

            junctions[ji].patchCorners.push_back(Ogre::Vector3(boundaryPosXZ.x + perp.x * totalHalfW, worldY + perp.y * totalHalfW, boundaryPosXZ.z + perp.z * totalHalfW));
            junctions[ji].patchCorners.push_back(Ogre::Vector3(boundaryPosXZ.x + perp.x * -totalHalfW, worldY + perp.y * -totalHalfW, boundaryPosXZ.z + perp.z * -totalHalfW));
            junctions[ji].patchCornersInner.push_back(Ogre::Vector3(boundaryPosXZ.x + perp.x * halfW, worldY + perp.y * halfW, boundaryPosXZ.z + perp.z * halfW));
            junctions[ji].patchCornersInner.push_back(Ogre::Vector3(boundaryPosXZ.x + perp.x * -halfW, worldY + perp.y * -halfW, boundaryPosXZ.z + perp.z * -halfW));
        };

        // ── Chain building (undirected graph walk, handles 2-way snap joins) ────
        std::map<QKey, std::vector<std::pair<size_t, bool>>> pointSegs; // bool = touches via FRONT
        for (size_t si = 0; si < this->roadSegments.size(); ++si)
        {
            const RoadSegment& seg = this->roadSegments[si];
            if (seg.controlPoints.size() < 2)
            {
                continue;
            }
            QKey kf{quantise(seg.controlPoints.front().position.x), quantise(seg.controlPoints.front().position.z)};
            QKey kb{quantise(seg.controlPoints.back().position.x), quantise(seg.controlPoints.back().position.z)};
            pointSegs[kf].push_back({si, true});
            pointSegs[kb].push_back({si, false});
        }

        auto distinctCountAt = [&](const QKey& k) -> size_t
        {
            auto it = pointSegs.find(k);
            if (it == pointSegs.end())
            {
                return 0;
            }
            std::set<size_t> distinctSegs;
            for (const auto& e : it->second)
            {
                distinctSegs.insert(e.first);
            }
            return distinctSegs.size();
        };

        std::vector<bool> processed(this->roadSegments.size(), false);

        for (size_t i = 0; i < this->roadSegments.size(); ++i)
        {
            if (processed[i])
            {
                continue;
            }

            std::vector<std::pair<size_t, bool>> chainIndices;
            chainIndices.push_back({i, false});
            processed[i] = true;

            bool closedLoop = false;

            // ── Extend forward from the chain's tail ───────────────────────────
            {
                bool extending = true;
                while (extending)
                {
                    extending = false;

                    const RoadSegment& tailSeg = this->roadSegments[chainIndices.back().first];
                    const bool tailReversed = chainIndices.back().second;
                    const Ogre::Vector3 tailPos = tailReversed ? tailSeg.controlPoints.front().position : tailSeg.controlPoints.back().position;
                    QKey tailKey{quantise(tailPos.x), quantise(tailPos.z)};

                    if (distinctCountAt(tailKey) >= 3)
                    {
                        break;
                    }

                    const RoadSegment& headSeg0 = this->roadSegments[chainIndices.front().first];
                    const bool headReversed0 = chainIndices.front().second;
                    const Ogre::Vector3 headPos0 = headReversed0 ? headSeg0.controlPoints.back().position : headSeg0.controlPoints.front().position;
                    if (chainIndices.size() >= 2 && tailPos.squaredDistance(headPos0) < 0.01f)
                    {
                        closedLoop = true;
                        break;
                    }

                    auto it = pointSegs.find(tailKey);
                    if (it == pointSegs.end())
                    {
                        break;
                    }

                    for (const auto& entry : it->second)
                    {
                        const size_t nextIdx = entry.first;
                        const bool nextTouchesViaFront = entry.second;

                        if (processed[nextIdx])
                        {
                            continue;
                        }

                        const bool nextReversed = !nextTouchesViaFront;
                        chainIndices.push_back({nextIdx, nextReversed});
                        processed[nextIdx] = true;
                        extending = true;
                        break;
                    }
                }
            }

            // ── Extend backward from the chain's head ───────────────────────────
            if (!closedLoop)
            {
                bool extending = true;
                while (extending)
                {
                    extending = false;

                    const RoadSegment& headSeg = this->roadSegments[chainIndices.front().first];
                    const bool headReversed = chainIndices.front().second;
                    const Ogre::Vector3 headPos = headReversed ? headSeg.controlPoints.back().position : headSeg.controlPoints.front().position;
                    QKey headKey{quantise(headPos.x), quantise(headPos.z)};

                    if (distinctCountAt(headKey) >= 3)
                    {
                        break;
                    }

                    const RoadSegment& tailSeg0 = this->roadSegments[chainIndices.back().first];
                    const bool tailReversed0 = chainIndices.back().second;
                    const Ogre::Vector3 tailPos0 = tailReversed0 ? tailSeg0.controlPoints.front().position : tailSeg0.controlPoints.back().position;
                    if (chainIndices.size() >= 2 && headPos.squaredDistance(tailPos0) < 0.01f)
                    {
                        closedLoop = true;
                        break;
                    }

                    auto it = pointSegs.find(headKey);
                    if (it == pointSegs.end())
                    {
                        break;
                    }

                    for (const auto& entry : it->second)
                    {
                        const size_t nextIdx = entry.first;
                        const bool nextTouchesViaFront = entry.second;

                        if (processed[nextIdx])
                        {
                            continue;
                        }

                        const bool nextReversed = nextTouchesViaFront;
                        chainIndices.insert(chainIndices.begin(), {nextIdx, nextReversed});
                        processed[nextIdx] = true;
                        extending = true;
                        break;
                    }
                }
            }

            // ── Step 2: Collect waypoints (respecting per-segment reversal) ─────
            std::vector<RoadControlPoint> chainWaypoints;
            for (size_t ci = 0; ci < chainIndices.size(); ++ci)
            {
                const RoadSegment& seg = this->roadSegments[chainIndices[ci].first];
                const bool reversed = chainIndices[ci].second;

                if (false == reversed)
                {
                    for (size_t pi = 0; pi < seg.controlPoints.size(); ++pi)
                    {
                        const RoadControlPoint& cp = seg.controlPoints[pi];
                        if (false == chainWaypoints.empty() && chainWaypoints.back().position.squaredDistance(cp.position) < 0.0001f)
                        {
                            continue;
                        }
                        chainWaypoints.push_back(cp);
                    }
                }
                else
                {
                    for (size_t pi = seg.controlPoints.size(); pi-- > 0;)
                    {
                        const RoadControlPoint& cp = seg.controlPoints[pi];
                        if (false == chainWaypoints.empty() && chainWaypoints.back().position.squaredDistance(cp.position) < 0.0001f)
                        {
                            continue;
                        }
                        chainWaypoints.push_back(cp);
                    }
                }
            }

            const bool isClosed = closedLoop || ((chainWaypoints.size() >= 3) && (chainWaypoints.front().position.squaredDistance(chainWaypoints.back().position) < 0.01f));

            // ── Step 3: Build final path ───────────────────────────────────────
            std::vector<RoadControlPoint> finalPath;

            if (chainWaypoints.size() >= 3)
            {
                const int subdivisions = this->curveSubdivisions->getInt();
                std::vector<RoadControlPoint> densePath;
                densePath.reserve((chainWaypoints.size() - 1) * static_cast<size_t>(subdivisions) + 1);

                for (size_t pi = 0; pi < chainWaypoints.size() - 1; ++pi)
                {
                    for (int j = 0; j < subdivisions; ++j)
                    {
                        Ogre::Real t = static_cast<Ogre::Real>(j) / subdivisions;
                        Ogre::Real globalT = static_cast<Ogre::Real>(pi) + t;
                        RoadControlPoint cp;
                        cp.position = this->evaluateCatmullRom(chainWaypoints, globalT);
                        cp.position.y = 0.0f;

                        if (pi == 0 && j == 0)
                        {
                            cp.groundHeight = chainWaypoints.front().smoothedHeight;
                        }
                        else
                        {
                            cp.groundHeight = this->getGroundHeightCached(cp.position);
                        }

                        cp.smoothedHeight = cp.groundHeight;
                        cp.bankingAngle = 0.0f;
                        cp.distFromStart = 0.0f;
                        densePath.push_back(cp);
                    }
                }
                RoadControlPoint lastCp = chainWaypoints.back();
                lastCp.position.y = 0.0f;
                densePath.push_back(lastCp);

                // Reparametrize the dense (unevenly-spaced-in-arc-
                // length) Catmull-Rom samples to UNIFORM arc-length spacing.
                // This is what fixes the texture stretching/compression on
                // curves -- confirmed by the [UVDEBUG] log showing
                // stepFromPrev varying ~2.4 to ~6.8 on a curved chain vs.
                // perfectly constant ~2.02 on a straight one. The curve's
                // visual SHAPE is unchanged (still follows the exact same
                // dense samples); only the point spacing along it is now
                // even. terrainSampleInterval is reused as the target
                // spacing -- it already means exactly "meters between
                // samples along the road" elsewhere in this file.
                finalPath = this->resamplePathUniformly(densePath, std::max(0.5f, this->terrainSampleInterval->getReal()));
            }
            else
            {
                finalPath = this->subdivideWithHeightInterpolation(chainWaypoints);
            }

            // ── Step 4: Height smoothing ───────────────────────────────────────
            this->smoothHeightTransitions(finalPath);

            // ── Step 5: Banking ────────────────────────────────────────────────
            if (this->enableBanking->getBool())
            {
                for (size_t pi = 0; pi < finalPath.size(); ++pi)
                {
                    if (pi > 0 && pi < finalPath.size() - 1)
                    {
                        finalPath[pi].bankingAngle = this->calculateBanking(finalPath[pi - 1].position, finalPath[pi].position, finalPath[pi + 1].position);
                    }
                    else
                    {
                        finalPath[pi].bankingAngle = 0.0f;
                    }
                }
            }

            // ── Step 6: UV distance ────────────────────────────────────────────
            Ogre::Real accumDist = 0.0f;
            for (size_t pi = 0; pi < finalPath.size(); ++pi)
            {
                if (pi > 0)
                {
                    accumDist += finalPath[pi].position.distance(finalPath[pi - 1].position);
                }
                finalPath[pi].distFromStart = accumDist;
            }

            // ── Step 7: Trim front at junction ────────────────────────────────
            bool trimmedFrontAtJunction = false;
            bool trimmedBackAtJunction = false;
            {
                {
                    QKey frontKey{quantise(chainWaypoints.front().position.x), quantise(chainWaypoints.front().position.z)};
                    auto it = junctionByKey.find(frontKey);
                    if (it != junctionByKey.end())
                    {
                        const size_t ji = it->second;
                        trimmedFrontAtJunction = true;
                        Ogre::Vector3 outDir = (chainWaypoints.size() >= 2) ? (chainWaypoints[1].position - chainWaypoints.front().position) : (chainWaypoints.back().position - chainWaypoints.front().position);
                        outDir.y = 0.0f;
                        if (outDir.squaredLength() > 1e-6f)
                        {
                            outDir.normalise();
                        }
                        const int ai = findArmIdx(ji, outDir);
                        const Ogre::Real myTrimDist = junctions[ji].armTrimDists[ai];
                        const Ogre::Vector3 jXZ(junctions[ji].worldPos.x, 0.0f, junctions[ji].worldPos.z);

                        while (finalPath.size() > 2)
                        {
                            Ogre::Vector3 p(finalPath.front().position.x, 0.0f, finalPath.front().position.z);
                            if (p.distance(jXZ) < myTrimDist)
                            {
                                finalPath.erase(finalPath.begin());
                            }
                            else
                            {
                                break;
                            }
                        }
                        if (finalPath.size() >= 2)
                        {
                            const Ogre::Vector3 firstXZ(finalPath.front().position.x, 0.0f, finalPath.front().position.z);
                            const float d = firstXZ.distance(jXZ);
                            if (d > myTrimDist * 1.001f)
                            {
                                const Ogre::Vector3 toJ = (jXZ - firstXZ).normalisedCopy();
                                const Ogre::Vector3 bnd = firstXZ + toJ * (d - myTrimDist);
                                RoadControlPoint bp;
                                bp.position = bnd;
                                bp.position.y = 0.0f;
                                bp.groundHeight = this->getGroundHeightCached(bp.position);
                                bp.smoothedHeight = bp.groundHeight;
                                bp.bankingAngle = finalPath.front().bankingAngle;
                                bp.distFromStart = 0.0f;
                            }
                            Ogre::Vector3 armDir = finalPath[1].position - finalPath[0].position;
                            armDir.y = 0.0f;
                            if (armDir.squaredLength() > 1e-6f)
                            {
                                armDir.normalise();
                            }
                            storePatchCorners(ji, finalPath[0].position, armDir, finalPath[0].smoothedHeight);
                        }
                    }
                }

                // ── Step 7b: Trim back at junction ────────────────────────────
                {
                    QKey backKey{quantise(chainWaypoints.back().position.x), quantise(chainWaypoints.back().position.z)};
                    auto it = junctionByKey.find(backKey);
                    if (it != junctionByKey.end())
                    {
                        const size_t ji = it->second;
                        trimmedBackAtJunction = true;
                        const size_t cwSize = chainWaypoints.size();
                        Ogre::Vector3 outDir = (cwSize >= 2) ? (chainWaypoints[cwSize - 2].position - chainWaypoints.back().position) : (chainWaypoints.front().position - chainWaypoints.back().position);
                        outDir.y = 0.0f;
                        if (outDir.squaredLength() > 1e-6f)
                        {
                            outDir.normalise();
                        }
                        const int ai = findArmIdx(ji, outDir);
                        const Ogre::Real myTrimDist = junctions[ji].armTrimDists[ai];
                        const Ogre::Vector3 jXZ(junctions[ji].worldPos.x, 0.0f, junctions[ji].worldPos.z);

                        while (finalPath.size() > 2)
                        {
                            Ogre::Vector3 p(finalPath.back().position.x, 0.0f, finalPath.back().position.z);
                            if (p.distance(jXZ) < myTrimDist)
                            {
                                finalPath.pop_back();
                            }
                            else
                            {
                                break;
                            }
                        }
                        if (finalPath.size() >= 2)
                        {
                            const Ogre::Vector3 backXZ(finalPath.back().position.x, 0.0f, finalPath.back().position.z);
                            const float d = backXZ.distance(jXZ);
                            if (d > myTrimDist * 1.001f)
                            {
                                const Ogre::Vector3 toJ = (jXZ - backXZ).normalisedCopy();
                                const Ogre::Vector3 bnd = backXZ + toJ * (d - myTrimDist);
                                RoadControlPoint bp;
                                bp.position = bnd;
                                bp.position.y = 0.0f;
                                bp.groundHeight = this->getGroundHeightCached(bp.position);
                                bp.smoothedHeight = bp.groundHeight;
                                bp.bankingAngle = finalPath.back().bankingAngle;
                                bp.distFromStart = finalPath.back().distFromStart + (d - myTrimDist);
                            }
                            const int last2 = static_cast<int>(finalPath.size()) - 1;
                            Ogre::Vector3 armDir = finalPath[last2 - 1].position - finalPath[last2].position;
                            armDir.y = 0.0f;
                            if (armDir.squaredLength() > 1e-6f)
                            {
                                armDir.normalise();
                            }
                            storePatchCorners(ji, finalPath[last2].position, armDir, finalPath[last2].smoothedHeight);
                        }
                    }
                }

                // Re-accumulate UV after trimming
                accumDist = 0.0f;
                for (size_t pi = 0; pi < finalPath.size(); ++pi)
                {
                    if (pi > 0)
                    {
                        accumDist += finalPath[pi].position.distance(finalPath[pi - 1].position);
                    }
                    finalPath[pi].distFromStart = accumDist;
                }
            }

            if (finalPath.size() < 2)
            {
                continue;
            }

            const bool renderClosed = isClosed && !(trimmedFrontAtJunction || trimmedBackAtJunction);

            // ── Step 8: Closed loop — remove duplicate endpoint ───────────────
            if (renderClosed && finalPath.size() >= 3)
            {
                finalPath.pop_back();
            }

            // ── Step 9: Transform to local space ──────────────────────────────
            std::vector<RoadControlPoint> localPath;
            localPath.reserve(finalPath.size());
            for (const auto& cp : finalPath)
            {
                RoadControlPoint lp;
                lp.position = cp.position - originToUse;
                lp.position.y = 0.0f;
                lp.groundHeight = cp.groundHeight - originToUse.y;
                lp.smoothedHeight = cp.smoothedHeight - originToUse.y;
                lp.bankingAngle = cp.bankingAngle;
                lp.distFromStart = cp.distFromStart;
                localPath.push_back(lp);
            }

            // ── Step 10: Generate road geometry ───────────────────────────────
            this->generateStraightRoad(localPath, renderClosed);
        }

        // ── Junction patches ──────────────────────────────────────────────────
        for (const JunctionPoint& jp : junctions)
        {
            this->generateJunctionPatch(jp, originToUse);
        }

        if (this->currentCenterVertexIndex > 0 || this->currentEdgeVertexIndex > 0 || this->currentJunctionVertexIndex > 0)
        {
            this->createRoadMesh();
        }
    }

    // ProceduralRoadComponent.cpp: replaces the whole function ProceduralRoadComponent::getGroundHeight
    // (anchor after: "bool ProceduralRoadComponent::raycastGround(...").

    Ogre::Real ProceduralRoadComponent::getGroundHeight(const Ogre::Vector3& position)
    {
        if (false == this->adaptToGround->getBool())
        {
            return position.y;
        }

        // Cast along the frame's DOWN direction instead of
        // world -Y.  For a road on the planet underside up = (0,-1,0)-ish, so the
        // ray starts BELOW the planet and fires upward into the underside surface
        // — the old NEGATIVE_UNIT_Y ray always hit the TOP hemisphere.
        const Ogre::Vector3 up = this->roadFrame * Ogre::Vector3::UNIT_Y;
        const Ogre::Vector3 worldXZ = this->roadFrame * Ogre::Vector3(position.x, 0.0f, position.z);

        // External ground source (planet surface): no raycast needed
        if (this->groundHeightProvider)
        {
            Ogre::Vector3 worldGround;
            if (true == this->groundHeightProvider(worldXZ, up, worldGround))
            {
                return up.dotProduct(worldGround) + this->heightOffset->getReal();
            }
        }

        const Ogre::Vector3 rayOrigin = worldXZ + up * 1000.0f;
        Ogre::Ray downRay(rayOrigin, -up);

        this->groundQuery->setRay(downRay);
        this->groundQuery->setSortByDistance(true);

        Ogre::Vector3 internalHitPoint = Ogre::Vector3::ZERO;
        Ogre::MovableObject* hitMovableObject = nullptr;
        Ogre::Real closestDistance = 0.0f;
        Ogre::Vector3 normal = Ogre::Vector3::ZERO;

        std::vector<Ogre::MovableObject*> excludeMovableObjects;
        if (this->roadItem)
        {
            excludeMovableObjects.emplace_back(this->roadItem);
        }
        if (this->previewItem)
        {
            excludeMovableObjects.emplace_back(this->previewItem);
        }

        bool hitFound = MathHelper::getInstance()->getRaycastFromPoint(this->groundQuery, AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera(), internalHitPoint, (size_t&)hitMovableObject, closestDistance, normal,
            &excludeMovableObjects, false);

        // Attention: the probe starts 1000 m above the point. Inside a closed level the closest hit from up there is the CEILING of the
        // ProceduralPlatformBoundaryComponent, so the object was built on the roof. When the hit is such a level boundary and lies clearly
        // above the placement height (the clicked hit height, or the origin for points that carry y = 0), probe again from just above
        // that height. Terrain and every other object keep the 1000 m probe, so hills higher than the origin are still found.
        if (true == hitFound && nullptr != hitMovableObject)
        {
            Ogre::Real referenceHeight = position.y;
            if (true == this->hasRoadOrigin)
            {
                referenceHeight = std::max(referenceHeight, this->roadOrigin.y);
            }
            const Ogre::Real headroom = 5.0f;

            bool hitIsLevelBoundary = false;
            const Ogre::Any& userAny = hitMovableObject->getUserObjectBindings().getUserAny();
            if (false == userAny.isEmpty())
            {
                GameObject* hitGameObject = nullptr;
                try
                {
                    hitGameObject = Ogre::any_cast<GameObject*>(userAny);
                }
                catch (Ogre::Exception&)
                {
                }

                if (nullptr != hitGameObject)
                {
                    for (const auto& component : *hitGameObject->getComponents())
                    {
                        if (std::get<COMPONENT>(component)->getClassName() == "ProceduralPlatformBoundaryComponent")
                        {
                            hitIsLevelBoundary = true;
                            break;
                        }
                    }
                }
            }

            if (true == hitIsLevelBoundary && up.dotProduct(internalHitPoint) > referenceHeight + headroom)
            {
                downRay = Ogre::Ray(worldXZ + up * (referenceHeight + headroom), -up);
                this->groundQuery->setRay(downRay);
                hitMovableObject = nullptr;
                hitFound = MathHelper::getInstance()->getRaycastFromPoint(this->groundQuery, AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera(), internalHitPoint, (size_t&)hitMovableObject, closestDistance, normal,
                    &excludeMovableObjects, false);
            }
        }

        if (hitFound && hitMovableObject != nullptr)
        {
            // LOCAL height = signed distance of the hit point
            // along the frame's up axis (pure rotation -> no origin term needed).
            // With identity frame: up.dot(hp) == hp.y — identical to the old code.
            return up.dotProduct(internalHitPoint) + this->heightOffset->getReal();
        }

        // Fallback plane through the world origin with normal
        // 'up' — the direct generalization of the old groundPlane(UNIT_Y, 0).
        Ogre::Plane framePlane(up, 0.0f);
        std::pair<bool, Ogre::Real> planeResult = downRay.intersects(framePlane);
        if (planeResult.first && planeResult.second > 0.0f)
        {
            const Ogre::Vector3 p = downRay.getPoint(planeResult.second);
            return up.dotProduct(p) + this->heightOffset->getReal();
        }

        return position.y + this->heightOffset->getReal();
    }

    void ProceduralRoadComponent::setGroundHeightProvider(std::function<bool(const Ogre::Vector3& linePoint, const Ogre::Vector3& up, Ogre::Vector3& outWorldGround)> provider)
    {
        this->groundHeightProvider = provider;
        // Heights from another source than before: cached raycast heights are no longer valid
        this->invalidateGroundHeightCache();
    }

    bool ProceduralRoadComponent::raycastGround(Ogre::Real screenX, Ogre::Real screenY, Ogre::Vector3& hitPosition)
    {
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        if (nullptr == camera)
        {
            return false;
        }

        const OIS::MouseState& ms = NOWA::InputDeviceCore::getSingletonPtr()->getMouse()->getMouseState();

        Ogre::Vector3 internalHitPoint = Ogre::Vector3::ZERO;
        Ogre::MovableObject* hitMovableObject = nullptr;
        Ogre::Real closestDistance = 0.0f;
        Ogre::Vector3 normal = Ogre::Vector3::ZERO;

        std::vector<Ogre::MovableObject*> excludeMovableObjects;
        if (this->roadItem)
        {
            excludeMovableObjects.emplace_back(this->roadItem);
        }
        if (this->previewItem)
        {
            excludeMovableObjects.emplace_back(this->previewItem);
        }

        bool hitFound = MathHelper::getInstance()->getRaycastFromPoint(ms.X.abs, ms.Y.abs, camera, Core::getSingletonPtr()->getOgreRenderWindow(), this->groundQuery, internalHitPoint, (size_t&)hitMovableObject, closestDistance, normal,
            &excludeMovableObjects, false);

        if (hitFound && hitMovableObject != nullptr)
        {
            hitPosition = internalHitPoint;
            return true;
        }

        Ogre::Ray ray = camera->getCameraToViewportRay(screenX, screenY);
        // Fallback plane in the road frame (through the
        // world origin, normal = frame up) — identical to groundPlane(UNIT_Y, 0)
        // when roadFrame == IDENTITY, but reachable when drawing on the underside.
        Ogre::Plane framePlane(this->roadFrame * Ogre::Vector3::UNIT_Y, 0.0f);
        std::pair<bool, Ogre::Real> result = ray.intersects(framePlane);
        if (result.first && result.second > 0.0f)
        {
            hitPosition = ray.getPoint(result.second);
            return true;
        }

        return false;
    }

    ///////////////////////////////////////////////////////////////////////////
    // subdivideForTerrain - Inserts intermediate points along a path
    //      so the road follows terrain undulations
    ///////////////////////////////////////////////////////////////////////////

    std::vector<ProceduralRoadComponent::RoadControlPoint> ProceduralRoadComponent::subdivideForTerrain(const std::vector<RoadControlPoint>& points)
    {
        if (points.size() < 2)
        {
            return points;
        }

        std::vector<RoadControlPoint> result;
        Ogre::Real interval = this->terrainSampleInterval->getReal();
        if (interval < 0.5f)
        {
            interval = 0.5f;
        }

        for (size_t i = 0; i < points.size() - 1; ++i)
        {
            const RoadControlPoint& p0 = points[i];
            const RoadControlPoint& p1 = points[i + 1];

            Ogre::Real segLength = p0.position.distance(p1.position);
            int numSamples = std::max(2, static_cast<int>(segLength / interval) + 1);

            for (int j = 0; j < numSamples; ++j)
            {
                // Skip last sample on non-final segments (next segment starts with it)
                if (i < points.size() - 2 && j == numSamples - 1)
                {
                    continue;
                }

                Ogre::Real t = static_cast<Ogre::Real>(j) / (numSamples - 1);

                RoadControlPoint cp;
                cp.position = p0.position * (1.0f - t) + p1.position * t;
                cp.position.y = 0.0f;

                // Preserve original endpoint heights, only raycast intermediate points
                if (j == 0)
                {
                    // First point - use original height
                    cp.groundHeight = p0.groundHeight;
                    cp.smoothedHeight = p0.smoothedHeight;
                }
                else if (j == numSamples - 1 && i == points.size() - 2)
                {
                    // Last point of last segment - use original height
                    cp.groundHeight = p1.groundHeight;
                    cp.smoothedHeight = p1.smoothedHeight;
                }
                else
                {
                    // Intermediate point - raycast for terrain following
                    cp.groundHeight = this->getGroundHeightCached(cp.position);
                    cp.smoothedHeight = cp.groundHeight;
                }

                cp.bankingAngle = 0.0f;
                cp.distFromStart = 0.0f; // Will be computed later
                result.push_back(cp);
            }
        }

        // Add final point
        RoadControlPoint lastCp;
        lastCp.position = points.back().position;
        lastCp.position.y = 0.0f;
        lastCp.groundHeight = points.back().groundHeight;
        lastCp.smoothedHeight = points.back().smoothedHeight;
        lastCp.bankingAngle = 0.0f;
        lastCp.distFromStart = 0.0f;
        result.push_back(lastCp);

        return result;
    }

    ///////////////////////////////////////////////////////////////////////////
    // generateStraightRoad - With curb geometry
    //
    // Cross-section (when curbHeight > 0):
    //
    //   outerL_top ---- curbL_top    cL ---- cR    curbR_top ---- outerR_top
    //       |                |                        |                |
    //   outerL_bot ----  (road edge)    CENTER    (road edge) ---- outerR_bot
    //
    //   Left outer   Left curb   Left inner  |  Right inner  Right curb  Right outer
    //     wall       top surface    wall      |     wall     top surface    wall
    //
    // When curbHeight == 0: just flat edge strips (like original)
    ///////////////////////////////////////////////////////////////////////////

    void ProceduralRoadComponent::generateStraightRoad(const std::vector<RoadControlPoint>& points, bool isClosed)
    {
        if (points.size() < 2)
        {
            return;
        }

        // Pre-compute shared miter data for all styles
        std::vector<PointData> miterData = this->computeMiterData(points, isClosed);

        RoadStyle style = this->getRoadStyleEnum();

        switch (style)
        {
        case RoadStyle::PAVED:
            this->generatePavedRoad(points, miterData);
            break;
        case RoadStyle::HIGHWAY:
            this->generateHighwayRoad(points, miterData);
            break;
        case RoadStyle::TRAIL:
            this->generateTrailRoad(points, miterData);
            break;
        case RoadStyle::DIRT:
            this->generateDirtRoad(points, miterData);
            break;
        case RoadStyle::COBBLESTONE:
            this->generateCobblestoneRoad(points, miterData);
            break;
        default:
            this->generatePavedRoad(points, miterData);
            break;
        }

        // For closed loops: generate the final closing quad from last point back to first
        if (isClosed && points.size() >= 3)
        {
            const size_t last = points.size() - 1;
            // Reuse the existing per-style generation for the seam quad
            // by calling the same quad generation as in the main loop
            // using miterData[last] and miterData[0]
            this->generateSeamQuad(points, miterData, last, 0);
        }
    }

    void ProceduralRoadComponent::addRoadQuad(const Ogre::Vector3& v0, const Ogre::Vector3& v1, const Ogre::Vector3& v2, const Ogre::Vector3& v3, const Ogre::Vector3& normal, Ogre::Real u0, Ogre::Real u1, Ogre::Real v0Val, Ogre::Real v1Val,
        bool isCenter)
    {
        std::vector<float>& verts = isCenter ? this->centerVertices : this->edgeVertices;
        std::vector<Ogre::uint32>& inds = isCenter ? this->centerIndices : this->edgeIndices;
        Ogre::uint32& currentIdx = isCenter ? this->currentCenterVertexIndex : this->currentEdgeVertexIndex;

        // Compute face normal from default winding (0-1-2)
        Ogre::Vector3 edge1 = v1 - v0;
        Ogre::Vector3 edge2 = v2 - v0;
        Ogre::Vector3 triNormal = edge1.crossProduct(edge2);

        // Determine if we need to flip winding
        // If triNormal agrees with hint normal -> default winding is correct
        // If triNormal opposes hint normal -> flip winding
        bool flipWinding = false;
        if (triNormal.squaredLength() > 0.0001f)
        {
            triNormal.normalise();
            if (triNormal.dotProduct(normal) < 0.0f)
            {
                flipWinding = true;
                triNormal = -triNormal; // Flip so we store the correct normal
            }
        }
        else
        {
            triNormal = normal; // Degenerate quad, use hint
        }

        // Vertex format: position (3) + normal (3) + UV (2) = 8 floats
        auto addVertex = [&](const Ogre::Vector3& pos, Ogre::Real u, Ogre::Real v)
        {
            verts.push_back(pos.x);
            verts.push_back(pos.y);
            verts.push_back(pos.z);
            verts.push_back(triNormal.x);
            verts.push_back(triNormal.y);
            verts.push_back(triNormal.z);
            verts.push_back(u);
            verts.push_back(v);
        };

        Ogre::uint32 baseIdx = currentIdx;
        addVertex(v0, u0, v0Val);
        addVertex(v1, u1, v0Val);
        addVertex(v2, u1, v1Val);
        addVertex(v3, u0, v1Val);

        if (false == flipWinding)
        {
            // Default winding (CCW in this vertex layout)
            inds.push_back(baseIdx + 0);
            inds.push_back(baseIdx + 1);
            inds.push_back(baseIdx + 2);

            inds.push_back(baseIdx + 0);
            inds.push_back(baseIdx + 2);
            inds.push_back(baseIdx + 3);
        }
        else
        {
            // Flipped winding
            inds.push_back(baseIdx + 0);
            inds.push_back(baseIdx + 2);
            inds.push_back(baseIdx + 1);

            inds.push_back(baseIdx + 0);
            inds.push_back(baseIdx + 3);
            inds.push_back(baseIdx + 2);
        }

        currentIdx += 4;
    }

    void ProceduralRoadComponent::generateSeamQuad(const std::vector<RoadControlPoint>& points, const std::vector<PointData>& miterData, size_t idxA, size_t idxB)
    {
        const RoadControlPoint& p0 = points[idxA];
        const RoadControlPoint& p1 = points[idxB];

        if (p0.position.distance(p1.position) < 0.001f)
        {
            return;
        }

        const Ogre::Real halfWidth = this->roadWidth->getReal() * 0.5f;
        const Ogre::Real edgeW = this->edgeWidth->getReal();
        const Ogre::Real curbH = this->curbHeight->getReal();
        const Ogre::Real totalHalfWidth = halfWidth + edgeW;

        const Ogre::Vector2 centerUV = this->centerUVTiling->getVector2();
        const Ogre::Vector2 edgeUV = this->edgeUVTiling->getVector2();

        const Ogre::Vector3 perp0 = miterData[idxA].miterPerp;
        const Ogre::Real scale0 = miterData[idxA].miterScale;
        const Ogre::Vector3 perp1 = miterData[idxB].miterPerp;
        const Ogre::Real scale1 = miterData[idxB].miterScale;

        const Ogre::Vector3 segDir = (p1.position - p0.position).normalisedCopy();
        const Ogre::Quaternion bankRot0(Ogre::Radian(p0.bankingAngle), segDir);
        const Ogre::Quaternion bankRot1(Ogre::Radian(p1.bankingAngle), segDir);

        const Ogre::Vector3 base0 = p0.position + Ogre::Vector3(0, p0.smoothedHeight, 0);
        const Ogre::Vector3 base1 = p1.position + Ogre::Vector3(0, p1.smoothedHeight, 0);

        const Ogre::Vector3 cL0 = base0 + bankRot0 * (perp0 * (-halfWidth * scale0));
        const Ogre::Vector3 cR0 = base0 + bankRot0 * (perp0 * (halfWidth * scale0));
        const Ogre::Vector3 cL1 = base1 + bankRot1 * (perp1 * (-halfWidth * scale1));
        const Ogre::Vector3 cR1 = base1 + bankRot1 * (perp1 * (halfWidth * scale1));

        const Ogre::Real v0 = p0.distFromStart / std::max(centerUV.y, 0.001f);
        const Ogre::Real v1 = p1.distFromStart / std::max(centerUV.y, 0.001f);
        const Ogre::Real ev0 = p0.distFromStart / std::max(edgeUV.y, 0.001f);
        const Ogre::Real ev1 = p1.distFromStart / std::max(edgeUV.y, 0.001f);

        // Center surface
        this->addRoadQuad(cL0, cR0, cR1, cL1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, v0, v1, true);

        const RoadStyle style = this->getRoadStyleEnum();

        if (curbH > 0.001f && (style == RoadStyle::PAVED || style == RoadStyle::COBBLESTONE || style == RoadStyle::HIGHWAY))
        {
            const Ogre::Vector3 curbL0_top = cL0 + Ogre::Vector3(0, curbH, 0);
            const Ogre::Vector3 curbR0_top = cR0 + Ogre::Vector3(0, curbH, 0);
            const Ogre::Vector3 curbL1_top = cL1 + Ogre::Vector3(0, curbH, 0);
            const Ogre::Vector3 curbR1_top = cR1 + Ogre::Vector3(0, curbH, 0);

            const Ogre::Vector3 eL0_top = base0 + bankRot0 * (perp0 * (-totalHalfWidth * scale0)) + Ogre::Vector3(0, curbH, 0);
            const Ogre::Vector3 eR0_top = base0 + bankRot0 * (perp0 * (totalHalfWidth * scale0)) + Ogre::Vector3(0, curbH, 0);
            const Ogre::Vector3 eL1_top = base1 + bankRot1 * (perp1 * (-totalHalfWidth * scale1)) + Ogre::Vector3(0, curbH, 0);
            const Ogre::Vector3 eR1_top = base1 + bankRot1 * (perp1 * (totalHalfWidth * scale1)) + Ogre::Vector3(0, curbH, 0);

            const Ogre::Vector3 eL0_bot = base0 + bankRot0 * (perp0 * (-totalHalfWidth * scale0));
            const Ogre::Vector3 eR0_bot = base0 + bankRot0 * (perp0 * (totalHalfWidth * scale0));
            const Ogre::Vector3 eL1_bot = base1 + bankRot1 * (perp1 * (-totalHalfWidth * scale1));
            const Ogre::Vector3 eR1_bot = base1 + bankRot1 * (perp1 * (totalHalfWidth * scale1));

            // Left: inner wall, top, outer wall
            this->addRoadQuad(cL0, curbL0_top, curbL1_top, cL1, perp0, 0.0f, curbH, ev0, ev1, false);
            this->addRoadQuad(curbL0_top, eL0_top, eL1_top, curbL1_top, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);
            this->addRoadQuad(eL0_top, eL0_bot, eL1_bot, eL1_top, -perp0, 0.0f, curbH, ev0, ev1, false);

            // Right: inner wall, top, outer wall
            this->addRoadQuad(curbR0_top, cR0, cR1, curbR1_top, -perp0, 0.0f, curbH, ev0, ev1, false);
            this->addRoadQuad(eR0_top, curbR0_top, curbR1_top, eR1_top, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);
            this->addRoadQuad(eR0_bot, eR0_top, eR1_top, eR1_bot, perp0, 0.0f, curbH, ev0, ev1, false);
        }
        else
        {
            // Flat edge strips (trail, dirt, or no curb)
            const Ogre::Vector3 flatEL0 = base0 + bankRot0 * (perp0 * (-totalHalfWidth * scale0));
            const Ogre::Vector3 flatEL1 = base1 + bankRot1 * (perp1 * (-totalHalfWidth * scale1));
            const Ogre::Vector3 flatER0 = base0 + bankRot0 * (perp0 * (totalHalfWidth * scale0));
            const Ogre::Vector3 flatER1 = base1 + bankRot1 * (perp1 * (totalHalfWidth * scale1));

            this->addRoadQuad(flatEL0, cL0, cL1, flatEL1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);
            this->addRoadQuad(cR0, flatER0, flatER1, cR1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);
        }
    }

    void ProceduralRoadComponent::generateCurvedRoad(const std::vector<RoadControlPoint>& points, Ogre::Real curvature)
    {
        if (points.size() < 2)
        {
            return;
        }

        // Generate smooth curve points using spline interpolation
        int subdivisions = this->curveSubdivisions->getInt();
        std::vector<Ogre::Vector3> curvePoints = this->generateCurvePoints(points, subdivisions);

        // Create control points for the curved path with terrain sampling in WORLD space
        std::vector<RoadControlPoint> curvedControlPoints;
        for (const auto& pos : curvePoints)
        {
            RoadControlPoint cp;
            cp.position = pos;
            cp.position.y = 0.0f;
            // NOTE: Heights should already be computed before local-space transform.
            // If called after transform, these heights will be wrong.
            // The improved rebuildMesh handles this correctly by pre-computing heights.
            cp.groundHeight = pos.y; // Use pre-computed Y if available
            cp.smoothedHeight = cp.groundHeight;
            curvedControlPoints.push_back(cp);
        }

        this->smoothHeightTransitions(curvedControlPoints);
        this->generateStraightRoad(curvedControlPoints);
    }

    ///////////////////////////////////////////////////////////////////////////
    // generateRoadSegment, generateCurvePoints, evaluateCatmullRom -
    //   UNCHANGED from original (kept for compatibility)
    ///////////////////////////////////////////////////////////////////////////

    void ProceduralRoadComponent::generateRoadSegment(const RoadSegment& segment)
    {
        if (segment.controlPoints.size() < 2)
        {
            return;
        }

        if (segment.isCurved)
        {
            this->generateCurvedRoad(segment.controlPoints, segment.curvature);
        }
        else
        {
            this->generateStraightRoad(segment.controlPoints);
        }
    }

    std::vector<Ogre::Vector3> ProceduralRoadComponent::generateCurvePoints(const std::vector<RoadControlPoint>& controlPoints, int subdivisions)
    {
        std::vector<Ogre::Vector3> result;

        if (controlPoints.size() < 2)
        {
            return result;
        }

        if (controlPoints.size() == 2)
        {
            for (int i = 0; i <= subdivisions; ++i)
            {
                Ogre::Real t = static_cast<Ogre::Real>(i) / subdivisions;
                result.push_back(controlPoints[0].position * (1.0f - t) + controlPoints[1].position * t);
            }
            return result;
        }

        for (size_t i = 0; i < controlPoints.size() - 1; ++i)
        {
            for (int j = 0; j < subdivisions; ++j)
            {
                Ogre::Real t = static_cast<Ogre::Real>(j) / subdivisions;
                Ogre::Vector3 point = this->evaluateCatmullRom(controlPoints, i + t);
                result.push_back(point);
            }
        }

        result.push_back(controlPoints.back().position);
        return result;
    }

    Ogre::Vector3 ProceduralRoadComponent::evaluateCatmullRom(const std::vector<RoadControlPoint>& points, Ogre::Real t)
    {
        int segment = static_cast<int>(t);
        Ogre::Real localT = t - segment;

        int p0 = Ogre::Math::Clamp(segment - 1, 0, static_cast<int>(points.size()) - 1);
        int p1 = Ogre::Math::Clamp(segment, 0, static_cast<int>(points.size()) - 1);
        int p2 = Ogre::Math::Clamp(segment + 1, 0, static_cast<int>(points.size()) - 1);
        int p3 = Ogre::Math::Clamp(segment + 2, 0, static_cast<int>(points.size()) - 1);

        Ogre::Vector3 v0 = points[p0].position;
        Ogre::Vector3 v1 = points[p1].position;
        Ogre::Vector3 v2 = points[p2].position;
        Ogre::Vector3 v3 = points[p3].position;

        Ogre::Real t2 = localT * localT;
        Ogre::Real t3 = t2 * localT;

        Ogre::Vector3 result = 0.5f * ((2.0f * v1) + (-v0 + v2) * localT + (2.0f * v0 - 5.0f * v1 + 4.0f * v2 - v3) * t2 + (-v0 + 3.0f * v1 - 3.0f * v2 + v3) * t3);

        return result;
    }

    ///////////////////////////////////////////////////////////////////////////
    // smoothHeightTransitions - Wider kernel, bidirectional gradient clamping
    ///////////////////////////////////////////////////////////////////////////

    void ProceduralRoadComponent::smoothHeightTransitions(std::vector<RoadControlPoint>& points)
    {
        if (points.size() < 3)
        {
            return;
        }

        Ogre::Real smoothing = this->smoothingFactor->getReal();
        Ogre::Real maxGrad = Ogre::Math::Tan(Ogre::Math::DegreesToRadians(this->maxGradient->getReal()));

        // ---- Chord-interpolation for over-steep segments -----------------------
        // When terrain drops faster than MaxGradient (steep cliffs on planets),
        // forward+backward clamping fight each other and leave the road hovering
        // in the air far above the cliff face.
        //
        // if the direct endpoint-to-endpoint gradient exceeds MaxGradient,
        // use straight-line (chord) height interpolation for all intermediate
        // points — the road becomes a natural bridge/overpass through the air.
        // MaxGradient still controls gentle slopes; steep cliffs get a bridge.
        {
            const Ogre::Real startH = points.front().groundHeight;
            const Ogre::Real endH = points.back().groundHeight;

            // Accumulate horizontal distances so we can lerp by arc-length
            std::vector<Ogre::Real> cumDist(points.size(), 0.f);
            for (size_t i = 1; i < points.size(); ++i)
            {
                const Ogre::Vector3 d = points[i].position - points[i - 1].position;
                cumDist[i] = cumDist[i - 1] + Ogre::Vector2(d.x, d.z).length();
            }
            const Ogre::Real totalHoriz = cumDist.back();
            const Ogre::Real heightDiff = std::abs(endH - startH);

            if (totalHoriz > 0.001f && maxGrad > 0.001f && heightDiff / totalHoriz > maxGrad)
            {
                // Gradient exceeds limit → bridge mode: chord interpolation
                for (size_t i = 1; i + 1 < points.size(); ++i)
                {
                    const Ogre::Real t = cumDist[i] / totalHoriz;
                    points[i].smoothedHeight = Ogre::Math::lerp(startH, endH, t);
                    // Pin groundHeight too so smoothing passes keep it
                    points[i].groundHeight = points[i].smoothedHeight;
                }
                return; // endpoints already pinned, no further smoothing needed
            }
        }

        // ---- Gaussian-weighted smoothing passes ----
        int smoothPasses = static_cast<int>(smoothing * 8.0f) + 1;

        for (int pass = 0; pass < smoothPasses; ++pass)
        {
            std::vector<Ogre::Real> newHeights(points.size());

            for (size_t i = 0; i < points.size(); ++i)
            {
                if (i == 0 || i == points.size() - 1)
                {
                    newHeights[i] = points[i].groundHeight;
                    continue;
                }

                const Ogre::Real weights[5] = {0.1f, 0.2f, 0.4f, 0.2f, 0.1f};
                Ogre::Real weightSum = 0.0f;
                Ogre::Real heightSum = 0.0f;

                for (int k = -2; k <= 2; ++k)
                {
                    int idx = Ogre::Math::Clamp(static_cast<int>(i) + k, 0, static_cast<int>(points.size()) - 1);
                    Ogre::Real w = weights[k + 2];
                    heightSum += points[idx].smoothedHeight * w;
                    weightSum += w;
                }

                newHeights[i] = Ogre::Math::lerp(points[i].groundHeight, heightSum / weightSum, smoothing);
            }

            for (size_t i = 1; i < points.size() - 1; ++i)
            {
                points[i].smoothedHeight = newHeights[i];
            }
        }

        // ---- Forward gradient clamping ----
        for (size_t i = 1; i < points.size(); ++i)
        {
            Ogre::Vector3 dir = points[i].position - points[i - 1].position;
            Ogre::Real horizontalDist = Ogre::Vector2(dir.x, dir.z).length();
            if (horizontalDist < 0.001f)
            {
                continue;
            }

            Ogre::Real heightDiff = points[i].smoothedHeight - points[i - 1].smoothedHeight;
            Ogre::Real maxHeightDiff = horizontalDist * maxGrad;

            if (heightDiff > maxHeightDiff)
            {
                points[i].smoothedHeight = points[i - 1].smoothedHeight + maxHeightDiff;
            }
            else if (heightDiff < -maxHeightDiff)
            {
                points[i].smoothedHeight = points[i - 1].smoothedHeight - maxHeightDiff;
            }
        }

        // ---- Backward gradient clamping (prevents kinks) ----
        for (int i = static_cast<int>(points.size()) - 2; i >= 0; --i)
        {
            Ogre::Vector3 dir = points[i + 1].position - points[i].position;
            Ogre::Real horizontalDist = Ogre::Vector2(dir.x, dir.z).length();
            if (horizontalDist < 0.001f)
            {
                continue;
            }

            Ogre::Real heightDiff = points[i].smoothedHeight - points[i + 1].smoothedHeight;
            Ogre::Real maxHeightDiff = horizontalDist * maxGrad;

            if (heightDiff > maxHeightDiff)
            {
                points[i].smoothedHeight = points[i + 1].smoothedHeight + maxHeightDiff;
            }
            else if (heightDiff < -maxHeightDiff)
            {
                points[i].smoothedHeight = points[i + 1].smoothedHeight - maxHeightDiff;
            }
        }

        // ---- Forward gradient clamping ----
        for (size_t i = 1; i < points.size(); ++i)
        {
            Ogre::Vector3 dir = points[i].position - points[i - 1].position;
            Ogre::Real horizontalDist = Ogre::Vector2(dir.x, dir.z).length();
            if (horizontalDist < 0.001f)
            {
                continue;
            }

            Ogre::Real heightDiff = points[i].smoothedHeight - points[i - 1].smoothedHeight;
            Ogre::Real maxHeightDiff = horizontalDist * maxGrad;

            if (heightDiff > maxHeightDiff)
            {
                points[i].smoothedHeight = points[i - 1].smoothedHeight + maxHeightDiff;
            }
            else if (heightDiff < -maxHeightDiff)
            {
                points[i].smoothedHeight = points[i - 1].smoothedHeight - maxHeightDiff;
            }
        }

        // ---- Backward gradient clamping (prevents kinks) ----
        for (int i = static_cast<int>(points.size()) - 2; i >= 0; --i)
        {
            Ogre::Vector3 dir = points[i + 1].position - points[i].position;
            Ogre::Real horizontalDist = Ogre::Vector2(dir.x, dir.z).length();
            if (horizontalDist < 0.001f)
            {
                continue;
            }

            Ogre::Real heightDiff = points[i].smoothedHeight - points[i + 1].smoothedHeight;
            Ogre::Real maxHeightDiff = horizontalDist * maxGrad;

            if (heightDiff > maxHeightDiff)
            {
                points[i].smoothedHeight = points[i + 1].smoothedHeight + maxHeightDiff;
            }
            else if (heightDiff < -maxHeightDiff)
            {
                points[i].smoothedHeight = points[i + 1].smoothedHeight - maxHeightDiff;
            }
        }
    }

    Ogre::Real ProceduralRoadComponent::calculateSmoothedHeight(const std::vector<RoadControlPoint>& points, int index)
    {
        if (index == 0 || index == static_cast<int>(points.size()) - 1)
        {
            return points[index].groundHeight;
        }

        Ogre::Real sum = points[index].groundHeight;
        int count = 1;

        if (index > 0)
        {
            sum += points[index - 1].groundHeight;
            count++;
        }
        if (index < static_cast<int>(points.size()) - 1)
        {
            sum += points[index + 1].groundHeight;
            count++;
        }

        return sum / count;
    }

    Ogre::Real ProceduralRoadComponent::calculateBanking(const Ogre::Vector3& p0, const Ogre::Vector3& p1, const Ogre::Vector3& p2)
    {
        Ogre::Vector3 dir1 = (p1 - p0).normalisedCopy();
        Ogre::Vector3 dir2 = (p2 - p1).normalisedCopy();

        Ogre::Real dot = Ogre::Math::Clamp(dir1.dotProduct(dir2), -1.0f, 1.0f);
        Ogre::Real angle = Ogre::Math::ACos(dot).valueDegrees();

        Ogre::Vector3 cross = dir1.crossProduct(dir2);
        Ogre::Real sign = cross.y > 0 ? 1.0f : -1.0f;

        Ogre::Real maxBank = Ogre::Math::DegreesToRadians(this->bankingAngle->getReal());
        Ogre::Real banking = sign * maxBank * (angle / 90.0f);

        return Ogre::Math::Clamp(banking, -maxBank, maxBank);
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Mesh Creation
    ///////////////////////////////////////////////////////////////////////////////////////////////

    bool ProceduralRoadComponent::convertToMeshApply(void)
    {
        // Validation 1: Check if we have a road at all
        if (this->roadSegments.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Cannot convert to mesh: No road segments exist! "
                                                                                "Create a road first before converting.");
            return false;
        }

        // Validation 2: Check if mesh was created
        if (nullptr == this->roadMesh || nullptr == this->roadItem)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Cannot convert to mesh: Road mesh not generated! "
                                                                                "The road may be in an invalid state.");
            return false;
        }

        // Validation 3: Verify mesh actually has geometry
        if (this->roadMesh->getNumSubMeshes() == 0)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Cannot convert to mesh: Mesh has no submeshes!");
            return false;
        }

        // Generate filename based on GameObject ID
        Ogre::String meshName = "Dungeon_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + ".mesh";

        // Ensure it has .mesh extension
        if (!Ogre::StringUtil::endsWith(meshName, ".mesh", true))
        {
            meshName += ".mesh";
        }

        // Full path to Procedural folder
        auto filePathNames = Core::getSingletonPtr()->getSectionPath("Procedural");

        if (true == filePathNames.empty())
        {
            return false;
        }
        Ogre::String fullPath = filePathNames[0] + "/" + meshName;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Converting procedural road to static mesh: " + meshName);
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Road has " + Ogre::StringConverter::toString(this->roadSegments.size()) + " segments");

        // Step 1: Export the mesh
        if (!this->exportMesh(fullPath))
        {
            return false;
        }

        // Step 2: Capture data needed for the delayed operation
        Ogre::String capturedMeshName = meshName;
        GameObjectPtr capturedGameObjectPtr = this->gameObjectPtr;
        unsigned int capturedComponentIndex = this->getIndex();

        // Store current datablocks to reapply them
        Ogre::String centerDbName = this->centerDatablock->getString();
        Ogre::String edgeDbName = this->edgeDatablock->getString();

        // Store GameObject position (important!)
        Ogre::Vector3 currentPosition = this->gameObjectPtr->getPosition();
        Ogre::Quaternion currentOrientation = this->gameObjectPtr->getOrientation();
        Ogre::Vector3 currentScale = this->gameObjectPtr->getScale();

        // Step 3: Schedule delayed conversion
        // We need a small delay to ensure the mesh file is fully written and available
        NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.5f));

        auto conversionFunction = [this, capturedMeshName, capturedGameObjectPtr, capturedComponentIndex, centerDbName, edgeDbName, currentPosition, currentOrientation, currentScale]()
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Loading converted mesh: " + capturedMeshName);

            // Load the exported mesh
            Ogre::MeshPtr loadedMesh;
            try
            {
                loadedMesh = Ogre::MeshManager::getSingleton().load(capturedMeshName, "Procedural");
            }
            catch (Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Failed to load exported mesh: " + e.getFullDescription());
                return;
            }

            if (loadedMesh.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Loaded mesh is null!");
                return;
            }

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Mesh loaded successfully: " + Ogre::StringConverter::toString(loadedMesh->getNumSubMeshes()) + " submeshes");

            // Create new Item from the loaded mesh on render thread
            Ogre::Item* newItem = nullptr;

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, capturedGameObjectPtr, loadedMesh, centerDbName, edgeDbName, &newItem]()
            {
                newItem = capturedGameObjectPtr->getSceneManager()->createItem(loadedMesh, (true == capturedGameObjectPtr->getSceneNode()->isStatic()) ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC);

                // Reapply datablocks
                if (newItem->getNumSubItems() >= 1 && !centerDbName.empty())
                {
                    Ogre::HlmsDatablock* centerDb = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(centerDbName);
                    if (nullptr != centerDb)
                    {
                        newItem->getSubItem(0)->setDatablock(centerDb);
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Applied center datablock: " + centerDbName);
                    }
                }

                if (newItem->getNumSubItems() >= 2)
                {
                    Ogre::String dbToUse = edgeDbName.empty() ? centerDbName : edgeDbName;
                    if (!dbToUse.empty())
                    {
                        Ogre::HlmsDatablock* edgeDb = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(dbToUse);
                        if (nullptr != edgeDb)
                        {
                            newItem->getSubItem(1)->setDatablock(edgeDb);
                            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Applied edge datablock: " + dbToUse);
                        }
                    }
                }

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Created new Item from exported mesh");
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralRoadComponent::convertToMesh_createItem");

            if (nullptr == newItem)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Failed to create Item from mesh!");
                return;
            }

            this->destroyPreviewMesh();
            this->destroyRoadMesh();

            // Update GameObject to use the new mesh
            // This will destroy the old procedural mesh and attach the new one
            // Assign the new mesh to GameObject - this preserves transform automatically
            if (false == capturedGameObjectPtr->assignMesh(newItem))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Failed to assign mesh to GameObject!");
                return;
            }

            // IMPORTANT: Restore the GameObject's transform
            // The init() might have changed it, so we restore the original position
            capturedGameObjectPtr->getSceneNode()->setPosition(currentPosition);
            capturedGameObjectPtr->getSceneNode()->setOrientation(currentOrientation);
            capturedGameObjectPtr->getSceneNode()->setScale(currentScale);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] GameObject transform restored: pos=" + Ogre::StringConverter::toString(currentPosition));

            // Fire event that the component is being deleted
            boost::shared_ptr<EventDataDeleteComponent> eventDataDeleteComponent(new EventDataDeleteComponent(capturedGameObjectPtr->getId(), "ProceduralRoadComponent", capturedComponentIndex));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataDeleteComponent);

            // Delete the ProceduralRoadComponent
            // This must be done after the mesh is loaded and GameObject is updated
            capturedGameObjectPtr->deleteComponentByIndex(capturedComponentIndex);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] ========================================");
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] CONVERSION COMPLETE!");
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] - ProceduralRoadComponent removed");
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] - Static mesh file: " + capturedMeshName);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] - GameObject now uses cached mesh");
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] IMPORTANT: SAVE YOUR SCENE to persist this change!");
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] ========================================");
        };

        NOWA::ProcessPtr closureProcess(new NOWA::ClosureProcess(conversionFunction));
        delayProcess->attachChild(closureProcess);
        NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Mesh export completed. Conversion scheduled in 0.5 seconds...");

        boost::shared_ptr<EventDataRefreshGui> eventDataRefreshGui(new EventDataRefreshGui());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshGui);

        return true;
    }

    bool ProceduralRoadComponent::exportMesh(const Ogre::String& filename)
    {
        if (nullptr == this->roadMesh)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] No mesh to export!");
            return false;
        }

        try
        {
            Ogre::MeshSerializer serializer(Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager());
            serializer.exportMesh(this->roadMesh.get(), filename);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Exported mesh to: " + filename);
            return true;
        }
        catch (Ogre::Exception& e)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Export failed: " + e.getFullDescription());
            return false;
        }
    }

    void ProceduralRoadComponent::generateRoadFromTerraLayer(void)
    {
        // -----------------------------------------------------------------------
        // 1. Find Terra
        // -----------------------------------------------------------------------
        Ogre::Terra* terra = nullptr;
        auto terraList = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromComponent(TerraComponent::getStaticClassName());
        if (terraList.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] generateFromLayer: No TerraComponent found!");
            return;
        }
        auto terraCompPtr = NOWA::makeStrongPtr(terraList[0]->getComponent<TerraComponent>());
        if (!terraCompPtr)
        {
            return;
        }
        terra = terraCompPtr->getTerra();
        if (!terra)
        {
            return;
        }

        int layerChannel = static_cast<int>(Ogre::Math::Clamp(this->sourceTerraLayer->getUInt(), 0u, 3u));
        int threshold = static_cast<int>(this->traceThreshold->getUInt());
        float stepM = std::max(0.5f, this->traceStepMeters->getReal());

        Ogre::TextureGpu* blendTex = terra->getBlendWeightTex();
        if (!blendTex)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] generateFromLayer: No blend weight texture!");
            return;
        }

        int bW = static_cast<int>(blendTex->getWidth());
        int bH = static_cast<int>(blendTex->getHeight());
        Ogre::Vector2 xzDim = terra->getXZDimensions();
        Ogre::Vector3 terrainOrigin = terra->getTerrainOrigin();
        float ppmX = static_cast<float>(bW) / xzDim.x;
        float ppmZ = static_cast<float>(bH) / xzDim.y;
        float stepPx = stepM * ((ppmX + ppmZ) * 0.5f);

        // -----------------------------------------------------------------------
        // 2. Build binary mask
        // -----------------------------------------------------------------------
        std::vector<uint8_t> mask(bW * bH, 0);
        int roadPixelCount = 0;

        for (int pz = 0; pz < bH; ++pz)
        {
            for (int px = 0; px < bW; ++px)
            {
                float worldX = terrainOrigin.x + (px + 0.5f) / ppmX;
                float worldZ = terrainOrigin.z + (pz + 0.5f) / ppmZ;
                std::vector<int> layers = terra->getLayerAt(Ogre::Vector3(worldX, 0.0f, worldZ));
                if (layers[layerChannel] >= threshold)
                {
                    mask[pz * bW + px] = 1;
                    ++roadPixelCount;
                }
            }
        }

        if (roadPixelCount < 10)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] generateFromLayer: Too few road pixels (" + Ogre::StringConverter::toString(roadPixelCount) + "). Paint more terrain first.");
            return;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] generateFromLayer: " + Ogre::StringConverter::toString(roadPixelCount) + " road pixels found.");

        // -----------------------------------------------------------------------
        // 3. Zhang-Suen morphological thinning
        // -----------------------------------------------------------------------
        auto neighbors8 = [&](int px, int pz, int d) -> uint8_t
        {
            static const int dx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
            static const int dz[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
            int nx = px + dx[d];
            int nz = pz + dz[d];
            if (nx < 0 || nx >= bW || nz < 0 || nz >= bH)
            {
                return 0;
            }
            return mask[nz * bW + nx];
        };

        bool changed = true;
        while (changed)
        {
            changed = false;
            for (int pass = 0; pass < 2; ++pass)
            {
                std::vector<int> toDelete;
                for (int pz = 1; pz < bH - 1; ++pz)
                {
                    for (int px = 1; px < bW - 1; ++px)
                    {
                        if (mask[pz * bW + px] == 0)
                        {
                            continue;
                        }

                        uint8_t p[8];
                        for (int d = 0; d < 8; ++d)
                        {
                            p[d] = neighbors8(px, pz, d);
                        }

                        int A = 0;
                        for (int d = 0; d < 8; ++d)
                        {
                            if (p[d] == 0 && p[(d + 1) % 8] == 1)
                            {
                                ++A;
                            }
                        }

                        int B = 0;
                        for (int d = 0; d < 8; ++d)
                        {
                            B += p[d];
                        }

                        if (A != 1 || B < 2 || B > 6)
                        {
                            continue;
                        }

                        if (pass == 0)
                        {
                            if (p[0] * p[2] * p[4] != 0)
                            {
                                continue;
                            }
                            if (p[2] * p[4] * p[6] != 0)
                            {
                                continue;
                            }
                        }
                        else
                        {
                            if (p[0] * p[2] * p[6] != 0)
                            {
                                continue;
                            }
                            if (p[0] * p[4] * p[6] != 0)
                            {
                                continue;
                            }
                        }
                        toDelete.push_back(pz * bW + px);
                    }
                }
                for (int idx : toDelete)
                {
                    mask[idx] = 0;
                    changed = true;
                }
            }
        }

        // Spur pruning: remove dead-end branch pixels left by thinning
        {
            int pruneDepth = std::max(4, std::min(static_cast<int>(stepPx * 1.5f), 25));
            for (int prunePass = 0; prunePass < pruneDepth; ++prunePass)
            {
                std::vector<int> toRemove;
                for (int pz = 1; pz < bH - 1; ++pz)
                {
                    for (int px = 1; px < bW - 1; ++px)
                    {
                        if (mask[pz * bW + px] == 0)
                        {
                            continue;
                        }
                        int nc = 0;
                        for (int d = 0; d < 8; ++d)
                        {
                            nc += neighbors8(px, pz, d);
                        }
                        if (nc <= 1)
                        {
                            toRemove.push_back(pz * bW + px);
                        }
                    }
                }
                if (toRemove.empty())
                {
                    break;
                }
                for (int idx : toRemove)
                {
                    mask[idx] = 0;
                }
            }
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] generateFromLayer: Spur pruning done.");
        }

        // -----------------------------------------------------------------------
        // 4. Collect skeleton pixels and find endpoints.
        //    If there are NO endpoints, the skeleton IS a closed ring
        //    (Zhang-Suen correctly produced a loop with no loose ends).
        //    Set isClosed immediately — do NOT wait for step 5c.
        // -----------------------------------------------------------------------
        std::vector<std::pair<int, int>> skeletonPixels;
        std::vector<std::pair<int, int>> endpoints;

        for (int pz = 1; pz < bH - 1; ++pz)
        {
            for (int px = 1; px < bW - 1; ++px)
            {
                if (mask[pz * bW + px] == 0)
                {
                    continue;
                }
                skeletonPixels.push_back({px, pz});
                int nc = 0;
                for (int d = 0; d < 8; ++d)
                {
                    if (neighbors8(px, pz, d))
                    {
                        ++nc;
                    }
                }
                if (nc == 1)
                {
                    endpoints.push_back({px, pz});
                }
            }
        }

        if (skeletonPixels.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] generateFromLayer: Skeleton empty after thinning!");
            return;
        }

        // Pure closed ring: no endpoints exist.
        // isClosed is authoritative from here — step 5c is skipped for rings.
        bool isClosed = endpoints.empty();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] generateFromLayer: Skeleton " + Ogre::StringConverter::toString(skeletonPixels.size()) + " px, " +
                                                                               Ogre::StringConverter::toString(endpoints.size()) + " endpoints. " + (isClosed ? "CLOSED RING detected." : "Open path."));

        std::pair<int, int> startPx = endpoints.empty() ? skeletonPixels.front() : endpoints.front();

        // -----------------------------------------------------------------------
        // 5. Trace skeleton.
        //    For closed rings: stop when we return within stepPx of the start.
        //    For open paths: stop when no unvisited neighbour exists.
        // -----------------------------------------------------------------------
        static const int dx8[8] = {0, 1, 1, 1, 0, -1, -1, -1};
        static const int dz8[8] = {-1, -1, 0, 1, 1, 1, 0, -1};

        std::vector<uint8_t> visited(bW * bH, 0);
        std::vector<std::pair<int, int>> ordered;
        ordered.reserve(skeletonPixels.size());

        std::pair<int, int> cur = startPx;
        ordered.push_back(cur);
        visited[cur.second * bW + cur.first] = 1;

        float dirX = 0.0f, dirZ = 0.0f;
        // Must travel at least 75% of the full skeleton before even checking for closure.
        // Prevents premature stop at turns that are spatially close to the start pixel.
        const float minTravelBeforeClose = static_cast<float>(skeletonPixels.size()) * 0.75f;
        const float closeThreshSq = stepPx * stepPx * 9.0f; // within 3px of start

        while (true)
        {
            // For closed rings: stop once we've looped back near the start.
            // We require a minimum travel distance so we don't stop immediately.
            if (isClosed && static_cast<float>(ordered.size()) > minTravelBeforeClose)
            {
                float travelDx = static_cast<float>(ordered.back().first - ordered.front().first);
                float travelDz = static_cast<float>(ordered.back().second - ordered.front().second);
                if (travelDx * travelDx + travelDz * travelDz < closeThreshSq)
                {
                    // Ogre::LogManager::getSingletonPtr()->logMessage(...);
                    break;
                }
            }

            // Score all 8 neighbours by dot product with current direction
            float bestScore = -2.0f;
            std::pair<int, int> best = {-1, -1};

            for (int d = 0; d < 8; ++d)
            {
                int nx = cur.first + dx8[d];
                int nz = cur.second + dz8[d];
                if (nx < 0 || nx >= bW || nz < 0 || nz >= bH)
                {
                    continue;
                }
                if (mask[nz * bW + nx] == 0)
                {
                    continue;
                }
                if (visited[nz * bW + nx])
                {
                    continue;
                }

                float stepLen = std::sqrt(static_cast<float>(dx8[d] * dx8[d] + dz8[d] * dz8[d]));
                float ndx = dx8[d] / stepLen;
                float ndz = dz8[d] / stepLen;
                float dot = (dirX == 0.0f && dirZ == 0.0f) ? 1.0f : (dirX * ndx + dirZ * ndz);

                if (dot > bestScore)
                {
                    bestScore = dot;
                    best = {nx, nz};
                }
            }

            if (best.first >= 0)
            {
                float sdx = static_cast<float>(best.first - cur.first);
                float sdz = static_cast<float>(best.second - cur.second);
                float slen = std::sqrt(sdx * sdx + sdz * sdz);
                if (slen > 0.0f)
                {
                    sdx /= slen;
                    sdz /= slen;
                    if (dirX == 0.0f && dirZ == 0.0f)
                    {
                        dirX = sdx;
                        dirZ = sdz;
                    }
                    else
                    {
                        dirX = dirX * 0.7f + sdx * 0.3f;
                        dirZ = dirZ * 0.7f + sdz * 0.3f;
                    }
                    float dlen = std::sqrt(dirX * dirX + dirZ * dirZ);
                    if (dlen > 0.0f)
                    {
                        dirX /= dlen;
                        dirZ /= dlen;
                    }
                }

                visited[best.second * bW + best.first] = 1;
                ordered.push_back(best);
                cur = best;
            }
            else
            {
                // No unvisited neighbour.
                // For open paths: done.
                // For closed rings: we exhausted the ring without proximity detection
                // firing — that's fine, the ring is fully traced.
                break;
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] generateFromLayer: Traced " + Ogre::StringConverter::toString(ordered.size()) + " pixels.");

        // -----------------------------------------------------------------------
        // 5b. Gap detection: split ordered list at large jumps, keep longest segment.
        //     Jump recovery can connect two separate painted regions into one list.
        //     Any consecutive pair of pixels further apart than 2x stepPx is a gap
        //     from a jump — not a natural skeleton step.
        // -----------------------------------------------------------------------
        {
            float gapThresholdSq = stepPx * 2.0f * stepPx * 2.0f;

            // Find all split points
            std::vector<size_t> splitIndices;
            splitIndices.push_back(0);

            for (size_t i = 1; i < ordered.size(); ++i)
            {
                float ddx = static_cast<float>(ordered[i].first - ordered[i - 1].first);
                float ddz = static_cast<float>(ordered[i].second - ordered[i - 1].second);
                if (ddx * ddx + ddz * ddz > gapThresholdSq)
                {
                    splitIndices.push_back(i);
                }
            }
            splitIndices.push_back(ordered.size());

            if (splitIndices.size() > 2)
            {
                // Multiple segments found — pick the longest one
                size_t bestStart = 0;
                size_t bestLength = 0;

                for (size_t s = 0; s + 1 < splitIndices.size(); ++s)
                {
                    size_t segLen = splitIndices[s + 1] - splitIndices[s];
                    if (segLen > bestLength)
                    {
                        bestLength = segLen;
                        bestStart = splitIndices[s];
                    }
                }

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[ProceduralRoadComponent] generateFromLayer: " + Ogre::StringConverter::toString(splitIndices.size() - 1) + " disconnected segments found. Using longest (" + Ogre::StringConverter::toString(bestLength) + " pixels).");

                std::vector<std::pair<int, int>> longestSegment(ordered.begin() + bestStart, ordered.begin() + bestStart + bestLength);
                ordered = std::move(longestSegment);
            }
        }

        // -----------------------------------------------------------------------
        // 6. Downsample to waypoints every stepM meters
        // -----------------------------------------------------------------------
        std::vector<std::pair<int, int>> waypoints;
        waypoints.push_back(ordered.front());
        float accumDist = 0.0f;

        for (size_t i = 1; i < ordered.size(); ++i)
        {
            float ddx = static_cast<float>(ordered[i].first - ordered[i - 1].first);
            float ddz = static_cast<float>(ordered[i].second - ordered[i - 1].second);
            accumDist += std::sqrt(ddx * ddx + ddz * ddz);
            if (accumDist >= stepPx)
            {
                waypoints.push_back(ordered[i]);
                accumDist = 0.0f;
            }
        }
        if (waypoints.back() != ordered.back())
        {
            waypoints.push_back(ordered.back());
        }

        // -----------------------------------------------------------------------
        // Gaussian smoothing BEFORE appending closure waypoints.
        // Previously the closure waypoints were appended first, then smoothing
        // modified them (they're middle points, not first/last), causing the
        // appended start copies to drift — producing a kink at the seam.
        // -----------------------------------------------------------------------
        {
            int smoothPasses = 5;
            for (int sp = 0; sp < smoothPasses; ++sp)
            {
                std::vector<std::pair<int, int>> smoothed = waypoints;
                for (size_t i = 1; i + 1 < waypoints.size(); ++i)
                {
                    smoothed[i].first = static_cast<int>(waypoints[i - 1].first * 0.25f + waypoints[i].first * 0.50f + waypoints[i + 1].first * 0.25f + 0.5f);
                    smoothed[i].second = static_cast<int>(waypoints[i - 1].second * 0.25f + waypoints[i].second * 0.50f + waypoints[i + 1].second * 0.25f + 0.5f);
                }
                waypoints = smoothed;
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] generateFromLayer: " + Ogre::StringConverter::toString(waypoints.size()) + " waypoints at " + Ogre::StringConverter::toString(stepM) + "m.");

        // -----------------------------------------------------------------------
        // 7. Convert waypoints to world positions + ground heights
        // -----------------------------------------------------------------------
        std::vector<RoadControlPoint> controlPoints;
        controlPoints.reserve(waypoints.size());
        float totalDist = 0.0f;

        for (size_t i = 0; i < waypoints.size(); ++i)
        {
            float worldX = terrainOrigin.x + (waypoints[i].first + 0.5f) / ppmX;
            float worldZ = terrainOrigin.z + (waypoints[i].second + 0.5f) / ppmZ;
            Ogre::Vector3 worldPos(worldX, 0.0f, worldZ);

            RoadControlPoint cp;
            cp.position = worldPos;
            cp.position.y = 0.0f;
            cp.groundHeight = this->getGroundHeight(worldPos);
            cp.smoothedHeight = cp.groundHeight;
            cp.bankingAngle = 0.0f;

            if (i > 0)
            {
                totalDist += controlPoints.back().position.distance(cp.position);
            }
            cp.distFromStart = totalDist;
            controlPoints.push_back(cp);
        }

        // Filter degenerate near-zero-distance control points
        float minDistM = std::max(0.3f, stepM * 0.4f);
        std::vector<RoadControlPoint> filteredCPs;
        filteredCPs.push_back(controlPoints.front());

        for (size_t i = 1; i < controlPoints.size(); ++i)
        {
            if (filteredCPs.back().position.distance(controlPoints[i].position) >= minDistM)
            {
                filteredCPs.push_back(controlPoints[i]);
            }
        }
        if (filteredCPs.back().position.distance(controlPoints.back().position) > 0.01f)
        {
            filteredCPs.push_back(controlPoints.back());
        }

        if (filteredCPs.size() < 2)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] generateFromLayer: Not enough waypoints after filtering!");
            return;
        }

        // For closed loops: append the road start and one step past it, directly
        // from filteredCPs in world space. This gives Catmull-Rom a proper
        // non-zero tangent at the seam — the old pixel-roundtrip approach
        // produced cp0_copy and cp0_snapped at the same position,
        // making the tangent zero and collapsing the junction geometry.
        if (isClosed && filteredCPs.size() > 4)
        {
            filteredCPs.push_back(filteredCPs[0]);
            filteredCPs.push_back(filteredCPs[1]);
            filteredCPs.push_back(filteredCPs[2]);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] generateFromLayer: Closure appended in world space.");
        }

        // -----------------------------------------------------------------------
        // 8. Clear road + build one segment with all control points + rebuild mesh
        // -----------------------------------------------------------------------
        this->roadSegments.clear();
        this->destroyRoadMesh();
        this->hasRoadOrigin = false;
        this->hasLoadedRoadEndpoint = false;

        this->roadOrigin = filteredCPs.front().position;
        this->roadOrigin.y = filteredCPs.front().groundHeight;
        this->hasRoadOrigin = true;

        RoadSegment seg;
        seg.isCurved = true;
        seg.curvature = 0.0f;
        seg.controlPoints = filteredCPs;
        this->roadSegments.push_back(seg);

        const float minAboveTerrain = 0.05f;
        for (int clampPass = 0; clampPass < 5; ++clampPass)
        {
            this->smoothHeightTransitions(this->roadSegments.back().controlPoints);

            for (auto& cp : this->roadSegments.back().controlPoints)
            {
                float terrainH = this->getGroundHeight(cp.position);
                if (cp.groundHeight < terrainH + minAboveTerrain)
                {
                    cp.groundHeight = terrainH + minAboveTerrain;
                    cp.smoothedHeight = terrainH + minAboveTerrain;
                }
            }
        }

        this->updateContinuationPoint();
        this->rebuildMesh();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[ProceduralRoadComponent] generateFromLayer: Road built, " + Ogre::StringConverter::toString(filteredCPs.size()) + " control points, length=" + Ogre::StringConverter::toString(totalDist) + "m.");
    }

    ///////////////////////////////////////////////////////////////////////////
    // conformTerrainToRoadApply - Deforms the Terra heightmap under and around
    //      this road so the ground matches the road's own (already
    //      terrain-following) height, closing gaps where the road floats
    //      above a dip or gets buried in a ridge narrower than the road.
    ///////////////////////////////////////////////////////////////////////////

    bool ProceduralRoadComponent::conformTerrainToRoadApply(void)
    {
        if (this->roadSegments.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] conformTerrainToRoad: no road segments to conform to.");
            return false;
        }

        // -----------------------------------------------------------------------
        // 1. Find Terra (same lookup pattern as generateRoadFromTerraLayer)
        // -----------------------------------------------------------------------
        Ogre::Terra* terra = nullptr;
        auto terraList = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromComponent(TerraComponent::getStaticClassName());
        if (terraList.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] conformTerrainToRoad: No TerraComponent found!");
            return false;
        }
        auto terraCompPtr = NOWA::makeStrongPtr(terraList[0]->getComponent<TerraComponent>());
        if (!terraCompPtr)
        {
            return false;
        }
        terra = terraCompPtr->getTerra();
        if (!terra)
        {
            return false;
        }

        // -----------------------------------------------------------------------
        // 2. Collect stamp points along every road segment. This intentionally
        //    reuses the SPARSE, already-correct per-waypoint heights
        //    (RoadControlPoint::smoothedHeight) via linear interpolation between
        //    each pair of control points, stepping at terrainSampleInterval,
        //    rather than re-running the full Catmull-Rom mesh pipeline. Conform-
        //    to-terrain is a coarse, overlapping-stamp operation with its own
        //    blend margin, so a linear approximation between waypoints is
        //    sufficient and keeps this independent of mesh generation.
        // -----------------------------------------------------------------------
        struct StampPoint
        {
            Ogre::Vector3 worldPos;
            Ogre::Real worldHeight;
            Ogre::Real blendMargin;
        };

        std::vector<StampPoint> stamps;

        // Radius = half the FULL road width including edges - computed here (not just
        // later at stamping time) because the stamp SPACING needs to be derived from it.
        const Ogre::Real radiusWorld = (this->roadWidth->getReal() * 0.5f) + this->edgeWidth->getReal();

        // Floor for the blend margin - the user-configured value acts as a MINIMUM
        // from here on; the actual margin used per stamp can grow larger
        // automatically wherever the terrain needs more room to taper gently (see
        // the adaptive computation below).
        const Ogre::Real minBlendMarginWorld = std::max(0.0f, this->terrainBlendMargin->getReal());

        // Reuse the road's own Max Gradient (degrees) as the steepest slope the
        // carve's taper is allowed to have. A fixed blend margin can't adapt to
        // how tall the surrounding terrain actually is at any given point - a
        // small margin is fine next to a gentle slope but forces a near-vertical
        // wall next to a real hillside. Instead, sample how much the natural
        // terrain currently sits ABOVE the road's target height right here, and
        // grow the margin just enough that height difference / margin does not
        // exceed tan(maxGradient) - the same slope limit the road itself follows.
        const Ogre::Real maxGradientTan = Ogre::Math::Tan(Ogre::Math::DegreesToRadians(this->maxGradient->getReal()));

        // Step density: each stamp is a flat CIRCLE. On a straight stretch, circles
        // spaced up to ~radius apart tile smoothly. On a CURVE they don't - a circle's
        // coverage sweeps a chord, not the actual curving strip, so the outer curb edge
        // can fall in a gap between two circles, or land right on the seam where one
        // circle's flattened height meets its neighbour's slightly different height
        // (the road's own height changes along a slope). Step at a fraction of the
        // radius instead, so consecutive stamps overlap heavily regardless of curvature.
        const Ogre::Real stepM = std::max(0.25f, radiusWorld * 0.35f);

        for (const RoadSegment& seg : this->roadSegments)
        {
            if (seg.controlPoints.size() < 2)
            {
                continue;
            }

            for (size_t i = 0; i < seg.controlPoints.size() - 1; ++i)
            {
                const RoadControlPoint& p0 = seg.controlPoints[i];
                const RoadControlPoint& p1 = seg.controlPoints[i + 1];

                const Ogre::Real segLen = p0.position.distance(p1.position);
                const int numSteps = std::max(1, static_cast<int>(segLen / stepM));

                for (int s = 0; s <= numSteps; ++s)
                {
                    // Skip the duplicate shared point between consecutive pairs
                    // within the same segment (but keep it at the very start of
                    // each segment, so segments that don't share exact endpoints
                    // with their neighbour - e.g. a lone spur - still get stamped
                    // at their own front point).
                    if (s == 0 && i > 0)
                    {
                        continue;
                    }

                    const Ogre::Real t = static_cast<Ogre::Real>(s) / static_cast<Ogre::Real>(numSteps);

                    StampPoint sp;
                    sp.worldPos = p0.position * (1.0f - t) + p1.position * t;
                    sp.worldPos.y = 0.0f;
                    // NOTE: smoothedHeight already has heightOffset baked in (see
                    // getGroundHeight(): "return groundHeight + heightOffset"). Using it
                    // directly as the terrain target would raise the terrain all the way
                    // up to the road's own visible surface, overlapping/burying the road
                    // instead of sitting just below it. Subtract heightOffset back out so
                    // the terrain settles at the raw ground level the road was originally
                    // placed above, leaving the road's own clearance visible again.
                    sp.worldHeight = (p0.smoothedHeight - this->heightOffset->getReal()) * (1.0f - t) + (p1.smoothedHeight - this->heightOffset->getReal()) * t;

                    // Sample the CURRENT natural terrain height at this exact spot (raw,
                    // same reference as sp.worldHeight above) to see how tall the hill/
                    // ridge actually is here, then grow the margin only as much as that
                    // specific spot needs.
                    Ogre::Vector3 probePos = sp.worldPos;
                    probePos.y = sp.worldHeight;
                    const Ogre::Real currentGroundRaw = this->getGroundHeight(probePos) - this->heightOffset->getReal();
                    const Ogre::Real heightAboveTarget = currentGroundRaw - sp.worldHeight;

                    Ogre::Real neededMargin = minBlendMarginWorld;
                    if (heightAboveTarget > 0.0f && maxGradientTan > 0.001f)
                    {
                        neededMargin = std::max(minBlendMarginWorld, heightAboveTarget / maxGradientTan);
                    }
                    sp.blendMargin = neededMargin;

                    stamps.push_back(sp);
                }
            }
        }

        if (stamps.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] conformTerrainToRoad: no stamp points generated.");
            return false;
        }

        // -----------------------------------------------------------------------
        // 3. Stamp the terrain toward the road's own height along every point.
        //    Radius (computed above) = half the FULL road width including edges,
        //    so the flattened footprint matches the visible road+curb, not just
        //    the paved centre. Each stamp carries its OWN blend margin (computed
        //    above from the actual local terrain height vs Max Gradient), not a
        //    single fixed value for the whole road. All stamps run in a single
        //    render-thread batch to avoid one enqueue-and-wait round trip per point.
        // -----------------------------------------------------------------------
        Ogre::Real maxMarginUsed = minBlendMarginWorld;
        for (const StampPoint& sp : stamps)
        {
            maxMarginUsed = std::max(maxMarginUsed, sp.blendMargin);
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] conformTerrainToRoad: stamping " + Ogre::StringConverter::toString(stamps.size()) +
                                                                               " points, radius=" + Ogre::StringConverter::toString(radiusWorld) + "m minBlendMargin=" + Ogre::StringConverter::toString(minBlendMarginWorld) +
                                                                               "m maxAdaptiveMarginUsed=" + Ogre::StringConverter::toString(maxMarginUsed) + "m");

        NOWA::GraphicsModule::RenderCommand renderCommand = [terra, stamps, radiusWorld]()
        {
            for (const StampPoint& sp : stamps)
            {
                Ogre::Vector3 stampWorldPos = sp.worldPos;
                stampWorldPos.y = sp.worldHeight;
                terra->applyHeightBlend(stampWorldPos, sp.worldHeight, radiusWorld, sp.blendMargin);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralRoadComponent::conformTerrainToRoad");

        // Previously-cached heights under the stamped area are now stale.
        this->invalidateGroundHeightCache();

        boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] conformTerrainToRoad: complete.");
        return true;
    }

    Ogre::Real ProceduralRoadComponent::getGroundHeightCached(const Ogre::Vector3& position)
    {
        // Ground height here is purely a function of (x, z) - a road never
        // legitimately wants two different heights at the same planar spot.
        // Once a point has been sampled, it can be reused verbatim on every
        // later rebuildMesh() call no matter how the rest of the network's
        // topology changes - deleting a segment introduces ZERO new (x,z)
        // positions, so a delete now resolves 100% from cache with no
        // raycasting at all; extending a segment only misses cache for the
        // genuinely new points on the new segment. 1cm quantisation absorbs
        // floating point noise between rebuilds without visibly stair-
        // stepping the mesh.
        const std::pair<int32_t, int32_t> key{static_cast<int32_t>(std::round(position.x * 100.0f)), static_cast<int32_t>(std::round(position.z * 100.0f))};

        auto it = this->groundHeightCache.find(key);
        if (it != this->groundHeightCache.end())
        {
            return it->second;
        }

        const Ogre::Real height = this->getGroundHeight(position);
        this->groundHeightCache.emplace(key, height);
        return height;
    }

    void ProceduralRoadComponent::invalidateGroundHeightCache(void)
    {
        // Call this whenever the ground itself can have moved under
        // previously-cached points (e.g. after conformTerrainToRoadApply
        // deforms the Terra, or any other terrain deformation affecting
        // this road).
        this->groundHeightCache.clear();
    }

    std::vector<ProceduralRoadComponent::RoadControlPoint> ProceduralRoadComponent::resamplePathUniformly(const std::vector<RoadControlPoint>& densePath, Ogre::Real stepMeters)
    {
        if (densePath.size() < 3)
        {
            return densePath;
        }

        // Cumulative arc length along the dense path, using the SAME
        // distance metric already used everywhere else for distFromStart
        // (full 3D distance between consecutive points).
        std::vector<Ogre::Real> cumDist(densePath.size(), 0.0f);
        for (size_t i = 1; i < densePath.size(); ++i)
        {
            cumDist[i] = cumDist[i - 1] + densePath[i].position.distance(densePath[i - 1].position);
        }
        const Ogre::Real totalLength = cumDist.back();

        const Ogre::Real step = std::max(0.1f, stepMeters);
        const int numSteps = std::max(1, static_cast<int>(std::round(totalLength / step)));

        std::vector<RoadControlPoint> resampled;
        resampled.reserve(static_cast<size_t>(numSteps) + 1);

        size_t searchStart = 0;

        for (int s = 0; s <= numSteps; ++s)
        {
            // Always land EXACTLY on the true start/end -- important so
            // junction trimming (which compares against the chain's actual
            // front/back waypoint position) keeps working unchanged.
            Ogre::Real targetDist = (s == 0) ? 0.0f : (s == numSteps) ? totalLength : (static_cast<Ogre::Real>(s) / static_cast<Ogre::Real>(numSteps)) * totalLength;

            // Find the dense-path segment straddling targetDist. Points
            // only ever move forward, so continue the search from where the
            // previous step left off instead of restarting from zero.
            while (searchStart + 1 < cumDist.size() && cumDist[searchStart + 1] < targetDist)
            {
                ++searchStart;
            }

            const size_t i0 = searchStart;
            const size_t i1 = std::min(i0 + 1, densePath.size() - 1);
            const Ogre::Real segLen = cumDist[i1] - cumDist[i0];
            const Ogre::Real t = (segLen > 1e-6f) ? Ogre::Math::Clamp((targetDist - cumDist[i0]) / segLen, 0.0f, 1.0f) : 0.0f;

            RoadControlPoint cp;
            cp.position = densePath[i0].position * (1.0f - t) + densePath[i1].position * t;
            cp.position.y = 0.0f;
            cp.groundHeight = densePath[i0].groundHeight * (1.0f - t) + densePath[i1].groundHeight * t;
            cp.smoothedHeight = densePath[i0].smoothedHeight * (1.0f - t) + densePath[i1].smoothedHeight * t;
            cp.bankingAngle = densePath[i0].bankingAngle * (1.0f - t) + densePath[i1].bankingAngle * t;
            cp.distFromStart = 0.0f; // recomputed by the caller afterward, as before
            resampled.push_back(cp);
        }

        return resampled;
    }

    bool ProceduralRoadComponent::isEditFocusOwner(void) const
    {
        if (true == this->editFocusOwner.empty())
        {
            return true;
        }
        return this->editFocusOwner == ProceduralRoadComponent::getStaticClassName();
    }

    int ProceduralRoadComponent::findNearestSegment(const Ogre::Vector3& worldPos) const
    {
        if (this->roadSegments.empty())
        {
            return -1;
        }

        int bestSeg = -1;
        float bestDist = std::numeric_limits<float>::max();

        for (size_t si = 0; si < this->roadSegments.size(); ++si)
        {
            const auto& seg = this->roadSegments[si];
            for (size_t pi = 1; pi < seg.controlPoints.size(); ++pi)
            {
                Ogre::Vector3 a = seg.controlPoints[pi - 1].position;
                Ogre::Vector3 b = seg.controlPoints[pi].position;
                a.y = 0.0f;
                b.y = 0.0f;
                Ogre::Vector3 p(worldPos.x, 0.0f, worldPos.z);

                Ogre::Vector3 ab = b - a;
                float abLen2 = ab.dotProduct(ab);
                float t = (abLen2 > 1e-6f) ? Ogre::Math::Clamp((p - a).dotProduct(ab) / abLen2, 0.0f, 1.0f) : 0.0f;
                float dist = (a + ab * t - p).length();

                if (dist < bestDist)
                {
                    bestDist = dist;
                    bestSeg = static_cast<int>(si);
                }
            }
        }
        return bestSeg;
    }

    RoadComponentBase* ProceduralRoadComponent::findOtherRoadNearby(const Ogre::Vector3& worldPos, Ogre::Real maxRadius, Ogre::Vector3& outSnapPoint) const
    {
        if (nullptr == this->otherRoadQuery)
        {
            return nullptr;
        }

        const Ogre::Vector3 up = this->roadFrame * Ogre::Vector3::UNIT_Y;
        const Ogre::Vector3 rayOrigin = worldPos + up * 1000.0f;
        Ogre::Ray ray(rayOrigin, -up);

        this->otherRoadQuery->setRay(ray);
        this->otherRoadQuery->setSortByDistance(true);
        Ogre::RaySceneQueryResult& result = this->otherRoadQuery->execute();

        for (const auto& entry : result)
        {
            if (nullptr == entry.movable)
            {
                continue;
            }
            if (entry.movable == this->roadItem || entry.movable == this->previewItem)
            {
                continue;
            }

            const Ogre::Any& userAny = entry.movable->getUserObjectBindings().getUserAny();
            if (true == userAny.isEmpty())
            {
                continue;
            }

            GameObject* otherGameObject = nullptr;
            try
            {
                otherGameObject = Ogre::any_cast<GameObject*>(userAny);
            }
            catch (Ogre::Exception&)
            {
                continue;
            }

            if (nullptr == otherGameObject || otherGameObject->getId() == this->gameObjectPtr->getId())
            {
                continue;
            }

            const auto& otherRoadCompPtr = NOWA::makeStrongPtr(otherGameObject->getComponent<RoadComponentBase>());
            if (!otherRoadCompPtr)
            {
                continue;
            }

            Ogre::Vector3 candidate;
            if (true == otherRoadCompPtr->getNearestPointOnRoad(worldPos, maxRadius, candidate))
            {
                outSnapPoint = candidate;
                return otherRoadCompPtr.get();
            }
        }

        return nullptr;
    }

    void ProceduralRoadComponent::mergeOtherRoadIntoThis(ProceduralRoadComponent* otherRoad)
    {
        if (nullptr == otherRoad || otherRoad == this || nullptr == otherRoad->gameObjectPtr)
        {
            return;
        }

        std::vector<std::pair<Ogre::Vector3, Ogre::Vector3>> worldPairs;
        for (const RoadSegment& seg : otherRoad->roadSegments)
        {
            for (size_t i = 0; i + 1 < seg.controlPoints.size(); ++i)
            {
                const RoadControlPoint& cpA = seg.controlPoints[i];
                const RoadControlPoint& cpB = seg.controlPoints[i + 1];

                // cpA/cpB.position are LOCAL to otherRoad's OWN frame (position.y
                // is 0, height stored separately in smoothedHeight) -- reconstruct
                // the full local point and transform through otherRoad's own
                // roadFrame to get world space, exactly like getRoadConnectionPoint
                // does for a single endpoint.
                const Ogre::Vector3 worldA = otherRoad->roadFrame * Ogre::Vector3(cpA.position.x, cpA.smoothedHeight, cpA.position.z);
                const Ogre::Vector3 worldB = otherRoad->roadFrame * Ogre::Vector3(cpB.position.x, cpB.smoothedHeight, cpB.position.z);
                worldPairs.push_back({worldA, worldB});
            }
        }

        if (true == worldPairs.empty())
        {
            return;
        }

        const unsigned long otherGameObjectId = otherRoad->gameObjectPtr->getId();

        // Batch all transferred segments into ONE rebuildMesh() at the end,
        // instead of one rebuild per addRoadSegment() call.
        this->beginBatch();
        for (const auto& pr : worldPairs)
        {
            this->addRoadSegment(pr.first, pr.second);
        }
        this->endBatch();

        // otherRoad and everything it owns is gone after this call --
        // nothing above may reference it again.
        AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObject(otherGameObjectId);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[ProceduralRoadComponent] Merged " + Ogre::StringConverter::toString(worldPairs.size()) + " segment(s) from GameObject id=" + Ogre::StringConverter::toString(otherGameObjectId) + " into this road and removed it.");
    }

    void ProceduralRoadComponent::generateJunctionPatch(const JunctionPoint& jp, const Ogre::Vector3& origin)
    {
        const size_t numArms = jp.patchCorners.size() / 2;
        if (numArms < 2)
        {
            return;
        }
        if (jp.patchCornersInner.size() != jp.patchCorners.size())
        {
            return;
        }

        const Ogre::Real halfW = this->roadWidth->getReal() * 0.5f;
        const Ogre::Real totalHalfW = halfW + this->edgeWidth->getReal();
        const Ogre::Real curbH = this->curbHeight->getReal();
        const bool hasCurb = (curbH > 0.001f);

        const Ogre::Real roadYApprox = jp.worldPos.y - origin.y;

        Ogre::Real centreLocalY = roadYApprox;
        if (this->adaptToGround->getBool())
        {
            const Ogre::Real terrainY = this->getGroundHeightCached(Ogre::Vector3(jp.worldPos.x, 0.f, jp.worldPos.z));
            centreLocalY = terrainY - origin.y + this->heightOffset->getReal();
        }
        const Ogre::Vector3 localCentre(jp.worldPos.x - origin.x, centreLocalY, jp.worldPos.z - origin.z);

        Ogre::Vector3 junctionUp = Ogre::Vector3::UNIT_Y;
        if (this->adaptToGround->getBool())
        {
            const Ogre::Vector3 worldCentre(jp.worldPos.x, jp.worldPos.y, jp.worldPos.z);
            if (worldCentre.y > 50.0f && worldCentre.squaredLength() > 2500.0f)
            {
                Ogre::Vector3 pn = worldCentre.normalisedCopy();
                if (pn.dotProduct(Ogre::Vector3::UNIT_Y) > 0.05f)
                {
                    junctionUp = pn;
                }
            }
        }

        const Ogre::Vector2 cUV = this->centerUVTiling->getVector2();
        const Ogre::Vector2 eUV = this->edgeUVTiling->getVector2();

        auto centerUVfn = [&](const Ogre::Vector3& pos) -> Ogre::Vector2
        {
            const Ogre::Real uvWidth = this->roadWidth->getReal() * 0.5f;
            return Ogre::Vector2((pos.z - localCentre.z) / std::max(uvWidth / std::max(cUV.y, 0.001f), 0.001f), (pos.x - localCentre.x) / std::max(uvWidth / std::max(cUV.x, 0.001f), 0.001f));
        };

        auto toLocalEdge = [&](const Ogre::Vector3& w) -> Ogre::Vector3
        {
            return Ogre::Vector3(w.x - origin.x, w.y - origin.y, w.z - origin.z);
        };

        struct ArmData
        {
            float angle;
            Ogre::Vector3 outerL, outerR;
            Ogre::Vector3 innerL, innerR;
        };

        std::vector<ArmData> arms;
        arms.reserve(numArms);

        for (size_t ai = 0; ai < numArms; ++ai)
        {
            ArmData a;
            a.outerL = toLocalEdge(jp.patchCorners[ai * 2]);
            a.outerR = toLocalEdge(jp.patchCorners[ai * 2 + 1]);
            a.innerL = toLocalEdge(jp.patchCornersInner[ai * 2]);
            a.innerR = toLocalEdge(jp.patchCornersInner[ai * 2 + 1]);

            const Ogre::Vector3 mid = (a.innerL + a.innerR) * 0.5f;
            a.angle = std::atan2(mid.z - localCentre.z, mid.x - localCentre.x);
            arms.push_back(a);
        }

        std::sort(arms.begin(), arms.end(),
            [](const ArmData& a, const ArmData& b)
            {
                return a.angle < b.angle;
            });

        struct InnerCorner
        {
            float angle;
            Ogre::Vector3 pos;
        };
        std::vector<InnerCorner> innerRing;
        innerRing.reserve(numArms * 2);

        Ogre::Real sumY = 0.0f;

        for (const ArmData& a : arms)
        {
            innerRing.push_back({std::atan2(a.innerL.z - localCentre.z, a.innerL.x - localCentre.x), a.innerL});
            innerRing.push_back({std::atan2(a.innerR.z - localCentre.z, a.innerR.x - localCentre.x), a.innerR});
            sumY += a.innerL.y + a.innerR.y;
        }

        std::sort(innerRing.begin(), innerRing.end(),
            [](const InnerCorner& a, const InnerCorner& b)
            {
                return a.angle < b.angle;
            });

        innerRing.erase(std::unique(innerRing.begin(), innerRing.end(),
                            [](const InnerCorner& a, const InnerCorner& b)
                            {
                                return std::abs(a.angle - b.angle) < 0.04f;
                            }),
            innerRing.end());

        if (innerRing.size() >= 3)
        {
            const Ogre::Vector3 centre3(localCentre.x, centreLocalY - 0.02f, localCentre.z);

            for (size_t k = 0; k < innerRing.size(); ++k)
            {
                const size_t next = (k + 1) % innerRing.size();
                const Ogre::Vector3& vA = innerRing[k].pos;
                const Ogre::Vector3& vB = innerRing[next].pos;
                // >>> CHANGED: was addJunctionTriangle(..., true) writing into
                // the CENTER buffer. Now writes into the dedicated JUNCTION
                // buffer, rendered with its own Junction Datablock.
                this->addJunctionTriangle(vA, centerUVfn(vA), vB, centerUVfn(vB), centre3, centerUVfn(centre3), RoadMeshBuffer::JUNCTION);
            }
        }

        for (size_t k = 0; k < arms.size(); ++k)
        {
            const size_t next = (k + 1) % arms.size();
            const ArmData& aK = arms[k];
            const ArmData& aJ = arms[next];

            Ogre::Vector3 segDir = aJ.innerL - aK.innerR;
            segDir.y = 0.0f;
            if (segDir.squaredLength() > 1e-6f)
            {
                segDir.normalise();
            }
            Ogre::Vector3 outward(-segDir.z, 0.0f, segDir.x);
            const Ogre::Vector3 midInner = (aK.innerR + aJ.innerL) * 0.5f;
            const Ogre::Vector3 toMid = midInner - Ogre::Vector3(localCentre.x, roadYApprox, localCentre.z);
            if (outward.dotProduct(toMid) < 0.0f)
            {
                outward = -outward;
            }

            const float segLen = std::max(0.001f, aK.innerR.distance(aJ.innerL));
            const float ev1 = segLen / std::max(eUV.y, 0.001f);

            if (hasCurb)
            {
                const Ogre::Vector3 aK_iR_top = aK.innerR + Ogre::Vector3(0, curbH, 0);
                const Ogre::Vector3 aJ_iL_top = aJ.innerL + Ogre::Vector3(0, curbH, 0);
                const Ogre::Vector3 aK_oR_top = aK.outerR + Ogre::Vector3(0, curbH, 0);
                const Ogre::Vector3 aJ_oL_top = aJ.outerL + Ogre::Vector3(0, curbH, 0);

                this->addRoadQuad(aK.innerR, aK_iR_top, aJ_iL_top, aJ.innerL, -outward, 0.0f, curbH, 0.0f, ev1, false);
                this->addRoadQuad(aK_iR_top, aK_oR_top, aJ_oL_top, aJ_iL_top, junctionUp, 0.0f, 1.0f, 0.0f, ev1, false);
                this->addRoadQuad(aK_oR_top, aK.outerR, aJ.outerL, aJ_oL_top, outward, 0.0f, curbH, 0.0f, ev1, false);
            }
            else
            {
                this->addRoadQuad(aK.innerR, aJ.innerL, aJ.outerL, aK.outerR, junctionUp, 0.0f, 1.0f, 0.0f, ev1, false);
            }
        }
    }

    void ProceduralRoadComponent::addJunctionTriangle(const Ogre::Vector3& v0, const Ogre::Vector2& uv0, const Ogre::Vector3& v1, const Ogre::Vector2& uv1, const Ogre::Vector3& v2, const Ogre::Vector2& uv2, RoadMeshBuffer targetBuffer)
    {
        std::vector<float>& verts = (targetBuffer == RoadMeshBuffer::CENTER) ? this->centerVertices : (targetBuffer == RoadMeshBuffer::EDGE) ? this->edgeVertices : this->junctionVertices;
        std::vector<Ogre::uint32>& inds = (targetBuffer == RoadMeshBuffer::CENTER) ? this->centerIndices : (targetBuffer == RoadMeshBuffer::EDGE) ? this->edgeIndices : this->junctionIndices;
        Ogre::uint32& currentIdx = (targetBuffer == RoadMeshBuffer::CENTER) ? this->currentCenterVertexIndex : (targetBuffer == RoadMeshBuffer::EDGE) ? this->currentEdgeVertexIndex : this->currentJunctionVertexIndex;

        Ogre::Vector3 edge1 = v1 - v0;
        Ogre::Vector3 edge2 = v2 - v0;
        Ogre::Vector3 triNormal = edge1.crossProduct(edge2);

        if (triNormal.squaredLength() > 0.0001f)
        {
            triNormal.normalise();
            if (triNormal.y < 0.0f)
            {
                triNormal = -triNormal;
            }
        }
        else
        {
            triNormal = Ogre::Vector3::UNIT_Y;
        }

        auto pushVert = [&](const Ogre::Vector3& pos, const Ogre::Vector2& uv)
        {
            verts.push_back(pos.x);
            verts.push_back(pos.y);
            verts.push_back(pos.z);
            verts.push_back(triNormal.x);
            verts.push_back(triNormal.y);
            verts.push_back(triNormal.z);
            verts.push_back(uv.x);
            verts.push_back(uv.y);
        };

        const Ogre::uint32 base = currentIdx;
        pushVert(v0, uv0);
        pushVert(v1, uv1);
        pushVert(v2, uv2);

        if (triNormal.dotProduct(edge1.crossProduct(edge2).normalisedCopy()) > 0.0f)
        {
            inds.push_back(base + 0);
            inds.push_back(base + 1);
            inds.push_back(base + 2);
        }
        else
        {
            inds.push_back(base + 0);
            inds.push_back(base + 2);
            inds.push_back(base + 1);
        }

        currentIdx += 3;
    }

    bool ProceduralRoadComponent::detectSnapToRoad(const Ogre::Vector3& worldPos, Ogre::Real radius)
    {
        if (this->roadSegments.empty())
        {
            return false;
        }

        float bestDist = radius;
        int bestSeg = -1;
        float bestT = 0.0f;
        Ogre::Vector3 bestPt;

        for (int si = 0; si < static_cast<int>(this->roadSegments.size()); ++si)
        {
            const RoadSegment& seg = this->roadSegments[si];
            if (seg.controlPoints.size() < 2)
            {
                continue;
            }

            // Check FRONT endpoint only
            {
                const Ogre::Vector3 ep(seg.controlPoints.front().position.x, 0.0f, seg.controlPoints.front().position.z);
                const Ogre::Vector3 p(worldPos.x, 0.0f, worldPos.z);
                float dist = ep.distance(p);
                if (dist < bestDist)
                {
                    bestDist = dist;
                    bestSeg = si;
                    bestT = 0.0f;
                    bestPt = Ogre::Vector3(seg.controlPoints.front().position.x, seg.controlPoints.front().smoothedHeight, seg.controlPoints.front().position.z);
                }
            }

            // Check BACK endpoint only
            {
                const Ogre::Vector3 ep(seg.controlPoints.back().position.x, 0.0f, seg.controlPoints.back().position.z);
                const Ogre::Vector3 p(worldPos.x, 0.0f, worldPos.z);
                float dist = ep.distance(p);
                if (dist < bestDist)
                {
                    bestDist = dist;
                    bestSeg = si;
                    bestT = 1.0f;
                    bestPt = Ogre::Vector3(seg.controlPoints.back().position.x, seg.controlPoints.back().smoothedHeight, seg.controlPoints.back().position.z);
                }
            }
        }

        this->isSnapToRoad = (bestSeg >= 0);
        this->snapToRoadSegmentIdx = bestSeg;
        this->snapToRoadT = bestT;
        this->snapToRoadPoint = bestPt;
        return this->isSnapToRoad;
    }

    // ------------------------------------------------------------------------
    // A9 — scheduleSnapIndicatorUpdate: the circle is built from LOCAL
    // coordinates (snapToRoadPoint) — orient the overlay node with the road
    // frame so world = frame * local (node position stays ZERO).  This one
    // orientation line makes the indicator lie in the frame's tangent plane
    // on any hemisphere.
    // ------------------------------------------------------------------------
    void ProceduralRoadComponent::scheduleSnapIndicatorUpdate(void)
    {
        if (nullptr == this->segOverlayObject)
        {
            return;
        }

        if (!this->isSnapToRoad)
        {
            // Only clear if we're not already drawing segment overlay
            if (this->getEditModeEnum() != EditMode::SEGMENT)
            {
                NOWA::GraphicsModule::RenderCommand cmd = [this]()
                {
                    if (this->segOverlayObject)
                    {
                        this->segOverlayObject->clear();
                    }
                    if (this->segOverlayNode)
                    {
                        this->segOverlayNode->setVisible(false);
                    }
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "snapIndicator_hide");
            }
            return;
        }

        const Ogre::Vector3 centre = this->snapToRoadPoint;
        const Ogre::Real r = this->roadWidth->getReal() * 0.6f;
        const int segs = 16;
        const Ogre::Real pushY = 0.25f;

        struct LV
        {
            Ogre::Vector3 pos;
            Ogre::ColourValue col;
        };
        std::vector<LV> lines;
        lines.reserve(segs * 2);

        const Ogre::ColourValue snapCol(0.0f, 1.0f, 0.5f, 1.0f); // green

        for (int k = 0; k < segs; ++k)
        {
            const float a0 = Ogre::Math::TWO_PI * k / segs;
            const float a1 = Ogre::Math::TWO_PI * (k + 1) / segs;
            lines.push_back({Ogre::Vector3(centre.x + r * std::cos(a0), centre.y + pushY, centre.z + r * std::sin(a0)), snapCol});
            lines.push_back({Ogre::Vector3(centre.x + r * std::cos(a1), centre.y + pushY, centre.z + r * std::sin(a1)), snapCol});
        }

        NOWA::GraphicsModule::RenderCommand cmd = [this, lines = std::move(lines)]()
        {
            if (!this->segOverlayObject)
            {
                return;
            }
            this->segOverlayObject->clear();
            try
            {
                this->segOverlayObject->begin("WhiteNoLightingBackground", Ogre::OT_LINE_LIST);
                Ogre::uint32 idx = 0;
                for (const auto& v : lines)
                {
                    this->segOverlayObject->position(v.pos);
                    this->segOverlayObject->colour(v.col);
                    this->segOverlayObject->index(idx++);
                }
                this->segOverlayObject->end();
            }
            catch (Ogre::Exception&)
            {
            }
            if (this->segOverlayNode)
            {
                // Overlay geometry is LOCAL — the node
                // carries the frame, so world = roadFrame * local.
                this->segOverlayNode->setOrientation(this->roadFrame);
                this->segOverlayNode->setVisible(true);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "snapIndicator_draw");
    }

    void ProceduralRoadComponent::createWaypointNodes(bool splitLanes)
    {
        if (this->roadSegments.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] createWaypointNodes: no segments.");
            return;
        }

        const Ogre::Real laneOffset = this->roadWidth->getReal() * 0.25f;
        const bool invertLanes = this->invertWaypoints->getBool();

        struct WpData
        {
            Ogre::Vector3 pos;
            Ogre::Quaternion orient;
            Ogre::String label;
        };

        std::vector<WpData> forwardWps;
        std::vector<WpData> reverseWps;

        std::vector<bool> processed(this->roadSegments.size(), false);

        for (size_t i = 0; i < this->roadSegments.size(); ++i)
        {
            if (processed[i])
            {
                continue;
            }

            std::vector<size_t> chainIndices;
            chainIndices.push_back(i);
            processed[i] = true;

            size_t current = i;
            bool foundNext = true;
            while (foundNext)
            {
                foundNext = false;
                const Ogre::Vector3& lastEnd = this->roadSegments[current].controlPoints.back().position;
                for (size_t j = 0; j < this->roadSegments.size(); ++j)
                {
                    if (processed[j])
                    {
                        continue;
                    }
                    const Ogre::Vector3& nextStart = this->roadSegments[j].controlPoints.front().position;
                    if (lastEnd.squaredDistance(nextStart) < 0.01f)
                    {
                        chainIndices.push_back(j);
                        processed[j] = true;
                        current = j;
                        foundNext = true;
                        break;
                    }
                }
            }

            std::vector<RoadControlPoint> fullChainWaypoints;
            for (size_t ci = 0; ci < chainIndices.size(); ++ci)
            {
                const RoadSegment& s = this->roadSegments[chainIndices[ci]];
                for (size_t pi = 0; pi < s.controlPoints.size(); ++pi)
                {
                    if (ci > 0 && pi == 0)
                    {
                        continue;
                    }
                    fullChainWaypoints.push_back(s.controlPoints[pi]);
                }
            }

            const Ogre::Real tMax = static_cast<Ogre::Real>(fullChainWaypoints.size() - 1);
            size_t runningTotal = 0;

            for (size_t ci = 0; ci < chainIndices.size(); ++ci)
            {
                const RoadSegment& seg = this->roadSegments[chainIndices[ci]];
                const size_t nCP = seg.controlPoints.size();
                if (nCP < 2)
                {
                    runningTotal += nCP - 1;
                    continue;
                }

                const Ogre::Real tStart = static_cast<Ogre::Real>(runningTotal);
                const Ogre::Real tEnd = static_cast<Ogre::Real>(runningTotal + nCP - 1);
                const Ogre::Real tMid = Ogre::Math::Clamp((tStart + tEnd) * 0.5f, 0.0f, tMax);

                Ogre::Vector3 midPosXZ = this->evaluateCatmullRom(fullChainWaypoints, tMid);
                midPosXZ.y = 0.0f;
                const Ogre::Real midH = this->evaluateCatmullRomHeight(fullChainWaypoints, tMid);
                const Ogre::Vector3 midPos(midPosXZ.x, midH, midPosXZ.z);

                const Ogre::Real eps = 0.05f;
                const Ogre::Real tA = Ogre::Math::Clamp(tMid - eps, 0.0f, tMax);
                const Ogre::Real tB = Ogre::Math::Clamp(tMid + eps, 0.0f, tMax);
                Ogre::Vector3 posA = this->evaluateCatmullRom(fullChainWaypoints, tA);
                Ogre::Vector3 posB = this->evaluateCatmullRom(fullChainWaypoints, tB);

                Ogre::Vector3 fwd = posB - posA;
                fwd.y = 0.0f;
                if (fwd.squaredLength() < 1e-6f)
                {
                    fwd = Ogre::Vector3::UNIT_Z;
                }
                fwd.normalise();

                const Ogre::Vector3 right = -(fwd.crossProduct(Ogre::Vector3::UNIT_Y).normalisedCopy());

                const Ogre::Quaternion orient = Ogre::Vector3::NEGATIVE_UNIT_Z.getRotationTo(fwd);
                const Ogre::Quaternion orientRev = Ogre::Vector3::NEGATIVE_UNIT_Z.getRotationTo(-fwd);

                if (!splitLanes)
                {
                    WpData wp;
                    wp.pos = midPos;
                    wp.orient = orient;
                    wp.label = Ogre::StringConverter::toString(forwardWps.size());
                    forwardWps.push_back(wp);
                }
                else
                {
                    WpData wpFwd;
                    wpFwd.pos = midPos + right * laneOffset;
                    wpFwd.orient = orient;
                    wpFwd.label = "F" + Ogre::StringConverter::toString(forwardWps.size());
                    forwardWps.push_back(wpFwd);

                    WpData wpRev;
                    wpRev.pos = midPos - right * laneOffset;
                    wpRev.orient = orientRev;
                    wpRev.label = "R" + Ogre::StringConverter::toString(reverseWps.size());
                    reverseWps.push_back(wpRev);
                }

                runningTotal += nCP - 1;
            }
        }

        // Reverse lane: driven opposite direction, so reverse order
        std::reverse(reverseWps.begin(), reverseWps.end());
        for (size_t k = 0; k < reverseWps.size(); ++k)
        {
            reverseWps[k].label = "R" + Ogre::StringConverter::toString(k);
        }

        // ── Invert: flip travel direction of BOTH lanes ────────────────────────
        // Forward becomes backward (reversed order + flipped orientation),
        // Reverse becomes forward. Net effect: car goes other way around track.
        if (invertLanes)
        {
            // Reverse the order of forwardWps and flip their orientations
            std::reverse(forwardWps.begin(), forwardWps.end());
            for (auto& wp : forwardWps)
            {
                // Flip orientation 180° around Y axis
                wp.orient = wp.orient * Ogre::Quaternion(Ogre::Degree(180.0f), Ogre::Vector3::UNIT_Y);
            }
            for (size_t k = 0; k < forwardWps.size(); ++k)
            {
                forwardWps[k].label = "F" + Ogre::StringConverter::toString(k);
            }

            // Reverse lane: un-reverse it (was reversed for normal direction,
            // now needs normal order since directions are flipped)
            std::reverse(reverseWps.begin(), reverseWps.end());
            for (auto& wp : reverseWps)
            {
                wp.orient = wp.orient * Ogre::Quaternion(Ogre::Degree(180.0f), Ogre::Vector3::UNIT_Y);
            }
            for (size_t k = 0; k < reverseWps.size(); ++k)
            {
                reverseWps[k].label = "R" + Ogre::StringConverter::toString(k);
            }
        }

        std::vector<WpData> allWps = forwardWps;
        const size_t fwdCount = forwardWps.size();
        for (const auto& wp : reverseWps)
        {
            allWps.push_back(wp);
        }

        const Ogre::String meshName = "Node.mesh";

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] createWaypointNodes: creating " + Ogre::StringConverter::toString(allWps.size()) +
                                                                               " waypoints (splitLanes=" + Ogre::StringConverter::toString(splitLanes) + ", invert=" + Ogre::StringConverter::toString(invertLanes) + ")");

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, allWps, meshName, splitLanes, fwdCount]()
        {
            Ogre::SceneManager* sm = this->gameObjectPtr->getSceneManager();

            for (size_t wi = 0; wi < allWps.size(); ++wi)
            {
                const auto& wp = allWps[wi];

                Ogre::SceneNode* node = sm->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_STATIC);
                // wp.pos / wp.orient are ROAD-LOCAL —
                // rotate into world once, here at the creation boundary.
                node->setPosition(this->roadFrame * wp.pos);
                node->setOrientation(this->roadFrame * wp.orient);
                node->setScale(Ogre::Vector3::UNIT_SCALE);

                Ogre::Item* item = sm->createItem(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, Ogre::SCENE_STATIC);
                node->attachObject(item);

                const bool isReverse = splitLanes && (wi >= fwdCount);
                const size_t laneIdx = isReverse ? (wi - fwdCount) : wi;
                const Ogre::String lane = isReverse ? "Reverse" : "Forward";

                Ogre::String goName = "Waypoint_" + lane + "_" + Ogre::StringConverter::toString(laneIdx);
                AppStateManager::getSingletonPtr()->getGameObjectController()->getValidatedGameObjectName(goName);

                item->setName(goName);
                node->setName(goName);

                GameObjectPtr goPtr = GameObjectFactory::getInstance()->createGameObject(sm, node, item, NOWA::ITEM);

                if (nullptr != goPtr)
                {
                    NOWA::GameObjectFactory::getInstance()->createComponent(goPtr, NodeComponent::getStaticClassName());
                    goPtr->setDefaultDirection(Ogre::Vector3::NEGATIVE_UNIT_Z);

                    auto titleCompPtr = NOWA::GameObjectFactory::getInstance()->createComponent(goPtr, GameObjectTitleComponent::getStaticClassName());
                    if (nullptr != titleCompPtr)
                    {
                        auto titleComp = boost::dynamic_pointer_cast<GameObjectTitleComponent>(titleCompPtr);
                        if (nullptr != titleComp)
                        {
                            titleComp->setCaption(wp.label);
                            titleComp->setCharHeight(0.5f);
                            titleComp->setOffsetPosition(Ogre::Vector3(0.0f, 0.5f, 0.0f));
                            titleComp->setAlwaysPresent(true);
                        }
                    }

                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Created waypoint: " + goName + " label=" + wp.label + " at " + Ogre::StringConverter::toString(wp.pos));
                }
            }
        };

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralRoadComponent::createWaypointNodes");

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] createWaypointNodes: done.");
    }

    // ------------------------------------------------------------------------
    // A5 — splitSegmentAtPoint: 'splitWorldPos' is a WORLD position (external
    // API contract stays world) — convert once at the entry boundary; stored
    // control points are local.
    // ------------------------------------------------------------------------
    void ProceduralRoadComponent::splitSegmentAtPoint(int segIdx, float t, const Ogre::Vector3& splitWorldPos)
    {
        if (segIdx < 0 || segIdx >= static_cast<int>(this->roadSegments.size()))
        {
            return;
        }

        const RoadSegment& original = this->roadSegments[segIdx];
        if (original.controlPoints.size() < 2)
        {
            return;
        }

        // world -> road-local at the entry boundary.
        const Ogre::Vector3 localSplit = this->roadFrame.Inverse() * splitWorldPos;

        // Interpolate a new control point at the split position
        // Find which sub-interval t falls in
        const size_t n = original.controlPoints.size();
        const float totalSegs = static_cast<float>(n - 1);
        const float scaledT = t * totalSegs;
        const size_t segPart = static_cast<size_t>(std::min(static_cast<float>(n - 2), std::floor(scaledT)));
        const float localT = scaledT - static_cast<float>(segPart);

        const RoadControlPoint& cpA = original.controlPoints[segPart];
        const RoadControlPoint& cpB = original.controlPoints[segPart + 1];

        RoadControlPoint splitCP;
        splitCP.position = localSplit;
        splitCP.position.y = 0.0f;
        splitCP.groundHeight = cpA.groundHeight + (cpB.groundHeight - cpA.groundHeight) * localT;
        splitCP.smoothedHeight = cpA.smoothedHeight + (cpB.smoothedHeight - cpA.smoothedHeight) * localT;
        splitCP.bankingAngle = 0.0f;
        splitCP.distFromStart = 0.0f;

        // First half: original.controlPoints[0..segPart] + splitCP
        RoadSegment seg1;
        seg1.isCurved = original.isCurved;
        seg1.curvature = original.curvature;
        for (size_t i = 0; i <= segPart; ++i)
        {
            seg1.controlPoints.push_back(original.controlPoints[i]);
        }
        seg1.controlPoints.push_back(splitCP);

        // Second half: splitCP + original.controlPoints[segPart+1..end]
        RoadSegment seg2;
        seg2.isCurved = original.isCurved;
        seg2.curvature = original.curvature;
        seg2.controlPoints.push_back(splitCP);
        for (size_t i = segPart + 1; i < n; ++i)
        {
            seg2.controlPoints.push_back(original.controlPoints[i]);
        }

        // Replace original with the two halves
        this->roadSegments.erase(this->roadSegments.begin() + segIdx);
        this->roadSegments.insert(this->roadSegments.begin() + segIdx, seg2);
        this->roadSegments.insert(this->roadSegments.begin() + segIdx, seg1);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[ProceduralRoadComponent] Split segment " + Ogre::StringConverter::toString(segIdx) + " at t=" + Ogre::StringConverter::toString(t) + " pos=" + Ogre::StringConverter::toString(splitWorldPos));
    }

    void ProceduralRoadComponent::createRoadMesh(void)
    {
        this->destroyRoadMesh();

        if (this->currentCenterVertexIndex == 0 && this->currentEdgeVertexIndex == 0 && this->currentJunctionVertexIndex == 0)
        {
            return;
        }

        const auto& physicsArtifactCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsArtifactComponent>());
        if (physicsArtifactCompPtr)
        {
            this->physicsArtifactComponent = physicsArtifactCompPtr.get();
        }

        this->cachedCenterVertices = this->centerVertices;
        this->cachedCenterIndices = this->centerIndices;
        this->cachedNumCenterVertices = this->currentCenterVertexIndex;

        this->cachedEdgeVertices = this->edgeVertices;
        this->cachedEdgeIndices = this->edgeIndices;
        this->cachedNumEdgeVertices = this->currentEdgeVertexIndex;

        this->cachedJunctionVertices = this->junctionVertices;
        this->cachedJunctionIndices = this->junctionIndices;
        this->cachedNumJunctionVertices = this->currentJunctionVertexIndex;

        this->cachedRoadOrigin = this->roadOrigin;

        std::vector<float> centerVerticesCopy = this->centerVertices;
        std::vector<Ogre::uint32> centerIndicesCopy = this->centerIndices;
        size_t numCenterVertices = this->currentCenterVertexIndex;

        std::vector<float> edgeVerticesCopy = this->edgeVertices;
        std::vector<Ogre::uint32> edgeIndicesCopy = this->edgeIndices;
        size_t numEdgeVertices = this->currentEdgeVertexIndex;

        std::vector<float> junctionVerticesCopy = this->junctionVertices;
        std::vector<Ogre::uint32> junctionIndicesCopy = this->junctionIndices;
        size_t numJunctionVertices = this->currentJunctionVertexIndex;

        Ogre::Vector3 roadOriginCopy = this->roadOrigin;

        GraphicsModule::RenderCommand renderCommand =
            [this, centerVerticesCopy, centerIndicesCopy, numCenterVertices, edgeVerticesCopy, edgeIndicesCopy, numEdgeVertices, junctionVerticesCopy, junctionIndicesCopy, numJunctionVertices, roadOriginCopy]()
        {
            this->createRoadMeshInternal(centerVerticesCopy, centerIndicesCopy, numCenterVertices, edgeVerticesCopy, edgeIndicesCopy, numEdgeVertices, junctionVerticesCopy, junctionIndicesCopy, numJunctionVertices, roadOriginCopy);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralRoadComponent::createRoadMesh");

        this->centerVertices.clear();
        this->centerIndices.clear();
        this->edgeVertices.clear();
        this->edgeIndices.clear();
        this->junctionVertices.clear();
        this->junctionIndices.clear();
    }

    void ProceduralRoadComponent::createRoadMeshInternal(const std::vector<float>& centerVerts, const std::vector<Ogre::uint32>& centerInds, size_t numCenterVerts, const std::vector<float>& edgeVerts, const std::vector<Ogre::uint32>& edgeInds,
        size_t numEdgeVerts, const std::vector<float>& junctionVerts, const std::vector<Ogre::uint32>& junctionInds, size_t numJunctionVerts, const Ogre::Vector3& origin)
    {
        Ogre::Root* root = Ogre::Root::getSingletonPtr();
        Ogre::RenderSystem* renderSystem = root->getRenderSystem();
        Ogre::VaoManager* vaoManager = renderSystem->getVaoManager();

        Ogre::String meshName = this->gameObjectPtr->getName() + "_Road_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        const Ogre::String groupName = Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME;

        {
            Ogre::MeshManager& meshMgr = Ogre::MeshManager::getSingleton();
            Ogre::MeshPtr existing = meshMgr.getByName(meshName, groupName);
            if (false == existing.isNull())
            {
                meshMgr.remove(existing->getHandle());
            }
        }

        this->roadMesh = Ogre::MeshManager::getSingleton().createManual(meshName, groupName, &NOWA::gDummyMeshLoader);

        Ogre::VertexElement2Vec vertexElements;
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

        const size_t srcFloatsPerVertex = 8;
        const size_t dstFloatsPerVertex = 12;

        Ogre::Vector3 minBounds(std::numeric_limits<float>::max());
        Ogre::Vector3 maxBounds(std::numeric_limits<float>::lowest());

        // Small local helper so the same VAO-building logic (previously
        // triplicated verbatim for center/edge, now needed a THIRD time for
        // junction) is written once. Behaviourally IDENTICAL to your
        // existing center/edge blocks -- same 8->12 float expansion, same
        // empty-dummy-VAO fallback, same bounds tracking.
        auto buildSubMesh = [&](const std::vector<float>& verts, const std::vector<Ogre::uint32>& inds, size_t numVerts, const char* emptyLogLabel) -> Ogre::SubMesh*
        {
            Ogre::SubMesh* subMesh = this->roadMesh->createSubMesh();

            if (numVerts > 0)
            {
                const size_t vertexDataSize = numVerts * dstFloatsPerVertex * sizeof(float);
                float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertexDataSize, Ogre::MEMCATEGORY_GEOMETRY));

                for (size_t i = 0; i < numVerts; ++i)
                {
                    size_t srcOffset = i * srcFloatsPerVertex;
                    size_t dstOffset = i * dstFloatsPerVertex;

                    vertexData[dstOffset + 0] = verts[srcOffset + 0];
                    vertexData[dstOffset + 1] = verts[srcOffset + 1];
                    vertexData[dstOffset + 2] = verts[srcOffset + 2];

                    Ogre::Vector3 pos(verts[srcOffset + 0], verts[srcOffset + 1], verts[srcOffset + 2]);
                    minBounds.makeFloor(pos);
                    maxBounds.makeCeil(pos);

                    Ogre::Vector3 normal(verts[srcOffset + 3], verts[srcOffset + 4], verts[srcOffset + 5]);
                    vertexData[dstOffset + 3] = normal.x;
                    vertexData[dstOffset + 4] = normal.y;
                    vertexData[dstOffset + 5] = normal.z;

                    Ogre::Vector3 tangent;
                    if (std::abs(normal.y) < 0.9f)
                    {
                        tangent = Ogre::Vector3::UNIT_Y.crossProduct(normal);
                    }
                    else
                    {
                        tangent = normal.crossProduct(Ogre::Vector3::UNIT_X);
                    }
                    tangent.normalise();

                    vertexData[dstOffset + 6] = tangent.x;
                    vertexData[dstOffset + 7] = tangent.y;
                    vertexData[dstOffset + 8] = tangent.z;
                    vertexData[dstOffset + 9] = 1.0f;

                    vertexData[dstOffset + 10] = verts[srcOffset + 6];
                    vertexData[dstOffset + 11] = verts[srcOffset + 7];
                }

                Ogre::VertexBufferPacked* vertexBuffer = nullptr;
                try
                {
                    vertexBuffer = vaoManager->createVertexBuffer(vertexElements, numVerts, Ogre::BT_IMMUTABLE, vertexData, true);
                }
                catch (Ogre::Exception& e)
                {
                    OGRE_FREE_SIMD(vertexData, Ogre::MEMCATEGORY_GEOMETRY);
                    throw e;
                }

                const size_t indexDataSize = inds.size() * sizeof(Ogre::uint32);
                Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(indexDataSize, Ogre::MEMCATEGORY_GEOMETRY));
                memcpy(indexData, inds.data(), indexDataSize);

                Ogre::IndexBufferPacked* indexBuffer = nullptr;
                try
                {
                    indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, inds.size(), Ogre::BT_IMMUTABLE, indexData, true);
                }
                catch (Ogre::Exception& e)
                {
                    OGRE_FREE_SIMD(indexData, Ogre::MEMCATEGORY_GEOMETRY);
                    throw e;
                }

                Ogre::VertexBufferPackedVec vertexBuffers;
                vertexBuffers.push_back(vertexBuffer);

                Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

                subMesh->mVao[Ogre::VpNormal].push_back(vao);
                subMesh->mVao[Ogre::VpShadow].push_back(vao);
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, Ogre::String("[ProceduralRoadComponent] Creating empty ") + emptyLogLabel + " submesh");

                const size_t dummyVertexDataSize = 1 * dstFloatsPerVertex * sizeof(float);
                float* dummyVertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(dummyVertexDataSize, Ogre::MEMCATEGORY_GEOMETRY));

                dummyVertexData[0] = 0.0f;
                dummyVertexData[1] = 0.0f;
                dummyVertexData[2] = 0.0f;

                dummyVertexData[3] = 0.0f;
                dummyVertexData[4] = 1.0f;
                dummyVertexData[5] = 0.0f;

                dummyVertexData[6] = 1.0f;
                dummyVertexData[7] = 0.0f;
                dummyVertexData[8] = 0.0f;
                dummyVertexData[9] = 1.0f;

                dummyVertexData[10] = 0.0f;
                dummyVertexData[11] = 0.0f;

                Ogre::VertexBufferPacked* dummyVertexBuffer = vaoManager->createVertexBuffer(vertexElements, 1, Ogre::BT_IMMUTABLE, dummyVertexData, true);

                Ogre::uint32* dummyIndexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(sizeof(Ogre::uint32), Ogre::MEMCATEGORY_GEOMETRY));
                dummyIndexData[0] = 0;

                Ogre::IndexBufferPacked* dummyIndexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, 0, Ogre::BT_IMMUTABLE, dummyIndexData, true);

                Ogre::VertexBufferPackedVec dummyVertexBuffers;
                dummyVertexBuffers.push_back(dummyVertexBuffer);

                Ogre::VertexArrayObject* dummyVao = vaoManager->createVertexArrayObject(dummyVertexBuffers, dummyIndexBuffer, Ogre::OT_TRIANGLE_LIST);

                subMesh->mVao[Ogre::VpNormal].push_back(dummyVao);
                subMesh->mVao[Ogre::VpShadow].push_back(dummyVao);
            }

            return subMesh;
        };

        // ==================== SUBMESH 0: CENTER ====================
        buildSubMesh(centerVerts, centerInds, numCenterVerts, "center");

        // ==================== SUBMESH 1: EDGES ====================
        buildSubMesh(edgeVerts, edgeInds, numEdgeVerts, "edge");

        // ==================== SUBMESH 2: JUNCTIONS (NEW) ============
        buildSubMesh(junctionVerts, junctionInds, numJunctionVerts, "junction");

        if (minBounds.x == std::numeric_limits<float>::max())
        {
            minBounds = Ogre::Vector3(-1, -1, -1);
            maxBounds = Ogre::Vector3(1, 1, 1);
        }

        Ogre::Aabb bounds;
        bounds.setExtents(minBounds, maxBounds);
        this->roadMesh->_setBounds(bounds, false);
        this->roadMesh->_setBoundingSphereRadius(bounds.getRadius());

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Mesh bounds: min(" + Ogre::StringConverter::toString(minBounds) + "), max(" + Ogre::StringConverter::toString(maxBounds) + ")");

        this->roadItem = this->gameObjectPtr->getSceneManager()->createItem(this->roadMesh, (true == this->gameObjectPtr->getSceneNode()->isStatic()) ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Created road item with " + Ogre::StringConverter::toString(this->roadMesh->getNumSubMeshes()) + " submeshes");

        // Submesh 0: Center datablock
        Ogre::String centerDbName = this->centerDatablock->getString();
        if (false == centerDbName.empty())
        {
            Ogre::HlmsDatablock* centerDb = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(centerDbName);
            if (nullptr != centerDb)
            {
                this->roadItem->getSubItem(0)->setDatablock(centerDb);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Applied center datablock: " + centerDbName);
            }
        }

        // Submesh 1: Edge datablock
        Ogre::String edgeDbName = this->edgeDatablock->getString();
        if (false == edgeDbName.empty())
        {
            Ogre::HlmsDatablock* edgeDb = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(edgeDbName);
            if (nullptr != edgeDb)
            {
                this->roadItem->getSubItem(1)->setDatablock(edgeDb);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Applied edge datablock: " + edgeDbName);
            }
        }
        else
        {
            if (false == centerDbName.empty())
            {
                Ogre::HlmsDatablock* centerDb = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(centerDbName);
                if (nullptr != centerDb)
                {
                    this->roadItem->getSubItem(1)->setDatablock(centerDb);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Applied center datablock to edges (fallback)");
                }
            }
        }

        // Submesh 2: Junction datablock (NEW)
        Ogre::String junctionDbName = this->junctionDatablock->getString();
        if (false == junctionDbName.empty())
        {
            Ogre::HlmsDatablock* junctionDb = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(junctionDbName);
            if (nullptr != junctionDb)
            {
                this->roadItem->getSubItem(2)->setDatablock(junctionDb);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Applied junction datablock: " + junctionDbName);
            }
        }
        else if (false == centerDbName.empty())
        {
            Ogre::HlmsDatablock* centerDb = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(centerDbName);
            if (nullptr != centerDb)
            {
                this->roadItem->getSubItem(2)->setDatablock(centerDb);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Applied center datablock to junctions (fallback)");
            }
        }

        if (false == this->originPositionSet)
        {
            this->originPositionSet = true;
            this->gameObjectPtr->getSceneNode()->setPosition(this->roadFrame * origin);
            this->gameObjectPtr->getSceneNode()->setOrientation(this->roadFrame);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Set initial road position: " + Ogre::StringConverter::toString(this->roadFrame * origin));
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Preserving existing GameObject position: " + Ogre::StringConverter::toString(this->gameObjectPtr->getSceneNode()->getPosition()));
        }

        this->gameObjectPtr->getSceneNode()->attachObject(this->roadItem);
        this->roadItem->setCastShadows(this->gameObjectPtr->getCastShadows());
        this->gameObjectPtr->setDoNotDestroyMovableObject(true);
        this->gameObjectPtr->init(this->roadItem);

        if (nullptr != this->physicsArtifactComponent)
        {
            this->physicsArtifactComponent->reCreateCollision();
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Road mesh created with " + Ogre::StringConverter::toString(numCenterVerts) + " center vertices, " + Ogre::StringConverter::toString(numEdgeVerts) +
                                                                               " edge vertices, " + Ogre::StringConverter::toString(numJunctionVerts) + " junction vertices, attached to scene");
    }

    void ProceduralRoadComponent::destroyRoadMesh(void)
    {
        // Another component (e.g. MeshConstructionComponent) may have swapped
        // the GameObject's movable object behind our back and already destroyed
        // the Ogre::Item our item pointer used to refer to. Re-sync against
        // the GameObject's *current* movable object before touching item,
        // otherwise we dereference freed memory here.
        Ogre::Item* currentItem = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (currentItem != this->roadItem)
        {
            // Stale pointer: our original item is gone, someone else owns the
            // slot now (or a freshly recreated item that isn't "ours" anymore).
            // Nothing safe left for us to destroy here.
            this->roadItem = nullptr;
        }

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (nullptr != this->roadItem)
            {
                if (this->roadItem->getParentSceneNode())
                {
                    this->roadItem->getParentSceneNode()->detachObject(this->roadItem);
                }
                this->gameObjectPtr->getSceneManager()->destroyItem(this->roadItem);
                this->roadItem = nullptr;
                this->gameObjectPtr->nullMovableObject();
            }

            if (this->roadMesh)
            {
                Ogre::MeshManager::getSingleton().remove(this->roadMesh->getHandle());
                this->roadMesh.reset();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralRoadComponent::destroyRoadMesh");
    }

    void ProceduralRoadComponent::destroyPreviewMesh(void)
    {
        if (nullptr == this->previewItem && nullptr == this->previewMesh)
        {
            return;
        }

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (nullptr != this->previewItem)
            {
                if (this->previewItem->getParentSceneNode())
                {
                    this->previewItem->getParentSceneNode()->detachObject(this->previewItem);
                }
                this->gameObjectPtr->getSceneManager()->destroyItem(this->previewItem);
                this->previewItem = nullptr;
            }

            if (nullptr != this->previewMesh)
            {
                Ogre::MeshManager::getSingleton().remove(this->previewMesh->getHandle());
                this->previewMesh.reset();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralRoadComponent::destroyPreviewMesh");
    }

    void ProceduralRoadComponent::updatePreviewMesh(void)
    {
        if (this->currentSegment.controlPoints.size() < 2)
        {
            return;
        }

        // Create preview node if it doesn't exist
        if (nullptr == this->previewNode)
        {
            this->previewNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();
        }

        // Generate preview geometry for current segment
        this->centerVertices.clear();
        this->centerIndices.clear();
        this->currentCenterVertexIndex = 0;

        this->edgeVertices.clear();
        this->edgeIndices.clear();
        this->currentEdgeVertexIndex = 0;

        // Generate the current segment in local space (relative to start point)
        RoadSegment localSegment;
        localSegment.isCurved = this->currentSegment.isCurved;
        localSegment.curvature = this->currentSegment.curvature;

        // Transform control points to local space
        Ogre::Vector3 startPos = this->currentSegment.controlPoints.front().position;
        Ogre::Real startHeight = this->currentSegment.controlPoints.front().smoothedHeight;

        for (const auto& cp : this->currentSegment.controlPoints)
        {
            RoadControlPoint localPoint;
            localPoint.position = cp.position - startPos;
            localPoint.position.y = 0.0f; // Keep flat XZ
            localPoint.groundHeight = 0.0f;
            localPoint.smoothedHeight = cp.smoothedHeight - startHeight;
            localSegment.controlPoints.push_back(localPoint);
        }

        // Generate the road geometry
        this->generateRoadSegment(localSegment);

        if (this->centerVertices.empty() && this->edgeVertices.empty())
        {
            return;
        }

        // Combine center and edge vertices for preview (single mesh for preview)
        std::vector<float> combinedVertices = this->centerVertices;
        std::vector<Ogre::uint32> combinedIndices = this->centerIndices;

        // Append edge data with offset indices
        size_t vertexOffset = this->currentCenterVertexIndex;
        combinedVertices.insert(combinedVertices.end(), this->edgeVertices.begin(), this->edgeVertices.end());
        for (const auto& idx : this->edgeIndices)
        {
            combinedIndices.push_back(idx + vertexOffset);
        }

        size_t totalVertices = this->currentCenterVertexIndex + this->currentEdgeVertexIndex;

        // Capture the world position for the preview node
        Ogre::Vector3 previewPosition = startPos;
        previewPosition.y = startHeight;

        // Execute on render thread
        GraphicsModule::RenderCommand renderCommand = [this, combinedVertices, combinedIndices, totalVertices, previewPosition]()
        {
            // Destroy existing preview
            if (nullptr != this->previewItem)
            {
                if (this->previewItem->getParentSceneNode())
                {
                    this->previewItem->getParentSceneNode()->detachObject(this->previewItem);
                }
                this->gameObjectPtr->getSceneManager()->destroyItem(this->previewItem);
                this->previewItem = nullptr;
            }

            if (nullptr != this->previewMesh)
            {
                Ogre::MeshManager::getSingleton().remove(this->previewMesh->getHandle());
                this->previewMesh.reset();
            }

            // Create preview mesh
            Ogre::Root* root = Ogre::Root::getSingletonPtr();
            Ogre::VaoManager* vaoManager = root->getRenderSystem()->getVaoManager();

            Ogre::String meshName = "RoadPreview_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
            const Ogre::String groupName = Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME;

            this->previewMesh = Ogre::MeshManager::getSingleton().createManual(meshName, groupName, &NOWA::gDummyMeshLoader);
            Ogre::SubMesh* subMesh = this->previewMesh->createSubMesh();

            // ADD TANGENTS to vertex format (same as main mesh)
            Ogre::VertexElement2Vec vertexElements;
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT)); // ADDED
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

            // Convert from 8 floats per vertex (pos+normal+uv) to 12 floats (pos+normal+tangent+uv)
            const size_t srcFloatsPerVertex = 8;
            const size_t dstFloatsPerVertex = 12;
            const size_t vertexDataSize = totalVertices * dstFloatsPerVertex * sizeof(float);
            float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertexDataSize, Ogre::MEMCATEGORY_GEOMETRY));

            for (size_t i = 0; i < totalVertices; ++i)
            {
                size_t srcOffset = i * srcFloatsPerVertex;
                size_t dstOffset = i * dstFloatsPerVertex;

                // Position
                vertexData[dstOffset + 0] = combinedVertices[srcOffset + 0];
                vertexData[dstOffset + 1] = combinedVertices[srcOffset + 1];
                vertexData[dstOffset + 2] = combinedVertices[srcOffset + 2];

                // Normal
                Ogre::Vector3 normal(combinedVertices[srcOffset + 3], combinedVertices[srcOffset + 4], combinedVertices[srcOffset + 5]);
                vertexData[dstOffset + 3] = normal.x;
                vertexData[dstOffset + 4] = normal.y;
                vertexData[dstOffset + 5] = normal.z;

                // Calculate tangent
                Ogre::Vector3 tangent;
                if (std::abs(normal.y) < 0.9f)
                {
                    tangent = Ogre::Vector3::UNIT_Y.crossProduct(normal);
                }
                else
                {
                    tangent = normal.crossProduct(Ogre::Vector3::UNIT_X);
                }
                tangent.normalise();

                vertexData[dstOffset + 6] = tangent.x;
                vertexData[dstOffset + 7] = tangent.y;
                vertexData[dstOffset + 8] = tangent.z;
                vertexData[dstOffset + 9] = 1.0f;

                // UV
                vertexData[dstOffset + 10] = combinedVertices[srcOffset + 6];
                vertexData[dstOffset + 11] = combinedVertices[srcOffset + 7];
            }

            Ogre::VertexBufferPacked* vertexBuffer = vaoManager->createVertexBuffer(vertexElements, totalVertices, Ogre::BT_IMMUTABLE, vertexData, true);

            const size_t indexDataSize = combinedIndices.size() * sizeof(Ogre::uint32);
            Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(indexDataSize, Ogre::MEMCATEGORY_GEOMETRY));
            memcpy(indexData, combinedIndices.data(), indexDataSize);

            Ogre::IndexBufferPacked* indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, combinedIndices.size(), Ogre::BT_IMMUTABLE, indexData, true);

            Ogre::VertexBufferPackedVec vertexBuffers;
            vertexBuffers.push_back(vertexBuffer);

            Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

            subMesh->mVao[Ogre::VpNormal].push_back(vao);
            subMesh->mVao[Ogre::VpShadow].push_back(vao);

            // Calculate proper bounds
            Ogre::Vector3 minBounds(std::numeric_limits<float>::max());
            Ogre::Vector3 maxBounds(std::numeric_limits<float>::lowest());

            for (size_t i = 0; i < totalVertices; ++i)
            {
                size_t offset = i * srcFloatsPerVertex;
                Ogre::Vector3 pos(combinedVertices[offset + 0], combinedVertices[offset + 1], combinedVertices[offset + 2]);
                minBounds.makeFloor(pos);
                maxBounds.makeCeil(pos);
            }

            Ogre::Aabb bounds;
            bounds.setExtents(minBounds, maxBounds);
            this->previewMesh->_setBounds(bounds, false);
            this->previewMesh->_setBoundingSphereRadius(bounds.getRadius());

            this->previewItem = this->gameObjectPtr->getSceneManager()->createItem(this->previewMesh, Ogre::SCENE_DYNAMIC);

            // previewPosition is ROAD-LOCAL (absolute) —
            // transform to world and carry the frame on the node so the
            // origin-relative preview verts rotate with it.
            this->previewNode->setPosition(this->roadFrame * previewPosition);
            this->previewNode->setOrientation(this->roadFrame);
            this->previewNode->attachObject(this->previewItem);

            // Apply a semi-transparent material for preview if available
            Ogre::String dbName = this->centerDatablock->getString();
            if (false == dbName.empty())
            {
                Ogre::HlmsDatablock* db = Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(dbName);
                if (nullptr != db)
                {
                    this->previewItem->getSubItem(0)->setDatablock(db);
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralRoadComponent::updatePreviewMesh");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Save/Load
    ///////////////////////////////////////////////////////////////////////////////////////////////

    Ogre::String ProceduralRoadComponent::getRoadDataFilePath(void) const
    {
        Ogre::String projectFilePath;

        if (false == this->gameObjectPtr->getGlobal())
        {
            projectFilePath = Core::getSingletonPtr()->getCurrentProjectPath() + "/" + Core::getSingletonPtr()->getSceneName();
        }
        else
        {
            projectFilePath = Core::getSingletonPtr()->getCurrentProjectPath();
        }

        // Create filename based on GameObject ID for uniqueness
        Ogre::String filename = "Road_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + ".roaddata";

        return projectFilePath + "/" + filename;
    }

    bool ProceduralRoadComponent::saveRoadDataToFile(void)
    {
        if (this->roadSegments.empty() && this->cachedCenterVertices.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] saveRoadDataToFile: nothing to save, deleting file");
            this->deleteRoadDataFile();
            return true;
        }

        Ogre::String filePath = this->getRoadDataFilePath();

        try
        {
            uint32_t numSegments = static_cast<uint32_t>(this->roadSegments.size());
            uint32_t numCenterVerts = static_cast<uint32_t>(this->cachedNumCenterVertices);
            uint32_t numCenterIdx = static_cast<uint32_t>(this->cachedCenterIndices.size());
            uint32_t numEdgeVerts = static_cast<uint32_t>(this->cachedNumEdgeVertices);
            uint32_t numEdgeIdx = static_cast<uint32_t>(this->cachedEdgeIndices.size());
            // >>> NEW
            uint32_t numJunctionVerts = static_cast<uint32_t>(this->cachedNumJunctionVertices);
            uint32_t numJunctionIdx = static_cast<uint32_t>(this->cachedJunctionIndices.size());

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] saveRoadDataToFile: " + Ogre::StringConverter::toString(numSegments) + " segments, " + Ogre::StringConverter::toString(numCenterVerts) +
                                                                                   " center verts, " + Ogre::StringConverter::toString(numCenterIdx) + " center indices, " + Ogre::StringConverter::toString(numEdgeVerts) + " edge verts, " +
                                                                                   Ogre::StringConverter::toString(numEdgeIdx) + " edge indices, " + Ogre::StringConverter::toString(numJunctionVerts) + " junction verts, " +
                                                                                   Ogre::StringConverter::toString(numJunctionIdx) + " junction indices");

            const size_t floatsPerVertex = 8;

            size_t segmentDataSize = 0;
            for (const auto& seg : this->roadSegments)
            {
                segmentDataSize += 1;
                segmentDataSize += 4;
                segmentDataSize += 4;
                segmentDataSize += seg.controlPoints.size() * 20;
            }

            // >>> CHANGED: 41 -> 49 (two new uint32 fields: numJunctionVerts, numJunctionIdx)
            size_t headerSize = 49;
            size_t centerVertBytes = numCenterVerts * floatsPerVertex * sizeof(float);
            size_t centerIdxBytes = numCenterIdx * sizeof(uint32_t);
            size_t edgeVertBytes = numEdgeVerts * floatsPerVertex * sizeof(float);
            size_t edgeIdxBytes = numEdgeIdx * sizeof(uint32_t);
            // >>> NEW
            size_t junctionVertBytes = numJunctionVerts * floatsPerVertex * sizeof(float);
            size_t junctionIdxBytes = numJunctionIdx * sizeof(uint32_t);

            size_t totalSize = headerSize + segmentDataSize + centerVertBytes + centerIdxBytes + edgeVertBytes + edgeIdxBytes + junctionVertBytes + junctionIdxBytes;

            std::vector<unsigned char> buffer(totalSize);
            size_t off = 0;

            // --- Header (49 bytes) ---
            uint32_t magic = ROADDATA_MAGIC;
            uint32_t version = ROADDATA_VERSION;
            memcpy(&buffer[off], &magic, 4);
            off += 4;
            memcpy(&buffer[off], &version, 4);
            off += 4;
            memcpy(&buffer[off], &this->cachedRoadOrigin.x, 4);
            off += 4;
            memcpy(&buffer[off], &this->cachedRoadOrigin.y, 4);
            off += 4;
            memcpy(&buffer[off], &this->cachedRoadOrigin.z, 4);
            off += 4;
            memcpy(&buffer[off], &numSegments, 4);
            off += 4;
            memcpy(&buffer[off], &numCenterVerts, 4);
            off += 4;
            memcpy(&buffer[off], &numCenterIdx, 4);
            off += 4;
            memcpy(&buffer[off], &numEdgeVerts, 4);
            off += 4;
            memcpy(&buffer[off], &numEdgeIdx, 4);
            off += 4;
            // >>> NEW: right after edge's pair, same relative position rule.
            memcpy(&buffer[off], &numJunctionVerts, 4);
            off += 4;
            memcpy(&buffer[off], &numJunctionIdx, 4);
            off += 4;
            uint8_t posSet = this->originPositionSet ? 1 : 0;
            buffer[off++] = posSet;

            // --- Segment data ---
            for (const auto& seg : this->roadSegments)
            {
                uint8_t curved = seg.isCurved ? 1 : 0;
                buffer[off++] = curved;

                memcpy(&buffer[off], &seg.curvature, 4);
                off += 4;

                uint32_t numCPs = static_cast<uint32_t>(seg.controlPoints.size());
                memcpy(&buffer[off], &numCPs, 4);
                off += 4;

                for (const auto& cp : seg.controlPoints)
                {
                    memcpy(&buffer[off], &cp.position.x, 4);
                    off += 4;
                    memcpy(&buffer[off], &cp.position.y, 4);
                    off += 4;
                    memcpy(&buffer[off], &cp.position.z, 4);
                    off += 4;
                    memcpy(&buffer[off], &cp.groundHeight, 4);
                    off += 4;
                    memcpy(&buffer[off], &cp.smoothedHeight, 4);
                    off += 4;
                }
            }

            // --- Center vertex / index data ---
            if (centerVertBytes > 0)
            {
                memcpy(&buffer[off], this->cachedCenterVertices.data(), centerVertBytes);
            }
            off += centerVertBytes;

            if (centerIdxBytes > 0)
            {
                memcpy(&buffer[off], this->cachedCenterIndices.data(), centerIdxBytes);
            }
            off += centerIdxBytes;

            // --- Edge vertex / index data ---
            if (edgeVertBytes > 0)
            {
                memcpy(&buffer[off], this->cachedEdgeVertices.data(), edgeVertBytes);
            }
            off += edgeVertBytes;

            if (edgeIdxBytes > 0)
            {
                memcpy(&buffer[off], this->cachedEdgeIndices.data(), edgeIdxBytes);
            }
            off += edgeIdxBytes;

            // --- Junction vertex / index data (NEW) ---
            if (junctionVertBytes > 0)
            {
                memcpy(&buffer[off], this->cachedJunctionVertices.data(), junctionVertBytes);
            }
            off += junctionVertBytes;

            if (junctionIdxBytes > 0)
            {
                memcpy(&buffer[off], this->cachedJunctionIndices.data(), junctionIdxBytes);
            }
            off += junctionIdxBytes;

            std::ofstream outFile(filePath.c_str(), std::ios::binary);
            if (false == outFile.is_open())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Cannot open for writing: " + filePath);
                return false;
            }

            outFile.write(reinterpret_cast<const char*>(buffer.data()), totalSize);
            outFile.close();

            if (true == outFile.fail())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Write failed: " + filePath);
                return false;
            }

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Saved to: " + filePath + " (" + Ogre::StringConverter::toString(totalSize) + " bytes)");
            return true;
        }
        catch (const std::exception& e)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Exception saving: " + Ogre::String(e.what()));
            return false;
        }
    }

    bool ProceduralRoadComponent::roadDataLayoutFits(const std::vector<unsigned char>& buffer, size_t fileSize, size_t offsetAfterHeader, uint32_t numSegments, uint32_t numCenterVerts, uint32_t numCenterIdx, uint32_t numEdgeVerts,
        uint32_t numEdgeIdx, uint32_t numJunctionVerts, uint32_t numJunctionIdx) const
    {
        // Walks the segment block WITHOUT storing anything and then checks whether the mesh block
        // that follows ends exactly at the end of the file. Used to decide between the 41 byte and
        // the 49 byte header layout - see the note in loadRoadDataFromFile.
        //
        // Attention: "exactly" is the point. A layout that merely fits would also be satisfied by
        // the wrong one; only the correct layout consumes the file to the last byte.
        const size_t floatsPerVertex = 8;

        size_t offset = offsetAfterHeader;

        for (uint32_t i = 0; i < numSegments; ++i)
        {
            // isCurved (1) + curvature (4) + numCPs (4)
            if ((offset + 9) > fileSize)
            {
                return false;
            }

            offset += 5;

            uint32_t numControlPoints = 0;
            memcpy(&numControlPoints, &buffer[offset], 4);
            offset += 4;

            // Attention: sanity limit. Without it a shifted read produces counts in the billions,
            // and offset + numControlPoints * 20 overflows size_t instead of failing the check.
            const uint32_t maxReasonableControlPoints = 1000u * 1000u;
            if (numControlPoints > maxReasonableControlPoints)
            {
                return false;
            }

            const size_t controlPointBytes = static_cast<size_t>(numControlPoints) * 20;
            if ((offset + controlPointBytes) > fileSize)
            {
                return false;
            }

            offset += controlPointBytes;
        }

        const size_t meshBytes = (static_cast<size_t>(numCenterVerts) * floatsPerVertex * sizeof(float)) + (static_cast<size_t>(numCenterIdx) * sizeof(uint32_t)) + (static_cast<size_t>(numEdgeVerts) * floatsPerVertex * sizeof(float)) +
                                 (static_cast<size_t>(numEdgeIdx) * sizeof(uint32_t)) + (static_cast<size_t>(numJunctionVerts) * floatsPerVertex * sizeof(float)) + (static_cast<size_t>(numJunctionIdx) * sizeof(uint32_t));

        return (offset + meshBytes) == fileSize;
    }

    bool ProceduralRoadComponent::loadRoadDataFromFile(void)
    {
        Ogre::String filePath = this->getRoadDataFilePath();

        std::ifstream inFile(filePath.c_str(), std::ios::binary);
        if (false == inFile.is_open())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] No road data file (new road): " + filePath);
            return true;
        }

        try
        {
            inFile.seekg(0, std::ios::end);
            size_t fileSize = static_cast<size_t>(inFile.tellg());
            inFile.seekg(0, std::ios::beg);

            // >>> CHANGED: 41 -> 49
            if (fileSize < 49)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] File too small: " + filePath);
                inFile.close();
                return false;
            }

            std::vector<unsigned char> buffer(fileSize);
            inFile.read(reinterpret_cast<char*>(buffer.data()), fileSize);
            inFile.close();

            if (true == inFile.fail())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Read failed: " + filePath);
                return false;
            }

            size_t off = 0;

            uint32_t magic, version;
            memcpy(&magic, &buffer[off], 4);
            off += 4;
            memcpy(&version, &buffer[off], 4);
            off += 4;

            if (magic != ROADDATA_MAGIC)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Bad magic in: " + filePath);
                return false;
            }
            if (version != ROADDATA_VERSION)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[ProceduralRoadComponent] Unsupported version " + Ogre::StringConverter::toString(version) + " in: " + filePath + " (expected " + Ogre::StringConverter::toString(ROADDATA_VERSION) + ")");
                return false;
            }

            Ogre::Vector3 origin;
            memcpy(&origin.x, &buffer[off], 4);
            off += 4;
            memcpy(&origin.y, &buffer[off], 4);
            off += 4;
            memcpy(&origin.z, &buffer[off], 4);
            off += 4;

            uint32_t numSegments, numCenterVerts, numCenterIdx, numEdgeVerts, numEdgeIdx;
            memcpy(&numSegments, &buffer[off], 4);
            off += 4;
            memcpy(&numCenterVerts, &buffer[off], 4);
            off += 4;
            memcpy(&numCenterIdx, &buffer[off], 4);
            off += 4;
            memcpy(&numEdgeVerts, &buffer[off], 4);
            off += 4;
            memcpy(&numEdgeIdx, &buffer[off], 4);
            off += 4;
            // Attention: LAYOUT DETECTION, not a version check.
            //
            // The header grew from 41 to 49 bytes when the two junction counts were added, but
            // ROADDATA_VERSION was NOT bumped. So an old 41 byte file passes the version check
            // above and is then read with the new layout: the reader consumes 8 bytes too many,
            // and from that point on EVERY following value is shifted. That is exactly how a road
            // with 14 valid segments ended up reporting numCPs = 2797676928 and crashing with
            // "vector subscript out of range".
            //
            // Bumping the version now would not help either, because files written after the
            // change also carry version 1 - old and new are indistinguishable by version alone.
            // So the layout is decided by which one makes the arithmetic add up: parse both ways
            // and keep the one whose computed total matches the actual file size exactly.
            //
            // Attention: this must NOT be replaced by "just bump the version". That would make
            // every existing road file unreadable, and a road file is user data, not a cache.
            uint32_t numJunctionVerts = 0;
            uint32_t numJunctionIdx = 0;
            uint8_t posSet = 0;
            bool hasJunctionHeader = false;

            {
                const size_t offsetAfterEdgeCounts = off;

                // Candidate A: new layout (49 byte header, junction counts present)
                uint32_t candidateJunctionVerts = 0;
                uint32_t candidateJunctionIdx = 0;
                bool candidateNewFits = false;

                if ((offsetAfterEdgeCounts + 9) <= fileSize)
                {
                    memcpy(&candidateJunctionVerts, &buffer[offsetAfterEdgeCounts], 4);
                    memcpy(&candidateJunctionIdx, &buffer[offsetAfterEdgeCounts + 4], 4);

                    const uint8_t candidatePosSet = buffer[offsetAfterEdgeCounts + 8];
                    candidateNewFits = this->roadDataLayoutFits(buffer, fileSize, offsetAfterEdgeCounts + 9, numSegments, numCenterVerts, numCenterIdx, numEdgeVerts, numEdgeIdx, candidateJunctionVerts, candidateJunctionIdx);

                    if (true == candidateNewFits)
                    {
                        numJunctionVerts = candidateJunctionVerts;
                        numJunctionIdx = candidateJunctionIdx;
                        posSet = candidatePosSet;
                        off = offsetAfterEdgeCounts + 9;
                        hasJunctionHeader = true;
                    }
                }

                // Candidate B: old layout (41 byte header, no junction data at all)
                if (false == hasJunctionHeader)
                {
                    if ((offsetAfterEdgeCounts + 1) > fileSize)
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Truncated header in: " + filePath);
                        return false;
                    }

                    const uint8_t candidatePosSet = buffer[offsetAfterEdgeCounts];

                    if (false == this->roadDataLayoutFits(buffer, fileSize, offsetAfterEdgeCounts + 1, numSegments, numCenterVerts, numCenterIdx, numEdgeVerts, numEdgeIdx, 0, 0))
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Neither the 49 byte nor the 41 byte header layout matches the size of '" + filePath + "' (" +
                                                                                                Ogre::StringConverter::toString(fileSize) +
                                                                                                " bytes). The file is corrupt or written by an unknown version - NOT loading it, so it does not get overwritten with regenerated data.");
                        return false;
                    }

                    numJunctionVerts = 0;
                    numJunctionIdx = 0;
                    posSet = candidatePosSet;
                    off = offsetAfterEdgeCounts + 1;

                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                        "[ProceduralRoadComponent] '" + filePath + "' uses the old 41 byte header without junction data. Reading it with the legacy layout; it will be written in the current format on the next save.");
                }
            }

            this->originPositionSet = (posSet != 0);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Loading: " + Ogre::StringConverter::toString(numSegments) + " segments, " + Ogre::StringConverter::toString(numCenterVerts) +
                                                                                   " center verts, " + Ogre::StringConverter::toString(numCenterIdx) + " center idx, " + Ogre::StringConverter::toString(numEdgeVerts) + " edge verts, " +
                                                                                   Ogre::StringConverter::toString(numEdgeIdx) + " edge idx, " + Ogre::StringConverter::toString(numJunctionVerts) + " junction verts, " +
                                                                                   Ogre::StringConverter::toString(numJunctionIdx) + " junction idx");

            this->roadSegments.clear();
            for (uint32_t i = 0; i < numSegments; ++i)
            {
                if (off >= fileSize)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Unexpected end of file reading segment " + Ogre::StringConverter::toString(i));
                    return false;
                }

                RoadSegment seg;
                seg.isCurved = (buffer[off++] != 0);

                memcpy(&seg.curvature, &buffer[off], 4);
                off += 4;

                uint32_t numCPs;
                memcpy(&numCPs, &buffer[off], 4);
                off += 4;

                // Attention: the layout was validated before, but a bounds check here costs
                // nothing and turns any future format change from a crash into a log line.
                if ((off + static_cast<size_t>(numCPs) * 20) > fileSize)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Segment " + Ogre::StringConverter::toString(i) + " claims " + Ogre::StringConverter::toString(numCPs) +
                                                                                            " control points, which does not fit into the remaining " + Ogre::StringConverter::toString(fileSize - off) + " bytes of '" + filePath + "'. Not loading.");
                    return false;
                }

                for (uint32_t j = 0; j < numCPs; ++j)
                {
                    RoadControlPoint cp;
                    memcpy(&cp.position.x, &buffer[off], 4);
                    off += 4;
                    memcpy(&cp.position.y, &buffer[off], 4);
                    off += 4;
                    memcpy(&cp.position.z, &buffer[off], 4);
                    off += 4;
                    memcpy(&cp.groundHeight, &buffer[off], 4);
                    off += 4;
                    memcpy(&cp.smoothedHeight, &buffer[off], 4);
                    off += 4;

                    cp.bankingAngle = 0.0f;
                    cp.distFromStart = 0.0f;
                    seg.controlPoints.push_back(cp);
                }

                this->roadSegments.push_back(seg);
            }

            this->cachedRoadOrigin = origin;
            this->roadOrigin = origin;
            this->hasRoadOrigin = true;

            const size_t floatsPerVertex = 8;
            size_t centerVertBytes = numCenterVerts * floatsPerVertex * sizeof(float);
            size_t centerIdxBytes = numCenterIdx * sizeof(uint32_t);
            size_t edgeVertBytes = numEdgeVerts * floatsPerVertex * sizeof(float);
            size_t edgeIdxBytes = numEdgeIdx * sizeof(uint32_t);
            // >>> NEW
            size_t junctionVertBytes = numJunctionVerts * floatsPerVertex * sizeof(float);
            size_t junctionIdxBytes = numJunctionIdx * sizeof(uint32_t);

            size_t expectedRemaining = centerVertBytes + centerIdxBytes + edgeVertBytes + edgeIdxBytes + junctionVertBytes + junctionIdxBytes;
            size_t resultBytes = off + expectedRemaining;
            if (resultBytes > fileSize)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[ProceduralRoadComponent] File size mismatch: need " + Ogre::StringConverter::toString(off + expectedRemaining) + " bytes, file has " + Ogre::StringConverter::toString(fileSize));
                return false;
            }

            this->cachedCenterVertices.resize(numCenterVerts * floatsPerVertex);
            this->cachedCenterIndices.resize(numCenterIdx);
            this->cachedEdgeVertices.resize(numEdgeVerts * floatsPerVertex);
            this->cachedEdgeIndices.resize(numEdgeIdx);
            // >>> NEW
            this->cachedJunctionVertices.resize(numJunctionVerts * floatsPerVertex);
            this->cachedJunctionIndices.resize(numJunctionIdx);

            if (centerVertBytes > 0)
            {
                memcpy(this->cachedCenterVertices.data(), &buffer[off], centerVertBytes);
            }
            off += centerVertBytes;

            if (centerIdxBytes > 0)
            {
                memcpy(this->cachedCenterIndices.data(), &buffer[off], centerIdxBytes);
            }
            off += centerIdxBytes;

            if (edgeVertBytes > 0)
            {
                memcpy(this->cachedEdgeVertices.data(), &buffer[off], edgeVertBytes);
            }
            off += edgeVertBytes;

            if (edgeIdxBytes > 0)
            {
                memcpy(this->cachedEdgeIndices.data(), &buffer[off], edgeIdxBytes);
            }
            off += edgeIdxBytes;

            // >>> NEW: junction vertex / index data
            if (junctionVertBytes > 0)
            {
                memcpy(this->cachedJunctionVertices.data(), &buffer[off], junctionVertBytes);
            }
            off += junctionVertBytes;

            if (junctionIdxBytes > 0)
            {
                memcpy(this->cachedJunctionIndices.data(), &buffer[off], junctionIdxBytes);
            }
            off += junctionIdxBytes;

            this->cachedNumCenterVertices = numCenterVerts;
            this->cachedNumEdgeVertices = numEdgeVerts;
            this->cachedNumJunctionVertices = numJunctionVerts;

            std::vector<float> cv = this->cachedCenterVertices;
            std::vector<Ogre::uint32> ci = this->cachedCenterIndices;
            std::vector<float> ev = this->cachedEdgeVertices;
            std::vector<Ogre::uint32> ei = this->cachedEdgeIndices;
            std::vector<float> jv = this->cachedJunctionVertices;
            std::vector<Ogre::uint32> ji = this->cachedJunctionIndices;
            size_t ncv = this->cachedNumCenterVertices;
            size_t nev = this->cachedNumEdgeVertices;
            size_t njv = this->cachedNumJunctionVertices;

            GraphicsModule::RenderCommand renderCommand = [this, cv, ci, ncv, ev, ei, nev, jv, ji, njv, origin]()
            {
                this->createRoadMeshInternal(cv, ci, ncv, ev, ei, nev, jv, ji, njv, origin);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralRoadComponent::loadRoadDataFromFile");

            if (!this->roadSegments.empty())
            {
                const RoadSegment& lastSegment = this->roadSegments.back();
                if (!lastSegment.controlPoints.empty())
                {
                    const RoadControlPoint& lastCP = lastSegment.controlPoints.back();

                    this->loadedRoadEndpoint = lastCP.position;
                    this->loadedRoadEndpointHeight = lastCP.smoothedHeight;
                    this->hasLoadedRoadEndpoint = true;

                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                        "[ProceduralRoadComponent] Loaded road endpoint for continuation: " + Ogre::StringConverter::toString(this->loadedRoadEndpoint) + ", height: " + Ogre::StringConverter::toString(this->loadedRoadEndpointHeight));
                }
            }

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Load complete: " + filePath);
            return true;
        }
        catch (const std::exception& e)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Exception loading: " + Ogre::String(e.what()));
            return false;
        }
    }

    std::vector<unsigned char> ProceduralRoadComponent::getRoadData(void) const
    {
        std::vector<unsigned char> result;

        if (this->roadSegments.empty() && this->cachedCenterVertices.empty())
        {
            return result;
        }

        uint32_t numSegments = static_cast<uint32_t>(this->roadSegments.size());
        uint32_t numCenterVerts = static_cast<uint32_t>(this->cachedNumCenterVertices);
        uint32_t numCenterIdx = static_cast<uint32_t>(this->cachedCenterIndices.size());
        uint32_t numEdgeVerts = static_cast<uint32_t>(this->cachedNumEdgeVertices);
        uint32_t numEdgeIdx = static_cast<uint32_t>(this->cachedEdgeIndices.size());
        // >>> NEW
        uint32_t numJunctionVerts = static_cast<uint32_t>(this->cachedNumJunctionVertices);
        uint32_t numJunctionIdx = static_cast<uint32_t>(this->cachedJunctionIndices.size());

        const size_t floatsPerVertex = 8;

        size_t segmentDataSize = 0;
        for (const auto& seg : this->roadSegments)
        {
            segmentDataSize += 1;
            segmentDataSize += 4;
            segmentDataSize += 4;
            segmentDataSize += seg.controlPoints.size() * 20;
        }

        // >>> CHANGED: 41 -> 49
        size_t headerSize = 49;
        size_t centerVertBytes = numCenterVerts * floatsPerVertex * sizeof(float);
        size_t centerIdxBytes = numCenterIdx * sizeof(uint32_t);
        size_t edgeVertBytes = numEdgeVerts * floatsPerVertex * sizeof(float);
        size_t edgeIdxBytes = numEdgeIdx * sizeof(uint32_t);
        // >>> NEW
        size_t junctionVertBytes = numJunctionVerts * floatsPerVertex * sizeof(float);
        size_t junctionIdxBytes = numJunctionIdx * sizeof(uint32_t);

        size_t totalSize = headerSize + segmentDataSize + centerVertBytes + centerIdxBytes + edgeVertBytes + edgeIdxBytes + junctionVertBytes + junctionIdxBytes;

        result.resize(totalSize);
        size_t off = 0;

        uint32_t magic = ROADDATA_MAGIC;
        uint32_t version = ROADDATA_VERSION;
        memcpy(&result[off], &magic, 4);
        off += 4;
        memcpy(&result[off], &version, 4);
        off += 4;
        memcpy(&result[off], &this->cachedRoadOrigin.x, 4);
        off += 4;
        memcpy(&result[off], &this->cachedRoadOrigin.y, 4);
        off += 4;
        memcpy(&result[off], &this->cachedRoadOrigin.z, 4);
        off += 4;
        memcpy(&result[off], &numSegments, 4);
        off += 4;
        memcpy(&result[off], &numCenterVerts, 4);
        off += 4;
        memcpy(&result[off], &numCenterIdx, 4);
        off += 4;
        memcpy(&result[off], &numEdgeVerts, 4);
        off += 4;
        memcpy(&result[off], &numEdgeIdx, 4);
        off += 4;
        // >>> NEW
        memcpy(&result[off], &numJunctionVerts, 4);
        off += 4;
        memcpy(&result[off], &numJunctionIdx, 4);
        off += 4;

        uint8_t posSet = this->originPositionSet ? 1 : 0;
        result[off++] = posSet;

        for (const auto& seg : this->roadSegments)
        {
            uint8_t curved = seg.isCurved ? 1 : 0;
            result[off++] = curved;

            memcpy(&result[off], &seg.curvature, 4);
            off += 4;

            uint32_t numCPs = static_cast<uint32_t>(seg.controlPoints.size());
            memcpy(&result[off], &numCPs, 4);
            off += 4;

            for (const auto& cp : seg.controlPoints)
            {
                memcpy(&result[off], &cp.position.x, 4);
                off += 4;
                memcpy(&result[off], &cp.position.y, 4);
                off += 4;
                memcpy(&result[off], &cp.position.z, 4);
                off += 4;
                memcpy(&result[off], &cp.groundHeight, 4);
                off += 4;
                memcpy(&result[off], &cp.smoothedHeight, 4);
                off += 4;
            }
        }

        if (centerVertBytes > 0)
        {
            memcpy(&result[off], this->cachedCenterVertices.data(), centerVertBytes);
        }
        off += centerVertBytes;

        if (centerIdxBytes > 0)
        {
            memcpy(&result[off], this->cachedCenterIndices.data(), centerIdxBytes);
        }
        off += centerIdxBytes;

        if (edgeVertBytes > 0)
        {
            memcpy(&result[off], this->cachedEdgeVertices.data(), edgeVertBytes);
        }
        off += edgeVertBytes;

        if (edgeIdxBytes > 0)
        {
            memcpy(&result[off], this->cachedEdgeIndices.data(), edgeIdxBytes);
        }
        off += edgeIdxBytes;

        // >>> NEW: junction vertex / index data
        if (junctionVertBytes > 0)
        {
            memcpy(&result[off], this->cachedJunctionVertices.data(), junctionVertBytes);
        }
        off += junctionVertBytes;

        if (junctionIdxBytes > 0)
        {
            memcpy(&result[off], this->cachedJunctionIndices.data(), junctionIdxBytes);
        }
        off += junctionIdxBytes;

        return result;
    }

    bool ProceduralRoadComponent::getNearestPointOnRoad(const Ogre::Vector3& worldPos, Ogre::Real maxRadius, Ogre::Vector3& outPoint) const
    {
        if (true == this->roadSegments.empty())
        {
            return false;
        }

        // World -> this road's own local space (pure rotation, no origin).
        const Ogre::Vector3 localPos = this->roadFrame.Inverse() * worldPos;
        const Ogre::Vector2 p(localPos.x, localPos.z);

        Ogre::Real bestDist = maxRadius;
        int bestSeg = -1;
        bool bestIsFront = true;

        for (int si = 0; si < static_cast<int>(this->roadSegments.size()); ++si)
        {
            const RoadSegment& seg = this->roadSegments[si];
            if (seg.controlPoints.size() < 2)
            {
                continue;
            }

            // Check FRONT endpoint only -- mirrors detectSnapToRoad exactly.
            {
                const Ogre::Vector2 ep(seg.controlPoints.front().position.x, seg.controlPoints.front().position.z);
                const Ogre::Real dist = ep.distance(p);
                if (dist < bestDist)
                {
                    bestDist = dist;
                    bestSeg = si;
                    bestIsFront = true;
                }
            }

            // Check BACK endpoint only.
            {
                const Ogre::Vector2 ep(seg.controlPoints.back().position.x, seg.controlPoints.back().position.z);
                const Ogre::Real dist = ep.distance(p);
                if (dist < bestDist)
                {
                    bestDist = dist;
                    bestSeg = si;
                    bestIsFront = false;
                }
            }
        }

        if (bestSeg < 0)
        {
            return false;
        }

        const RoadSegment& matchedSeg = this->roadSegments[static_cast<size_t>(bestSeg)];
        Ogre::Vector3 bestLocal;

        if (true == bestIsFront)
        {
            bestLocal = matchedSeg.controlPoints.front().position;
            bestLocal.y = matchedSeg.controlPoints.front().smoothedHeight;
        }
        else
        {
            bestLocal = matchedSeg.controlPoints.back().position;
            bestLocal.y = matchedSeg.controlPoints.back().smoothedHeight;
        }

        // Local -> world for the caller.
        outPoint = this->roadFrame * bestLocal;
        return true;
    }

    void ProceduralRoadComponent::addRoadSegment(const Ogre::Vector3& start, const Ogre::Vector3& end)
    {
        if (false == this->roadFrameSet && false == this->hasRoadOrigin && true == this->roadSegments.empty())
        {
            // No click/camera context exists here (this
            // is the scripted/city entry point, not a mouse event), so run a
            // small dedicated vertical probe raycast at 'start' (world -Y,
            // since no frame exists yet) purely to find what GameObject is
            // underneath and check it for PlanetTerraComponentBase — same
            // check as mousePressed, just via a fresh raycast instead of an
            // already-available hitMovableObject.
            // NOTE for city callers: buildCityRoadNetwork() already calls
            // setRoadFrame(cityFrame) BEFORE the first addRoadSegment, so
            // roadFrameSet is already true by the time we get here and this
            // whole block is skipped for city-owned roads — this probe only
            // ever runs for a standalone/scripted caller that never supplied
            // a frame explicitly.
            bool isPlanet = false;
            Ogre::Vector3 planetCenter = Ogre::Vector3::ZERO;
            {
                Ogre::Vector3 probeHit = Ogre::Vector3::ZERO;
                Ogre::MovableObject* probeMovable = nullptr;
                Ogre::Real probeDist = 0.0f;
                Ogre::Vector3 probeNormal = Ogre::Vector3::ZERO;

                Ogre::Ray downRay(start + Ogre::Vector3::UNIT_Y * 1000.0f, Ogre::Vector3::NEGATIVE_UNIT_Y);
                this->groundQuery->setRay(downRay);
                this->groundQuery->setSortByDistance(true);

                const bool probeHitFound =
                    MathHelper::getInstance()->getRaycastFromPoint(this->groundQuery, AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera(), probeHit, (size_t&)probeMovable, probeDist, probeNormal, nullptr, false);

                if (true == probeHitFound && nullptr != probeMovable)
                {
                    const Ogre::Any& userAny = probeMovable->getUserObjectBindings().getUserAny();
                    if (false == userAny.isEmpty())
                    {
                        GameObject* probeGameObject = nullptr;
                        try
                        {
                            probeGameObject = Ogre::any_cast<GameObject*>(userAny);
                        }
                        catch (Ogre::Exception&)
                        {
                        }

                        if (nullptr != probeGameObject)
                        {
                            const auto& planetCompPtr = NOWA::makeStrongPtr(probeGameObject->getComponent<PlanetTerraComponentBase>());
                            if (planetCompPtr)
                            {
                                isPlanet = true;
                                planetCenter = probeGameObject->getSceneNode()->_getDerivedPositionUpdated();
                            }
                        }
                    }
                }
            }

            this->roadFrame = this->deriveRoadFrame(start, this->roadFrame, isPlanet, planetCenter);
            this->roadFrameSet = true;
        }

        // World -> road-local (pure rotation, no origin).
        // With roadFrame == IDENTITY this is a no-op and everything below is
        // byte-identical to the previous implementation.
        const Ogre::Quaternion invFrame = this->roadFrame.Inverse();
        const Ogre::Vector3 localStart = invFrame * start;
        const Ogre::Vector3 localEnd = invFrame * end;

        RoadSegment seg;
        seg.isCurved = false;
        seg.curvature = 0.0f;

        RoadControlPoint cpStart;
        cpStart.position = localStart;
        cpStart.position.y = 0.0f;
        // No ternary; fallback uses the LOCAL height the
        // caller provided (localStart.y = height along frame up), matching the
        // local heights getGroundHeightCached now returns.
        if (true == this->adaptToGround->getBool())
        {
            cpStart.groundHeight = this->getGroundHeightCached(localStart);
        }
        else
        {
            cpStart.groundHeight = localStart.y;
        }
        cpStart.smoothedHeight = cpStart.groundHeight;
        cpStart.bankingAngle = 0.0f;
        cpStart.distFromStart = 0.0f;

        RoadControlPoint cpEnd;
        cpEnd.position = localEnd;
        cpEnd.position.y = 0.0f;
        if (true == this->adaptToGround->getBool())
        {
            cpEnd.groundHeight = this->getGroundHeightCached(localEnd);
        }
        else
        {
            cpEnd.groundHeight = localEnd.y;
        }
        cpEnd.smoothedHeight = cpEnd.groundHeight;
        cpEnd.bankingAngle = 0.0f;
        // Rotation preserves distances — local distance == world distance.
        cpEnd.distFromStart = localStart.distance(localEnd);

        // Pre-warm the height cache for all intermediate subdivision points.
        // rebuildMesh() samples at terrainSampleInterval spacing — if those points are
        // already cached, a later delete (or any full rebuild) fires ZERO new raycasts.
        // Only genuinely new points on new segments miss cache.
        // Interpolation runs in LOCAL space so the cache keys
        // match exactly what rebuildMesh will ask for.
        if (true == this->adaptToGround->getBool())
        {
            const Ogre::Real interval = std::max(0.5f, this->terrainSampleInterval->getReal());
            const Ogre::Real segLen = localStart.distance(localEnd);
            const int numSubs = std::max(2, static_cast<int>(segLen / interval) + 1);
            for (int si = 1; si < numSubs - 1; ++si)
            {
                const Ogre::Real t = static_cast<Ogre::Real>(si) / static_cast<Ogre::Real>(numSubs - 1);
                const Ogre::Vector3 mid(localStart.x * (1.0f - t) + localEnd.x * t, 0.0f, localStart.z * (1.0f - t) + localEnd.z * t);
                this->getGroundHeightCached(mid); // populates cache — result discarded here
            }
        }

        if (false == this->hasRoadOrigin)
        {
            // roadOrigin is stored in LOCAL space now.
            // World position of the road node = roadFrame * roadOrigin
            // (applied in createRoadMeshInternal).
            this->roadOrigin = localStart;
            this->roadOrigin.y = cpStart.groundHeight;
            this->hasRoadOrigin = true;
        }

        seg.controlPoints.push_back(cpStart);
        seg.controlPoints.push_back(cpEnd);
        this->roadSegments.push_back(seg);
        if (false == this->bBatchMode)
        {
            this->rebuildMesh();
        }
        this->updateContinuationPoint();
    }

    int ProceduralRoadComponent::getSegmentCount(void) const
    {
        return static_cast<int>(this->roadSegments.size());
    }

    void ProceduralRoadComponent::getSegmentWorldPolylines(std::vector<std::vector<Ogre::Vector3>>& outPolylines) const
    {
        outPolylines.clear();
        outPolylines.reserve(this->roadSegments.size());
        for (const RoadSegment& segment : this->roadSegments)
        {
            std::vector<Ogre::Vector3> polyline;
            polyline.reserve(segment.controlPoints.size());
            for (const RoadControlPoint& controlPoint : segment.controlPoints)
            {
                // Control points are road-local (pure rotation by roadFrame, height along the frame up axis)
                polyline.push_back(this->roadFrame * Ogre::Vector3(controlPoint.position.x, controlPoint.smoothedHeight, controlPoint.position.z));
            }
            if (polyline.size() >= 2u)
            {
                outPolylines.push_back(std::move(polyline));
            }
        }
    }

    void ProceduralRoadComponent::setRoadData(const std::vector<unsigned char>& data)
    {
        this->destroyRoadMesh();

        if (data.empty())
        {
            this->roadSegments.clear();
            this->cachedCenterVertices.clear();
            this->cachedCenterIndices.clear();
            this->cachedEdgeVertices.clear();
            this->cachedEdgeIndices.clear();
            // >>> NEW
            this->cachedJunctionVertices.clear();
            this->cachedJunctionIndices.clear();
            this->cachedNumCenterVertices = 0;
            this->cachedNumEdgeVertices = 0;
            this->cachedNumJunctionVertices = 0;
            this->hasRoadOrigin = false;
            return;
        }

        // >>> CHANGED: 41 -> 49
        if (data.size() < 49)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] setRoadData: buffer too small");
            return;
        }

        size_t off = 0;

        uint32_t magic, version;
        memcpy(&magic, &data[off], 4);
        off += 4;
        memcpy(&version, &data[off], 4);
        off += 4;

        if (magic != ROADDATA_MAGIC || version != ROADDATA_VERSION)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] setRoadData: invalid magic/version");
            return;
        }

        Ogre::Vector3 origin;
        memcpy(&origin.x, &data[off], 4);
        off += 4;
        memcpy(&origin.y, &data[off], 4);
        off += 4;
        memcpy(&origin.z, &data[off], 4);
        off += 4;

        uint32_t numSegments, numCenterVerts, numCenterIdx, numEdgeVerts, numEdgeIdx;
        memcpy(&numSegments, &data[off], 4);
        off += 4;
        memcpy(&numCenterVerts, &data[off], 4);
        off += 4;
        memcpy(&numCenterIdx, &data[off], 4);
        off += 4;
        memcpy(&numEdgeVerts, &data[off], 4);
        off += 4;
        memcpy(&numEdgeIdx, &data[off], 4);
        off += 4;
        // >>> NEW
        uint32_t numJunctionVerts, numJunctionIdx;
        memcpy(&numJunctionVerts, &data[off], 4);
        off += 4;
        memcpy(&numJunctionIdx, &data[off], 4);
        off += 4;

        uint8_t posSet = data[off++];
        this->originPositionSet = (posSet != 0);

        this->roadSegments.clear();
        for (uint32_t i = 0; i < numSegments; ++i)
        {
            if (off >= data.size())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] setRoadData: unexpected end of buffer at segment " + Ogre::StringConverter::toString(i));
                return;
            }

            RoadSegment seg;
            seg.isCurved = (data[off++] != 0);

            memcpy(&seg.curvature, &data[off], 4);
            off += 4;

            uint32_t numCPs;
            memcpy(&numCPs, &data[off], 4);
            off += 4;

            for (uint32_t j = 0; j < numCPs; ++j)
            {
                RoadControlPoint cp;
                memcpy(&cp.position.x, &data[off], 4);
                off += 4;
                memcpy(&cp.position.y, &data[off], 4);
                off += 4;
                memcpy(&cp.position.z, &data[off], 4);
                off += 4;
                memcpy(&cp.groundHeight, &data[off], 4);
                off += 4;
                memcpy(&cp.smoothedHeight, &data[off], 4);
                off += 4;
                cp.bankingAngle = 0.0f;
                cp.distFromStart = 0.0f;
                seg.controlPoints.push_back(cp);
            }

            this->roadSegments.push_back(seg);
        }

        this->cachedRoadOrigin = origin;
        this->roadOrigin = origin;
        this->hasRoadOrigin = (numSegments > 0);

        const size_t floatsPerVertex = 8;
        size_t centerVertBytes = numCenterVerts * floatsPerVertex * sizeof(float);
        size_t centerIdxBytes = numCenterIdx * sizeof(uint32_t);
        size_t edgeVertBytes = numEdgeVerts * floatsPerVertex * sizeof(float);
        size_t edgeIdxBytes = numEdgeIdx * sizeof(uint32_t);
        // >>> NEW
        size_t junctionVertBytes = numJunctionVerts * floatsPerVertex * sizeof(float);
        size_t junctionIdxBytes = numJunctionIdx * sizeof(uint32_t);

        if (off + centerVertBytes + centerIdxBytes + edgeVertBytes + edgeIdxBytes + junctionVertBytes + junctionIdxBytes > data.size())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] setRoadData: buffer too small for vertex data");
            return;
        }

        this->cachedCenterVertices.resize(numCenterVerts * floatsPerVertex);
        this->cachedCenterIndices.resize(numCenterIdx);
        this->cachedEdgeVertices.resize(numEdgeVerts * floatsPerVertex);
        this->cachedEdgeIndices.resize(numEdgeIdx);
        // >>> NEW
        this->cachedJunctionVertices.resize(numJunctionVerts * floatsPerVertex);
        this->cachedJunctionIndices.resize(numJunctionIdx);

        if (centerVertBytes > 0)
        {
            memcpy(this->cachedCenterVertices.data(), &data[off], centerVertBytes);
        }
        off += centerVertBytes;

        if (centerIdxBytes > 0)
        {
            memcpy(this->cachedCenterIndices.data(), &data[off], centerIdxBytes);
        }
        off += centerIdxBytes;

        if (edgeVertBytes > 0)
        {
            memcpy(this->cachedEdgeVertices.data(), &data[off], edgeVertBytes);
        }
        off += edgeVertBytes;

        if (edgeIdxBytes > 0)
        {
            memcpy(this->cachedEdgeIndices.data(), &data[off], edgeIdxBytes);
        }
        off += edgeIdxBytes;

        // >>> NEW: junction vertex / index data
        if (junctionVertBytes > 0)
        {
            memcpy(this->cachedJunctionVertices.data(), &data[off], junctionVertBytes);
        }
        off += junctionVertBytes;

        if (junctionIdxBytes > 0)
        {
            memcpy(this->cachedJunctionIndices.data(), &data[off], junctionIdxBytes);
        }
        off += junctionIdxBytes;

        this->cachedNumCenterVertices = numCenterVerts;
        this->cachedNumEdgeVertices = numEdgeVerts;
        this->cachedNumJunctionVertices = numJunctionVerts;

        if (numCenterVerts > 0 || numEdgeVerts > 0 || numJunctionVerts > 0)
        {
            std::vector<float> cv = this->cachedCenterVertices;
            std::vector<Ogre::uint32> ci = this->cachedCenterIndices;
            std::vector<float> ev = this->cachedEdgeVertices;
            std::vector<Ogre::uint32> ei = this->cachedEdgeIndices;
            std::vector<float> jv = this->cachedJunctionVertices;
            std::vector<Ogre::uint32> ji = this->cachedJunctionIndices;
            size_t ncv = this->cachedNumCenterVertices;
            size_t nev = this->cachedNumEdgeVertices;
            size_t njv = this->cachedNumJunctionVertices;

            GraphicsModule::RenderCommand renderCommand = [this, cv, ci, ncv, ev, ei, nev, jv, ji, njv, origin]()
            {
                this->createRoadMeshInternal(cv, ci, ncv, ev, ei, nev, jv, ji, njv, origin);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralRoadComponent::setRoadData");
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] setRoadData: restored " + Ogre::StringConverter::toString(numSegments) + " segments, " + Ogre::StringConverter::toString(numCenterVerts) +
                                                                               " center verts, " + Ogre::StringConverter::toString(numEdgeVerts) + " edge verts, " + Ogre::StringConverter::toString(numJunctionVerts) + " junction verts");
    }

    void ProceduralRoadComponent::deleteRoadDataFile(void)
    {
        std::filesystem::path relativePath(this->getRoadDataFilePath());

        // Resolve against current working directory
        std::filesystem::path absolutePath = std::filesystem::absolute(relativePath);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Working dir: " + std::filesystem::current_path().string());

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Absolute delete path: " + absolutePath.string());

        if (!std::filesystem::exists(absolutePath))
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] File does not exist at resolved location.");
            return;
        }

        std::error_code ec;
        bool removed = std::filesystem::remove(absolutePath, ec);

        if (ec)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Delete failed: " + ec.message());
            return;
        }

        if (removed)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] File deleted successfully.");
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Remove returned false.");
        }

        // Safety check
        if (std::filesystem::exists(absolutePath))
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] WARNING: File still exists after deletion.");
        }
    }

    void ProceduralRoadComponent::handleMeshModifyMode(NOWA::EventDataPtr eventData)
    {
        auto castEventData = boost::static_pointer_cast<EventDataEditorMode>(eventData);

        this->isEditorMeshModifyMode = (castEventData->getManipulationMode() == EditorManager::EDITOR_MESH_MODIFY_MODE);

        if (true == castEventData->hasEditFocusClaim() && castEventData->getGameObjectId() == this->gameObjectPtr->getId())
        {
            this->editFocusOwner = castEventData->getComponentClassName();
        }

        this->updateModificationState();
    }

    void ProceduralRoadComponent::handleGameObjectSelected(NOWA::EventDataPtr eventData)
    {
        auto castEventData = boost::static_pointer_cast<EventDataGameObjectSelected>(eventData);

        if (castEventData->getGameObjectId() == this->gameObjectPtr->getId())
        {
            this->isSelected = castEventData->getIsSelected();
            if (false == this->isSelected)
            {
                this->setEditMode("Object");
                return;
            }
        }
        else if (castEventData->getIsSelected())
        {
            this->isSelected = false;
        }

        if (false == castEventData->getIsPartOfMultiSelection())
        {
            const bool segmentMode = (this->getEditModeEnum() == EditMode::SEGMENT);
            if (true == segmentMode)
            {
                // Go directly to mesh modify mode when switching to Segment edit mode, so the user can immediately select segments
                boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(NOWA::EditorManager::EDITOR_MESH_MODIFY_MODE, this->gameObjectPtr->getId(), ProceduralRoadComponent::getStaticClassName()));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
            }
        }

        this->updateModificationState();
    }

    void ProceduralRoadComponent::handleComponentManuallyDeleted(NOWA::EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataDeleteComponent> castEventData = boost::static_pointer_cast<EventDataDeleteComponent>(eventData);
        // Found the game object
        if (this->gameObjectPtr->getId() == castEventData->getGameObjectId())
        {
            if (this->getClassName() == castEventData->getComponentName())
            {
                this->deleteRoadDataFile();
            }
        }
    }

    void ProceduralRoadComponent::addInputListener(void)
    {
        const Ogre::String listenerName = ProceduralRoadComponent::getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        if (auto* core = InputDeviceCore::getSingletonPtr())
        {
            core->addKeyListener(this, listenerName);
            core->addMouseListener(this, listenerName);
        }
    }

    void ProceduralRoadComponent::removeInputListener(void)
    {
        const Ogre::String listenerName = ProceduralRoadComponent::getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        if (auto* core = InputDeviceCore::getSingletonPtr())
        {
            core->removeKeyListener(listenerName);
            core->removeMouseListener(listenerName);
        }
    }

    void ProceduralRoadComponent::updateModificationState(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] updateModificationState: activated=" + Ogre::StringConverter::toString(this->activated->getBool()) +
                                                                               " meshModifyMode=" + Ogre::StringConverter::toString(this->isEditorMeshModifyMode) + " selected=" + Ogre::StringConverter::toString(this->isSelected) +
                                                                               " editMode=" + this->editMode->getListSelectedValue());

        const bool shouldBeActive = this->activated->getBool() && this->isEditorMeshModifyMode && this->isSelected && this->isEditFocusOwner();

        if (shouldBeActive)
        {
            this->addInputListener();

            if (false == this->roadSegments.empty())
            {
                this->updateContinuationPoint();
            }

            // Refresh overlay whenever we become active — covers the case where
            // the user set Segment mode first, THEN clicked into mesh-modify mode.
            this->scheduleSegmentOverlayUpdate();
        }
        else
        {
            this->removeInputListener();

            if (this->buildState == BuildState::DRAGGING)
            {
                this->cancelRoad();
            }

            // Clear overlay when losing focus
            this->selectedSegmentIndex = -1;
            this->scheduleSegmentOverlayUpdate();
        }
    }

    // ------------------------------------------------------------------------
    // A3 — getRoadConnectionPoint: stored points are LOCAL now, callers
    // (ProceduralCityComponent::connectExternalRoad) expect WORLD — wrap on
    // the way out.  The empty-case node position is already world.
    // ------------------------------------------------------------------------
    Ogre::Vector3 ProceduralRoadComponent::getRoadConnectionPoint(bool atStart) const
    {
        if (this->roadSegments.empty())
        {
            return this->gameObjectPtr->getSceneNode()->_getDerivedPositionUpdated();
        }

        if (atStart)
        {
            // cp.position / smoothedHeight are ROAD-LOCAL (see addRoadSegment).
            // Transform local -> world for the caller.
            const RoadControlPoint& cp = this->roadSegments.front().controlPoints.front();
            return this->roadFrame * Ogre::Vector3(cp.position.x, cp.smoothedHeight, cp.position.z);
        }
        else
        {
            // loadedRoadEndpoint / loadedRoadEndpointHeight are ROAD-LOCAL
            // (maintained by updateContinuationPoint from local control points).
            // Transform local -> world for the caller.
            return this->roadFrame * Ogre::Vector3(this->loadedRoadEndpoint.x, this->loadedRoadEndpointHeight, this->loadedRoadEndpoint.z);
        }
    }

    // ------------------------------------------------------------------------
    // A4 — getRoadApproachDirection: direction computed from LOCAL points —
    // rotate into world for external callers.
    // ------------------------------------------------------------------------
    Ogre::Vector3 ProceduralRoadComponent::getRoadApproachDirection(bool atStart) const
    {
        if (this->roadSegments.empty())
        {
            return Ogre::Vector3::UNIT_Z;
        }

        Ogre::Vector3 dir;
        if (atStart)
        {
            // Direction pointing AWAY from the city at the start = reverse of
            // the first segment's travel direction.
            const auto& cps = this->roadSegments.front().controlPoints;
            if (cps.size() >= 2)
            {
                dir = cps[0].position - cps[1].position; // reversed = away from city
            }
            else
            {
                dir = -Ogre::Vector3::UNIT_Z;
            }
        }
        else
        {
            // Direction pointing AWAY from city at end = same as last segment's direction.
            const auto& cps = this->roadSegments.back().controlPoints;
            const size_t n = cps.size();
            if (n >= 2)
            {
                dir = cps[n - 1].position - cps[n - 2].position;
            }
            else
            {
                dir = Ogre::Vector3::UNIT_Z;
            }
        }

        dir.y = 0.0f;
        if (dir.isZeroLength())
        {
            return Ogre::Vector3::UNIT_Z;
        }

        dir.normalise();
        // local direction -> world direction.
        return this->roadFrame * dir;
    }

    // ------------------------------------------------------------------------
    // A6 — addRoadSegmentBatch: same world -> local conversion as
    // addRoadSegment (no caller in this file currently, but the public
    // contract stays WORLD — keep it consistent so a future caller works).
    // ------------------------------------------------------------------------
    void ProceduralRoadComponent::addRoadSegmentBatch(const Ogre::Vector3& start, const Ogre::Vector3& end)
    {
        // Identical to addRoadSegment() but WITHOUT the rebuildMesh() call.
        // After adding all segments, call finalizeBatch() once to build the mesh.

        // world -> road-local at the entry boundary.
        const Ogre::Quaternion invFrame = this->roadFrame.Inverse();
        const Ogre::Vector3 localStart = invFrame * start;
        const Ogre::Vector3 localEnd = invFrame * end;

        if (!this->originPositionSet)
        {
            this->roadOrigin = localStart;
            this->roadOrigin.y = 0.0f;
            this->originPositionSet = true;
        }

        RoadSegment seg;
        seg.isCurved = false;
        seg.curvature = 0.5f;

        RoadControlPoint cp0;
        cp0.position = localStart;
        cp0.groundHeight = this->getGroundHeight(localStart);
        cp0.smoothedHeight = cp0.groundHeight;
        seg.controlPoints.push_back(cp0);

        RoadControlPoint cp1;
        cp1.position = localEnd;
        cp1.groundHeight = this->getGroundHeight(localEnd);
        cp1.smoothedHeight = cp1.groundHeight;
        seg.controlPoints.push_back(cp1);

        this->roadSegments.push_back(std::move(seg));
        this->updateContinuationPoint();
        // NOTE: rebuildMesh() intentionally NOT called here
    }

    void ProceduralRoadComponent::finalizeBatch(void)
    {
        // Rebuild mesh once after all batch segments have been added.
        this->rebuildMesh();
    }

    void ProceduralRoadComponent::beginBatch(void)
    {
        this->bBatchMode = true;
    }

    void ProceduralRoadComponent::endBatch(void)
    {
        this->bBatchMode = false;
        this->rebuildMesh();
    }

    void ProceduralRoadComponent::setRoadFrame(const Ogre::Quaternion& frame)
    {
        // Mark the frame as externally owned (by the city).  deriveRoadFrame's auto-derivation (mousePressed / addRoadSegment) only fires when this is still false.
        this->roadFrameSet = true;

        // changing the frame changes the raycast direction, so every cached
        // ground height becomes invalid.
        if (false == frame.equals(this->roadFrame, Ogre::Radian(0.0001f)))
        {
            this->groundHeightCache.clear();
        }
        this->roadFrame = frame;
    }

    Ogre::Quaternion ProceduralRoadComponent::deriveRoadFrame(const Ogre::Vector3& origin, const Ogre::Quaternion& currentOrientation, bool isPlanet, const Ogre::Vector3& planetCenter) const
    {
        if (false == isPlanet)
        {
            return currentOrientation;
        }

        const Ogre::Vector3 radialUp = (origin - planetCenter).normalisedCopy();
        // Preserve heading: project currentOrientation's forward axis onto the
        // tangent plane of the planet at 'origin'.
        const Ogre::Vector3 curForward = currentOrientation * Ogre::Vector3::UNIT_Z;
        Ogre::Vector3 tangentForward = curForward - radialUp * curForward.dotProduct(radialUp);
        if (tangentForward.squaredLength() < 1e-6f)
        {
            // Forward is parallel to the radial — pick any stable tangent.
            tangentForward = radialUp.perpendicular();
        }
        tangentForward.normalise();
        Ogre::Vector3 tangentRight = radialUp.crossProduct(tangentForward);
        tangentRight.normalise();
        return Ogre::Quaternion(tangentRight, radialUp, tangentForward);
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Utility Functions
    ///////////////////////////////////////////////////////////////////////////////////////////////

    Ogre::Vector3 ProceduralRoadComponent::snapToGridFunc(const Ogre::Vector3& position)
    {
        if (!this->snapToGrid->getBool())
        {
            return position;
        }

        Ogre::Real gridSz = this->gridSize->getReal();

        return Ogre::Vector3(Ogre::Math::Floor(position.x / gridSz + 0.5f) * gridSz,
            position.y, // Don't snap Y
            Ogre::Math::Floor(position.z / gridSz + 0.5f) * gridSz);
    }

    ProceduralRoadComponent::RoadStyle ProceduralRoadComponent::getRoadStyleEnum(void) const
    {
        Ogre::String styleStr = this->roadStyle->getListSelectedValue();

        if (styleStr == "Paved")
        {
            return RoadStyle::PAVED;
        }
        else if (styleStr == "Highway")
        {
            return RoadStyle::HIGHWAY;
        }
        else if (styleStr == "Trail")
        {
            return RoadStyle::TRAIL;
        }
        else if (styleStr == "Dirt")
        {
            return RoadStyle::DIRT;
        }
        else if (styleStr == "Cobblestone")
        {
            return RoadStyle::COBBLESTONE;
        }

        return RoadStyle::PAVED;
    }

    ///////////////////////////////////////////////////////////////////////////
    // computeMiterData - Shared miter join computation
    //
    // Pre-computes per-point lateral offset direction and scale factor
    // so that adjacent quads share vertices perfectly on curves.
    ///////////////////////////////////////////////////////////////////////////

    std::vector<ProceduralRoadComponent::PointData> ProceduralRoadComponent::computeMiterData(const std::vector<RoadControlPoint>& points, bool isClosed)
    {
        const size_t n = points.size();
        std::vector<PointData> data(n);

        for (size_t i = 0; i < n; ++i)
        {
            Ogre::Vector3 dirPrev = Ogre::Vector3::ZERO;
            Ogre::Vector3 dirNext = Ogre::Vector3::ZERO;

            // Previous direction
            if (i > 0)
            {
                dirPrev = points[i].position - points[i - 1].position;
                dirPrev.y = 0.0f;
                if (dirPrev.squaredLength() > 0.0001f)
                {
                    dirPrev.normalise();
                }
                else
                {
                    dirPrev = Ogre::Vector3::ZERO;
                }
            }
            else if (isClosed && n >= 3)
            {
                // Wrap: use last->first direction
                dirPrev = points[0].position - points[n - 1].position;
                dirPrev.y = 0.0f;
                if (dirPrev.squaredLength() > 0.0001f)
                {
                    dirPrev.normalise();
                }
                else
                {
                    dirPrev = Ogre::Vector3::ZERO;
                }
            }

            // Next direction
            if (i < n - 1)
            {
                dirNext = points[i + 1].position - points[i].position;
                dirNext.y = 0.0f;
                if (dirNext.squaredLength() > 0.0001f)
                {
                    dirNext.normalise();
                }
                else
                {
                    dirNext = Ogre::Vector3::ZERO;
                }
            }
            else if (isClosed && n >= 3)
            {
                // Wrap: use last->first direction
                dirNext = points[0].position - points[n - 1].position;
                dirNext.y = 0.0f;
                if (dirNext.squaredLength() > 0.0001f)
                {
                    dirNext.normalise();
                }
                else
                {
                    dirNext = Ogre::Vector3::ZERO;
                }
            }

            // Average direction
            Ogre::Vector3 avgDir;
            if (dirPrev.squaredLength() < 0.0001f)
            {
                avgDir = dirNext;
            }
            else if (dirNext.squaredLength() < 0.0001f)
            {
                avgDir = dirPrev;
            }
            else
            {
                avgDir = (dirPrev + dirNext) * 0.5f;
            }

            if (avgDir.squaredLength() < 0.0001f)
            {
                avgDir = Ogre::Vector3::UNIT_Z;
            }

            avgDir.normalise();
            data[i].direction = avgDir;

            // Determine the "up" direction for the road cross-section.
            // On flat terrain UNIT_Y is correct. On a planet, the road
            // surface must tilt to match the local surface normal so that
            // "horizontal" roads align with the planet curvature exactly
            // like buildings do via gradientQ.
            //
            // points[i].position is ORIGIN-RELATIVE LOCAL; absolute-local =
            // position + roadOrigin (heights along frame up), world =
            // roadFrame * absolute-local. Radial height is measured ALONG
            // THE FRAME UP (not raw world Y) so this works identically on
            // flat terrain (frame == IDENTITY) and on BOTH planet
            // hemispheres.
            Ogre::Vector3 up = Ogre::Vector3::UNIT_Y;
            if (this->adaptToGround->getBool())
            {
                const Ogre::Vector3 absLocal(points[i].position.x + this->roadOrigin.x, points[i].smoothedHeight + this->roadOrigin.y, points[i].position.z + this->roadOrigin.z);
                const Ogre::Vector3 worldPos = this->roadFrame * absLocal;
                const Ogre::Vector3 frameUp = this->roadFrame * Ogre::Vector3::UNIT_Y;
                const Ogre::Real radialHeight = frameUp.dotProduct(worldPos);
                if (radialHeight > 50.0f && worldPos.squaredLength() > 2500.0f)
                {
                    // Planet normal expressed in LOCAL space (cross-section
                    // math below runs local).
                    const Ogre::Vector3 localNorm = this->roadFrame.Inverse() * worldPos.normalisedCopy();
                    // Only deviate from UNIT_Y when the surface is meaningfully tilted
                    if (localNorm.dotProduct(Ogre::Vector3::UNIT_Y) > 0.05f)
                    {
                        up = localNorm;
                    }
                }
            }

            // Perpendicular — width direction of the road cross-section.
            // Using the planet surface normal instead of UNIT_Y tilts horizontal
            // roads to lie on the sphere surface just as buildings do.
            Ogre::Vector3 perp = up.crossProduct(avgDir);
            if (perp.squaredLength() < 0.0001f)
            {
                perp = Ogre::Vector3::UNIT_X;
            }
            perp.normalise();

            // Miter scale: 1/cos(halfAngle)
            Ogre::Vector3 refDir = (dirNext.squaredLength() > 0.0001f) ? dirNext : dirPrev;
            Ogre::Vector3 refPerp = up.crossProduct(refDir);
            if (refPerp.squaredLength() > 0.0001f)
            {
                refPerp.normalise();
            }
            else
            {
                refPerp = perp;
            }

            Ogre::Real dotVal = perp.dotProduct(refPerp);
            Ogre::Real miterScale = 1.0f;
            if (dotVal > 0.25f)
            {
                miterScale = 1.0f / dotVal;
            }
            else
            {
                miterScale = 4.0f;
            }

            miterScale = Ogre::Math::Clamp(miterScale, 1.0f, 3.0f);

            data[i].miterPerp = perp;
            data[i].miterScale = miterScale;
        }

        // ── Second pass: fix genuine offset self-intersections, and ONLY those ──
        // The first pass above only accounts for the JOIN ANGLE at each point. A
        // smoothly curving spline made of many shallow-angle steps can still have
        // a tight EFFECTIVE radius that makes the offset curve fold back on
        // itself on the INSIDE of the turn, even though miterScale stays near
        // 1.0 there (a shallow angle at every single step). This pass detects
        // an ACTUAL fold directly: does the offset curve's motion from the
        // previous point to this one reverse direction relative to the
        // centreline's own travel direction? That can only happen at a genuine
        // self-intersection, never on an ordinary straight or gently curving
        // stretch, so only the specific point(s) that actually fold get touched.
        //
        // Both data[i-1] (earlier point) and data[i] (later point) are tried
        // independently when a fold is detected -- fixes the left-turn/
        // right-turn asymmetry the single-sided version had (which side a
        // real fold is rooted on depends on curve winding direction).
        //
        // >>> ITERATIVE FIX: a single forward pass can have a LATER shrink
        // (of data[i-1] while checking pair i) silently invalidate an
        // EARLIER pair-check that already passed using data[i-1]'s original,
        // larger value -- the loop never revisits earlier pairs to confirm
        // they still hold. This is exactly why adding one more waypoint
        // could retroactively break an already-fine joint further back.
        // Repeating the whole pass until a full sweep makes no further
        // changes (or a small cap is hit) lets every pair get re-verified
        // against the CURRENT values, so a late shrink can no longer leave
        // an earlier joint silently broken.
        const Ogre::Real totalHalfWidth = (this->roadWidth->getReal() * 0.5f) + this->edgeWidth->getReal();
        if (totalHalfWidth > 0.001f && n >= 2)
        {
            const int maxRelaxationPasses = 6;
            for (int pass = 0; pass < maxRelaxationPasses; ++pass)
            {
                bool anyChange = false;

                for (size_t i = 1; i < n; ++i)
                {
                    const Ogre::Vector3 centreDir = points[i].position - points[i - 1].position;
                    if (centreDir.squaredLength() < 0.0001f)
                    {
                        continue;
                    }

                    for (int side = -1; side <= 1; side += 2) // -1 = left, +1 = right
                    {
                        const Ogre::Vector3 offsetPrev = points[i - 1].position + data[i - 1].miterPerp * (static_cast<Ogre::Real>(side) * totalHalfWidth * data[i - 1].miterScale);
                        const Ogre::Vector3 offsetCur = points[i].position + data[i].miterPerp * (static_cast<Ogre::Real>(side) * totalHalfWidth * data[i].miterScale);

                        if ((offsetCur - offsetPrev).dotProduct(centreDir) < 0.0f)
                        {
                            const Ogre::Real beforeCur = data[i].miterScale;
                            const Ogre::Real beforePrev = data[i - 1].miterScale;

                            // Try shrinking data[i] (the later point).
                            Ogre::Real scaleCur = data[i].miterScale;
                            for (int iter = 0; iter < 8 && scaleCur > 0.1f; ++iter)
                            {
                                scaleCur *= 0.7f;
                                const Ogre::Vector3 testOffset = points[i].position + data[i].miterPerp * (static_cast<Ogre::Real>(side) * totalHalfWidth * scaleCur);
                                if ((testOffset - offsetPrev).dotProduct(centreDir) >= 0.0f)
                                {
                                    break;
                                }
                            }

                            // Independently try shrinking data[i-1] (the
                            // earlier point) toward resolving the same fold
                            // from its own side.
                            Ogre::Real scalePrev = data[i - 1].miterScale;
                            for (int iter = 0; iter < 8 && scalePrev > 0.1f; ++iter)
                            {
                                scalePrev *= 0.7f;
                                const Ogre::Vector3 testOffsetPrev = points[i - 1].position + data[i - 1].miterPerp * (static_cast<Ogre::Real>(side) * totalHalfWidth * scalePrev);
                                if ((offsetCur - testOffsetPrev).dotProduct(centreDir) >= 0.0f)
                                {
                                    break;
                                }
                            }

                            data[i].miterScale = std::min(data[i].miterScale, scaleCur);
                            data[i - 1].miterScale = std::min(data[i - 1].miterScale, scalePrev);

                            if (data[i].miterScale < beforeCur - 0.001f || data[i - 1].miterScale < beforePrev - 0.001f)
                            {
                                anyChange = true;
                            }
                        }
                    }
                }

                if (false == anyChange)
                {
                    // Converged -- no pair needed any further correction this
                    // sweep, so every joint in the current data[] is
                    // consistent with every other. Safe to stop early.
                    break;
                }
            }
        }

        return data;
    }

    Ogre::Real ProceduralRoadComponent::evaluateCatmullRomHeight(const std::vector<RoadControlPoint>& points, Ogre::Real t)
    {
        int segment = static_cast<int>(t);
        Ogre::Real localT = t - segment;

        int p0 = Ogre::Math::Clamp(segment - 1, 0, static_cast<int>(points.size()) - 1);
        int p1 = Ogre::Math::Clamp(segment, 0, static_cast<int>(points.size()) - 1);
        int p2 = Ogre::Math::Clamp(segment + 1, 0, static_cast<int>(points.size()) - 1);
        int p3 = Ogre::Math::Clamp(segment + 2, 0, static_cast<int>(points.size()) - 1);

        Ogre::Real h0 = points[p0].smoothedHeight;
        Ogre::Real h1 = points[p1].smoothedHeight;
        Ogre::Real h2 = points[p2].smoothedHeight;
        Ogre::Real h3 = points[p3].smoothedHeight;

        Ogre::Real t2 = localT * localT;
        Ogre::Real t3 = t2 * localT;

        return 0.5f * ((2.0f * h1) + (-h0 + h2) * localT + (2.0f * h0 - 5.0f * h1 + 4.0f * h2 - h3) * t2 + (-h0 + 3.0f * h1 - 3.0f * h2 + h3) * t3);
    }

    std::vector<ProceduralRoadComponent::RoadControlPoint> ProceduralRoadComponent::subdivideWithHeightInterpolation(const std::vector<RoadControlPoint>& points)
    {
        if (points.size() < 2)
        {
            return points;
        }

        std::vector<RoadControlPoint> result;
        Ogre::Real interval = this->terrainSampleInterval->getReal();
        if (interval < 0.5f)
        {
            interval = 0.5f;
        }

        for (size_t i = 0; i < points.size() - 1; ++i)
        {
            const RoadControlPoint& p0 = points[i];
            const RoadControlPoint& p1 = points[i + 1];

            Ogre::Real segLength = p0.position.distance(p1.position);
            int numSamples = std::max(2, static_cast<int>(segLength / interval) + 1);

            for (int j = 0; j < numSamples; ++j)
            {
                if (i < points.size() - 2 && j == numSamples - 1)
                {
                    continue; // Skip duplicate endpoint
                }

                Ogre::Real t = static_cast<Ogre::Real>(j) / (numSamples - 1);

                RoadControlPoint cp;
                cp.position = p0.position * (1.0f - t) + p1.position * t;
                cp.position.y = 0.0f;

                if (j == 0 && i == 0)
                {
                    // Preserve the exact original height at the true start of the path.
                    cp.groundHeight = p0.smoothedHeight;
                }
                else if (j == numSamples - 1 && i == points.size() - 2)
                {
                    // Preserve the exact original height at the true end of the path.
                    cp.groundHeight = p1.smoothedHeight;
                }
                else
                {
                    // Resample the real terrain instead of linearly interpolating
                    // between the two endpoint heights - a straight ramp between two
                    // distant clicks would otherwise ignore any bump or dip in between.
                    cp.groundHeight = this->getGroundHeightCached(cp.position);
                }
                cp.smoothedHeight = cp.groundHeight;

                cp.bankingAngle = 0.0f;
                cp.distFromStart = 0.0f;
                result.push_back(cp);
            }
        }

        // Add final point
        result.push_back(points.back());
        return result;
    }

    ///////////////////////////////////////////////////////////////////////////
    // STYLE 1: PAVED ROAD
    //
    // Clean road surface with raised curbs.
    // Cross-section:
    //
    //   outerL ---- curbL_top    roadL ---- roadR    curbR_top ---- outerR
    //       |            |                                |            |
    //   outerL_bot  (road edge)    CENTER    (road edge)  curbR_bot outerR_bot
    //
    // This is the "default" style you already have.
    ///////////////////////////////////////////////////////////////////////////

    void ProceduralRoadComponent::generatePavedRoad(const std::vector<RoadControlPoint>& points, const std::vector<PointData>& miterData)
    {
        Ogre::Real halfWidth = this->roadWidth->getReal() * 0.5f;
        Ogre::Real edgeW = this->edgeWidth->getReal();
        Ogre::Real curbH = this->curbHeight->getReal();
        Ogre::Real totalHalfWidth = halfWidth + edgeW;

        Ogre::Vector2 centerUV = this->centerUVTiling->getVector2();
        Ogre::Vector2 edgeUV = this->edgeUVTiling->getVector2();

        for (size_t i = 0; i < points.size() - 1; ++i)
        {
            const RoadControlPoint& p0 = points[i];
            const RoadControlPoint& p1 = points[i + 1];

            if (p0.position.distance(p1.position) < 0.001f)
            {
                continue;
            }

            Ogre::Vector3 perp0 = miterData[i].miterPerp;
            Ogre::Real scale0 = miterData[i].miterScale;
            Ogre::Vector3 perp1 = miterData[i + 1].miterPerp;
            Ogre::Real scale1 = miterData[i + 1].miterScale;

            Ogre::Vector3 segDir = (p1.position - p0.position).normalisedCopy();
            Ogre::Quaternion bankRot0 = Ogre::Quaternion(Ogre::Radian(p0.bankingAngle), segDir);
            Ogre::Quaternion bankRot1 = Ogre::Quaternion(Ogre::Radian(p1.bankingAngle), segDir);

            Ogre::Vector3 base0 = p0.position + Ogre::Vector3(0, p0.smoothedHeight, 0);
            Ogre::Vector3 base1 = p1.position + Ogre::Vector3(0, p1.smoothedHeight, 0);

            Ogre::Vector3 cL0 = base0 + bankRot0 * (perp0 * (-halfWidth * scale0));
            Ogre::Vector3 cR0 = base0 + bankRot0 * (perp0 * (halfWidth * scale0));
            Ogre::Vector3 cL1 = base1 + bankRot1 * (perp1 * (-halfWidth * scale1));
            Ogre::Vector3 cR1 = base1 + bankRot1 * (perp1 * (halfWidth * scale1));

            Ogre::Real v0 = p0.distFromStart / std::max(centerUV.y, 0.001f);
            Ogre::Real v1 = p1.distFromStart / std::max(centerUV.y, 0.001f);
            Ogre::Real ev0 = p0.distFromStart / std::max(edgeUV.y, 0.001f);
            Ogre::Real ev1 = p1.distFromStart / std::max(edgeUV.y, 0.001f);

            // Center road surface
            this->addRoadQuad(cL0, cR0, cR1, cL1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, v0, v1, true);

            if (curbH > 0.001f)
            {
                Ogre::Vector3 curbL0_top = cL0 + Ogre::Vector3(0, curbH, 0);
                Ogre::Vector3 curbR0_top = cR0 + Ogre::Vector3(0, curbH, 0);
                Ogre::Vector3 curbL1_top = cL1 + Ogre::Vector3(0, curbH, 0);
                Ogre::Vector3 curbR1_top = cR1 + Ogre::Vector3(0, curbH, 0);

                Ogre::Vector3 eL0_top = base0 + bankRot0 * (perp0 * (-totalHalfWidth * scale0)) + Ogre::Vector3(0, curbH, 0);
                Ogre::Vector3 eR0_top = base0 + bankRot0 * (perp0 * (totalHalfWidth * scale0)) + Ogre::Vector3(0, curbH, 0);
                Ogre::Vector3 eL1_top = base1 + bankRot1 * (perp1 * (-totalHalfWidth * scale1)) + Ogre::Vector3(0, curbH, 0);
                Ogre::Vector3 eR1_top = base1 + bankRot1 * (perp1 * (totalHalfWidth * scale1)) + Ogre::Vector3(0, curbH, 0);

                Ogre::Vector3 eL0_bot = base0 + bankRot0 * (perp0 * (-totalHalfWidth * scale0));
                Ogre::Vector3 eR0_bot = base0 + bankRot0 * (perp0 * (totalHalfWidth * scale0));
                Ogre::Vector3 eL1_bot = base1 + bankRot1 * (perp1 * (-totalHalfWidth * scale1));
                Ogre::Vector3 eR1_bot = base1 + bankRot1 * (perp1 * (totalHalfWidth * scale1));

                // Left: inner wall, top, outer wall
                this->addRoadQuad(cL0, curbL0_top, curbL1_top, cL1, perp0, 0.0f, curbH, ev0, ev1, false);
                this->addRoadQuad(curbL0_top, eL0_top, eL1_top, curbL1_top, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);
                this->addRoadQuad(eL0_top, eL0_bot, eL1_bot, eL1_top, -perp0, 0.0f, curbH, ev0, ev1, false);

                // Right: inner wall, top, outer wall
                this->addRoadQuad(curbR0_top, cR0, cR1, curbR1_top, -perp0, 0.0f, curbH, ev0, ev1, false);
                this->addRoadQuad(eR0_top, curbR0_top, curbR1_top, eR1_top, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);
                this->addRoadQuad(eR0_bot, eR0_top, eR1_top, eR1_bot, perp0, 0.0f, curbH, ev0, ev1, false);
            }
            else
            {
                Ogre::Vector3 flatEL0 = base0 + bankRot0 * (perp0 * (-totalHalfWidth * scale0));
                Ogre::Vector3 flatEL1 = base1 + bankRot1 * (perp1 * (-totalHalfWidth * scale1));
                Ogre::Vector3 flatER0 = base0 + bankRot0 * (perp0 * (totalHalfWidth * scale0));
                Ogre::Vector3 flatER1 = base1 + bankRot1 * (perp1 * (totalHalfWidth * scale1));

                this->addRoadQuad(flatEL0, cL0, cL1, flatEL1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);
                this->addRoadQuad(cR0, flatER0, flatER1, cR1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);
            }
        }
    }

    ///////////////////////////////////////////////////////////////////////////
    // STYLE 2: HIGHWAY
    //
    // Wide road with center median divider + flat shoulders.
    // Cross-section:
    //
    //   shoulderL --- roadL --- medianL | median_top | medianR --- roadR --- shoulderR
    //                                   | (raised)   |
    //
    // - Center submesh: two lanes (left + right of median)
    // - Edge submesh: median strip + shoulders
    // - Median height = curbHeight (reuses the attribute)
    // - Shoulder width = edgeWidth
    ///////////////////////////////////////////////////////////////////////////

    void ProceduralRoadComponent::generateHighwayRoad(const std::vector<RoadControlPoint>& points, const std::vector<PointData>& miterData)
    {
        Ogre::Real halfWidth = this->roadWidth->getReal() * 0.5f;
        Ogre::Real edgeW = this->edgeWidth->getReal();
        Ogre::Real medianHalfW = 0.15f; // Narrow median strip (0.3m total)
        Ogre::Real medianH = this->curbHeight->getReal();
        Ogre::Real shoulderHalfW = halfWidth + edgeW;

        Ogre::Vector2 centerUV = this->centerUVTiling->getVector2();
        Ogre::Vector2 edgeUV = this->edgeUVTiling->getVector2();

        for (size_t i = 0; i < points.size() - 1; ++i)
        {
            const RoadControlPoint& p0 = points[i];
            const RoadControlPoint& p1 = points[i + 1];

            if (p0.position.distance(p1.position) < 0.001f)
            {
                continue;
            }

            Ogre::Vector3 perp0 = miterData[i].miterPerp;
            Ogre::Real scale0 = miterData[i].miterScale;
            Ogre::Vector3 perp1 = miterData[i + 1].miterPerp;
            Ogre::Real scale1 = miterData[i + 1].miterScale;

            Ogre::Vector3 segDir = (p1.position - p0.position).normalisedCopy();
            Ogre::Quaternion bankRot0 = Ogre::Quaternion(Ogre::Radian(p0.bankingAngle), segDir);
            Ogre::Quaternion bankRot1 = Ogre::Quaternion(Ogre::Radian(p1.bankingAngle), segDir);

            Ogre::Vector3 base0 = p0.position + Ogre::Vector3(0, p0.smoothedHeight, 0);
            Ogre::Vector3 base1 = p1.position + Ogre::Vector3(0, p1.smoothedHeight, 0);

            Ogre::Real v0 = p0.distFromStart / std::max(centerUV.y, 0.001f);
            Ogre::Real v1 = p1.distFromStart / std::max(centerUV.y, 0.001f);
            Ogre::Real ev0 = p0.distFromStart / std::max(edgeUV.y, 0.001f);
            Ogre::Real ev1 = p1.distFromStart / std::max(edgeUV.y, 0.001f);

            // ---- Median edges (center of road) ----
            Ogre::Vector3 mL0 = base0 + bankRot0 * (perp0 * (-medianHalfW * scale0));
            Ogre::Vector3 mR0 = base0 + bankRot0 * (perp0 * (medianHalfW * scale0));
            Ogre::Vector3 mL1 = base1 + bankRot1 * (perp1 * (-medianHalfW * scale1));
            Ogre::Vector3 mR1 = base1 + bankRot1 * (perp1 * (medianHalfW * scale1));

            // ---- Road outer edges ----
            Ogre::Vector3 rL0 = base0 + bankRot0 * (perp0 * (-halfWidth * scale0));
            Ogre::Vector3 rR0 = base0 + bankRot0 * (perp0 * (halfWidth * scale0));
            Ogre::Vector3 rL1 = base1 + bankRot1 * (perp1 * (-halfWidth * scale1));
            Ogre::Vector3 rR1 = base1 + bankRot1 * (perp1 * (halfWidth * scale1));

            // ---- Shoulder outer edges ----
            Ogre::Vector3 sL0 = base0 + bankRot0 * (perp0 * (-shoulderHalfW * scale0));
            Ogre::Vector3 sR0 = base0 + bankRot0 * (perp0 * (shoulderHalfW * scale0));
            Ogre::Vector3 sL1 = base1 + bankRot1 * (perp1 * (-shoulderHalfW * scale1));
            Ogre::Vector3 sR1 = base1 + bankRot1 * (perp1 * (shoulderHalfW * scale1));

            // ==== CENTER SUBMESH: Left lane + Right lane ====
            // Left lane: from median to left road edge
            this->addRoadQuad(rL0, mL0, mL1, rL1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, v0, v1, true);

            // Right lane: from median to right road edge
            this->addRoadQuad(mR0, rR0, rR1, mR1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, v0, v1, true);

            // ==== EDGE SUBMESH: Median + shoulders ====
            if (medianH > 0.001f)
            {
                // Raised median top
                Ogre::Vector3 mL0_top = mL0 + Ogre::Vector3(0, medianH, 0);
                Ogre::Vector3 mR0_top = mR0 + Ogre::Vector3(0, medianH, 0);
                Ogre::Vector3 mL1_top = mL1 + Ogre::Vector3(0, medianH, 0);
                Ogre::Vector3 mR1_top = mR1 + Ogre::Vector3(0, medianH, 0);

                // Median top surface
                this->addRoadQuad(mL0_top, mR0_top, mR1_top, mL1_top, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);

                // Median left wall
                this->addRoadQuad(mL0, mL0_top, mL1_top, mL1, perp0, 0.0f, medianH, ev0, ev1, false);

                // Median right wall
                this->addRoadQuad(mR0_top, mR0, mR1, mR1_top, -perp0, 0.0f, medianH, ev0, ev1, false);
            }
            else
            {
                // Flat median strip
                this->addRoadQuad(mL0, mR0, mR1, mL1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);
            }

            // Left shoulder
            this->addRoadQuad(sL0, rL0, rL1, sL1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);

            // Right shoulder
            this->addRoadQuad(rR0, sR0, sR1, rR1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);
        }
    }

    ///////////////////////////////////////////////////////////////////////////
    // STYLE 3: TRAIL
    //
    // Narrow path blending into terrain at edges, no curbs.
    // Cross-section:
    //
    //   terrain_L ~~~ roadL ---- roadR ~~~ terrain_R
    //              \                    /
    //               (slope to ground)
    //
    // - Center submesh: narrow flat path
    // - Edge submesh: tapered edges that slope down to terrain height
    // - Edge outer vertices drop to groundHeight (terrain level)
    // - Creates a natural worn-path look
    ///////////////////////////////////////////////////////////////////////////

    void ProceduralRoadComponent::generateTrailRoad(const std::vector<RoadControlPoint>& points, const std::vector<PointData>& miterData)
    {
        Ogre::Real halfWidth = this->roadWidth->getReal() * 0.5f;
        Ogre::Real edgeW = this->edgeWidth->getReal();
        Ogre::Real totalHalfWidth = halfWidth + edgeW;

        Ogre::Vector2 centerUV = this->centerUVTiling->getVector2();
        Ogre::Vector2 edgeUV = this->edgeUVTiling->getVector2();

        for (size_t i = 0; i < points.size() - 1; ++i)
        {
            const RoadControlPoint& p0 = points[i];
            const RoadControlPoint& p1 = points[i + 1];

            if (p0.position.distance(p1.position) < 0.001f)
            {
                continue;
            }

            Ogre::Vector3 perp0 = miterData[i].miterPerp;
            Ogre::Real scale0 = miterData[i].miterScale;
            Ogre::Vector3 perp1 = miterData[i + 1].miterPerp;
            Ogre::Real scale1 = miterData[i + 1].miterScale;

            Ogre::Vector3 segDir = (p1.position - p0.position).normalisedCopy();
            Ogre::Quaternion bankRot0 = Ogre::Quaternion(Ogre::Radian(p0.bankingAngle), segDir);
            Ogre::Quaternion bankRot1 = Ogre::Quaternion(Ogre::Radian(p1.bankingAngle), segDir);

            // Road at smoothed height (slightly above terrain)
            Ogre::Vector3 base0 = p0.position + Ogre::Vector3(0, p0.smoothedHeight, 0);
            Ogre::Vector3 base1 = p1.position + Ogre::Vector3(0, p1.smoothedHeight, 0);

            // Edge vertices at GROUND height (terrain level) for natural blending
            Ogre::Vector3 groundBase0 = p0.position + Ogre::Vector3(0, p0.groundHeight, 0);
            Ogre::Vector3 groundBase1 = p1.position + Ogre::Vector3(0, p1.groundHeight, 0);

            Ogre::Real v0 = p0.distFromStart / std::max(centerUV.y, 0.001f);
            Ogre::Real v1 = p1.distFromStart / std::max(centerUV.y, 0.001f);
            Ogre::Real ev0 = p0.distFromStart / std::max(edgeUV.y, 0.001f);
            Ogre::Real ev1 = p1.distFromStart / std::max(edgeUV.y, 0.001f);

            // Road edge vertices
            Ogre::Vector3 cL0 = base0 + bankRot0 * (perp0 * (-halfWidth * scale0));
            Ogre::Vector3 cR0 = base0 + bankRot0 * (perp0 * (halfWidth * scale0));
            Ogre::Vector3 cL1 = base1 + bankRot1 * (perp1 * (-halfWidth * scale1));
            Ogre::Vector3 cR1 = base1 + bankRot1 * (perp1 * (halfWidth * scale1));

            // Outer edge vertices at GROUND level (for terrain blending)
            Ogre::Vector3 eL0 = groundBase0 + bankRot0 * (perp0 * (-totalHalfWidth * scale0));
            Ogre::Vector3 eR0 = groundBase0 + bankRot0 * (perp0 * (totalHalfWidth * scale0));
            Ogre::Vector3 eL1 = groundBase1 + bankRot1 * (perp1 * (-totalHalfWidth * scale1));
            Ogre::Vector3 eR1 = groundBase1 + bankRot1 * (perp1 * (totalHalfWidth * scale1));

            // Add slight random perturbation to outer edges for organic look
            // Use a deterministic hash based on position to keep it stable
            auto perturbEdge = [](Ogre::Vector3& v, Ogre::Real maxOffset)
            {
                // Simple hash: use position to generate stable "random" offset
                Ogre::Real hash = std::sin(v.x * 12.9898f + v.z * 78.233f) * 43758.5453f;
                hash = hash - std::floor(hash); // Fract
                v.x += (hash - 0.5f) * maxOffset;
                v.z += (hash * 0.7f - 0.35f) * maxOffset;
            };

            Ogre::Real perturbAmount = edgeW * 0.3f; // 30% of edge width
            perturbEdge(eL0, perturbAmount);
            perturbEdge(eR0, perturbAmount);
            perturbEdge(eL1, perturbAmount);
            perturbEdge(eR1, perturbAmount);

            // ==== CENTER: Trail surface ====
            this->addRoadQuad(cL0, cR0, cR1, cL1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, v0, v1, true);

            // ==== EDGES: Tapered slopes to ground ====
            // Left slope (from road edge down to terrain)
            this->addRoadQuad(eL0, cL0, cL1, eL1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);

            // Right slope (from road edge down to terrain)
            this->addRoadQuad(cR0, eR0, eR1, cR1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);
        }
    }

    ///////////////////////////////////////////////////////////////////////////
    // STYLE 4: DIRT ROAD
    //
    // Unpaved road with ruts/tracks and terrain-blending edges.
    // Cross-section:
    //
    //   terrain_L --- rutL_outer --- rutL_inner  center  rutR_inner --- rutR_outer --- terrain_R
    //              \       (dip)     /     (slightly raised)    \       (dip)     /
    //
    // - Center submesh: road surface with slight center crown
    // - Edge submesh: wheel ruts (shallow dips) + terrain blend edges
    // - Crown: center of road is slightly higher (for drainage realism)
    // - Ruts: shallow grooves where tires wear the surface
    ///////////////////////////////////////////////////////////////////////////

    void ProceduralRoadComponent::generateDirtRoad(const std::vector<RoadControlPoint>& points, const std::vector<PointData>& miterData)
    {
        Ogre::Real halfWidth = this->roadWidth->getReal() * 0.5f;
        Ogre::Real edgeW = this->edgeWidth->getReal();
        Ogre::Real totalHalfWidth = halfWidth + edgeW;
        Ogre::Real crownH = 0.05f;   // 5cm center crown
        Ogre::Real rutDepth = 0.03f; // 3cm wheel rut depth

        // Rut positions: typical wheel track at ~60% of half-width
        Ogre::Real rutCenter = halfWidth * 0.6f;
        Ogre::Real rutHalfW = halfWidth * 0.15f;

        Ogre::Vector2 centerUV = this->centerUVTiling->getVector2();
        Ogre::Vector2 edgeUV = this->edgeUVTiling->getVector2();

        for (size_t i = 0; i < points.size() - 1; ++i)
        {
            const RoadControlPoint& p0 = points[i];
            const RoadControlPoint& p1 = points[i + 1];

            if (p0.position.distance(p1.position) < 0.001f)
            {
                continue;
            }

            Ogre::Vector3 perp0 = miterData[i].miterPerp;
            Ogre::Real scale0 = miterData[i].miterScale;
            Ogre::Vector3 perp1 = miterData[i + 1].miterPerp;
            Ogre::Real scale1 = miterData[i + 1].miterScale;

            Ogre::Vector3 segDir = (p1.position - p0.position).normalisedCopy();
            Ogre::Quaternion bankRot0 = Ogre::Quaternion(Ogre::Radian(p0.bankingAngle), segDir);
            Ogre::Quaternion bankRot1 = Ogre::Quaternion(Ogre::Radian(p1.bankingAngle), segDir);

            Ogre::Vector3 base0 = p0.position + Ogre::Vector3(0, p0.smoothedHeight, 0);
            Ogre::Vector3 base1 = p1.position + Ogre::Vector3(0, p1.smoothedHeight, 0);
            Ogre::Vector3 groundBase0 = p0.position + Ogre::Vector3(0, p0.groundHeight, 0);
            Ogre::Vector3 groundBase1 = p1.position + Ogre::Vector3(0, p1.groundHeight, 0);

            Ogre::Vector3 crownOffset(0, crownH, 0);
            Ogre::Vector3 rutOffset(0, -rutDepth, 0);

            Ogre::Real v0 = p0.distFromStart / std::max(centerUV.y, 0.001f);
            Ogre::Real v1 = p1.distFromStart / std::max(centerUV.y, 0.001f);
            Ogre::Real ev0 = p0.distFromStart / std::max(edgeUV.y, 0.001f);
            Ogre::Real ev1 = p1.distFromStart / std::max(edgeUV.y, 0.001f);

            // Center crown vertices (center line, raised)
            Ogre::Vector3 center0 = base0 + crownOffset;
            Ogre::Vector3 center1 = base1 + crownOffset;

            // Left rut outer edge
            Ogre::Vector3 rutLO0 = base0 + bankRot0 * (perp0 * (-(rutCenter + rutHalfW) * scale0)) + rutOffset;
            Ogre::Vector3 rutLO1 = base1 + bankRot1 * (perp1 * (-(rutCenter + rutHalfW) * scale1)) + rutOffset;
            // Left rut inner edge
            Ogre::Vector3 rutLI0 = base0 + bankRot0 * (perp0 * (-(rutCenter - rutHalfW) * scale0)) + rutOffset;
            Ogre::Vector3 rutLI1 = base1 + bankRot1 * (perp1 * (-(rutCenter - rutHalfW) * scale1)) + rutOffset;

            // Right rut outer edge
            Ogre::Vector3 rutRO0 = base0 + bankRot0 * (perp0 * ((rutCenter + rutHalfW) * scale0)) + rutOffset;
            Ogre::Vector3 rutRO1 = base1 + bankRot1 * (perp1 * ((rutCenter + rutHalfW) * scale1)) + rutOffset;
            // Right rut inner edge
            Ogre::Vector3 rutRI0 = base0 + bankRot0 * (perp0 * ((rutCenter - rutHalfW) * scale0)) + rutOffset;
            Ogre::Vector3 rutRI1 = base1 + bankRot1 * (perp1 * ((rutCenter - rutHalfW) * scale1)) + rutOffset;

            // Road edges
            Ogre::Vector3 roadL0 = base0 + bankRot0 * (perp0 * (-halfWidth * scale0));
            Ogre::Vector3 roadL1 = base1 + bankRot1 * (perp1 * (-halfWidth * scale1));
            Ogre::Vector3 roadR0 = base0 + bankRot0 * (perp0 * (halfWidth * scale0));
            Ogre::Vector3 roadR1 = base1 + bankRot1 * (perp1 * (halfWidth * scale1));

            // Terrain blend edges
            Ogre::Vector3 terrL0 = groundBase0 + bankRot0 * (perp0 * (-totalHalfWidth * scale0));
            Ogre::Vector3 terrL1 = groundBase1 + bankRot1 * (perp1 * (-totalHalfWidth * scale1));
            Ogre::Vector3 terrR0 = groundBase0 + bankRot0 * (perp0 * (totalHalfWidth * scale0));
            Ogre::Vector3 terrR1 = groundBase1 + bankRot1 * (perp1 * (totalHalfWidth * scale1));

            // ==== CENTER SUBMESH: Road surface with ruts ====
            // Left outer area (road edge -> left rut outer)
            this->addRoadQuad(roadL0, rutLO0, rutLO1, roadL1, Ogre::Vector3::UNIT_Y, 0.0f, 0.2f, v0, v1, true);

            // Left rut (left rut outer -> left rut inner) - dip
            this->addRoadQuad(rutLO0, rutLI0, rutLI1, rutLO1, Ogre::Vector3::UNIT_Y, 0.2f, 0.35f, v0, v1, true);

            // Center between ruts (left rut inner -> center -> right rut inner)
            this->addRoadQuad(rutLI0, center0, center1, rutLI1, Ogre::Vector3::UNIT_Y, 0.35f, 0.5f, v0, v1, true);
            this->addRoadQuad(center0, rutRI0, rutRI1, center1, Ogre::Vector3::UNIT_Y, 0.5f, 0.65f, v0, v1, true);

            // Right rut (right rut inner -> right rut outer) - dip
            this->addRoadQuad(rutRI0, rutRO0, rutRO1, rutRI1, Ogre::Vector3::UNIT_Y, 0.65f, 0.8f, v0, v1, true);

            // Right outer area (right rut outer -> road edge)
            this->addRoadQuad(rutRO0, roadR0, roadR1, rutRO1, Ogre::Vector3::UNIT_Y, 0.8f, 1.0f, v0, v1, true);

            // ==== EDGE SUBMESH: Terrain blend ====
            // Left terrain slope
            this->addRoadQuad(terrL0, roadL0, roadL1, terrL1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);

            // Right terrain slope
            this->addRoadQuad(roadR0, terrR0, terrR1, roadR1, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);
        }
    }

    ///////////////////////////////////////////////////////////////////////////
    // STYLE 5: COBBLESTONE
    //
    // Old-style paved road with drainage crown + side gutters + high curbs.
    // Cross-section:
    //
    //   curb_L --- gutterL --- roadL  (crown)  roadR --- gutterR --- curb_R
    //       |                                                           |
    //   curb_L_bot                                               curb_R_bot
    //
    // - Center submesh: crowned road surface (center slightly higher)
    // - Edge submesh: gutter channels + tall curb walls
    // - Gutter: slight dip at road edge for drainage
    // - Crown: center 5-8cm above edges
    // - Curbs are 50% taller than paved style
    ///////////////////////////////////////////////////////////////////////////

    void ProceduralRoadComponent::generateCobblestoneRoad(const std::vector<RoadControlPoint>& points, const std::vector<PointData>& miterData)
    {
        Ogre::Real halfWidth = this->roadWidth->getReal() * 0.5f;
        Ogre::Real edgeW = this->edgeWidth->getReal();
        Ogre::Real curbH = this->curbHeight->getReal() * 1.5f; // 50% taller curbs
        Ogre::Real crownH = 0.08f;                             // 8cm center crown
        Ogre::Real gutterW = edgeW * 0.4f;                     // Gutter is 40% of edge width
        Ogre::Real gutterDepth = 0.05f;                        // 5cm gutter depression
        Ogre::Real totalHalfWidth = halfWidth + edgeW;

        Ogre::Vector2 centerUV = this->centerUVTiling->getVector2();
        Ogre::Vector2 edgeUV = this->edgeUVTiling->getVector2();

        for (size_t i = 0; i < points.size() - 1; ++i)
        {
            const RoadControlPoint& p0 = points[i];
            const RoadControlPoint& p1 = points[i + 1];

            if (p0.position.distance(p1.position) < 0.001f)
            {
                continue;
            }

            Ogre::Vector3 perp0 = miterData[i].miterPerp;
            Ogre::Real scale0 = miterData[i].miterScale;
            Ogre::Vector3 perp1 = miterData[i + 1].miterPerp;
            Ogre::Real scale1 = miterData[i + 1].miterScale;

            Ogre::Vector3 segDir = (p1.position - p0.position).normalisedCopy();
            Ogre::Quaternion bankRot0 = Ogre::Quaternion(Ogre::Radian(p0.bankingAngle), segDir);
            Ogre::Quaternion bankRot1 = Ogre::Quaternion(Ogre::Radian(p1.bankingAngle), segDir);

            Ogre::Vector3 base0 = p0.position + Ogre::Vector3(0, p0.smoothedHeight, 0);
            Ogre::Vector3 base1 = p1.position + Ogre::Vector3(0, p1.smoothedHeight, 0);

            Ogre::Vector3 crownOffset(0, crownH, 0);
            Ogre::Vector3 gutterOffset(0, -gutterDepth, 0);

            Ogre::Real v0 = p0.distFromStart / std::max(centerUV.y, 0.001f);
            Ogre::Real v1 = p1.distFromStart / std::max(centerUV.y, 0.001f);
            Ogre::Real ev0 = p0.distFromStart / std::max(edgeUV.y, 0.001f);
            Ogre::Real ev1 = p1.distFromStart / std::max(edgeUV.y, 0.001f);

            // Center line (crowned)
            Ogre::Vector3 center0 = base0 + crownOffset;
            Ogre::Vector3 center1 = base1 + crownOffset;

            // Road edges (at normal height)
            Ogre::Vector3 cL0 = base0 + bankRot0 * (perp0 * (-halfWidth * scale0));
            Ogre::Vector3 cR0 = base0 + bankRot0 * (perp0 * (halfWidth * scale0));
            Ogre::Vector3 cL1 = base1 + bankRot1 * (perp1 * (-halfWidth * scale1));
            Ogre::Vector3 cR1 = base1 + bankRot1 * (perp1 * (halfWidth * scale1));

            // Gutter bottom (depressed at road edge)
            Ogre::Vector3 gutL0 = cL0 + gutterOffset;
            Ogre::Vector3 gutR0 = cR0 + gutterOffset;
            Ogre::Vector3 gutL1 = cL1 + gutterOffset;
            Ogre::Vector3 gutR1 = cR1 + gutterOffset;

            // Gutter outer edge (rises back up to curb)
            Ogre::Vector3 gutOutL0 = base0 + bankRot0 * (perp0 * (-(halfWidth + gutterW) * scale0));
            Ogre::Vector3 gutOutR0 = base0 + bankRot0 * (perp0 * ((halfWidth + gutterW) * scale0));
            Ogre::Vector3 gutOutL1 = base1 + bankRot1 * (perp1 * (-(halfWidth + gutterW) * scale1));
            Ogre::Vector3 gutOutR1 = base1 + bankRot1 * (perp1 * ((halfWidth + gutterW) * scale1));

            // Curb top
            Ogre::Vector3 curbL0_top = gutOutL0 + Ogre::Vector3(0, curbH, 0);
            Ogre::Vector3 curbR0_top = gutOutR0 + Ogre::Vector3(0, curbH, 0);
            Ogre::Vector3 curbL1_top = gutOutL1 + Ogre::Vector3(0, curbH, 0);
            Ogre::Vector3 curbR1_top = gutOutR1 + Ogre::Vector3(0, curbH, 0);

            // Curb outer edge
            Ogre::Vector3 curbOutL0 = base0 + bankRot0 * (perp0 * (-totalHalfWidth * scale0));
            Ogre::Vector3 curbOutR0 = base0 + bankRot0 * (perp0 * (totalHalfWidth * scale0));
            Ogre::Vector3 curbOutL1 = base1 + bankRot1 * (perp1 * (-totalHalfWidth * scale1));
            Ogre::Vector3 curbOutR1 = base1 + bankRot1 * (perp1 * (totalHalfWidth * scale1));

            Ogre::Vector3 curbOutL0_top = curbOutL0 + Ogre::Vector3(0, curbH, 0);
            Ogre::Vector3 curbOutR0_top = curbOutR0 + Ogre::Vector3(0, curbH, 0);
            Ogre::Vector3 curbOutL1_top = curbOutL1 + Ogre::Vector3(0, curbH, 0);
            Ogre::Vector3 curbOutR1_top = curbOutR1 + Ogre::Vector3(0, curbH, 0);

            // ==== CENTER SUBMESH: Crowned road surface ====
            // Left half (center crown -> left edge)
            this->addRoadQuad(cL0, center0, center1, cL1, Ogre::Vector3::UNIT_Y, 0.0f, 0.5f, v0, v1, true);

            // Right half (center crown -> right edge)
            this->addRoadQuad(center0, cR0, cR1, center1, Ogre::Vector3::UNIT_Y, 0.5f, 1.0f, v0, v1, true);

            // ==== EDGE SUBMESH: Gutters + curbs ====
            // Left gutter: road edge slopes down then back up
            // Inner gutter slope (road edge -> gutter bottom)
            this->addRoadQuad(gutL0, cL0, cL1, gutL1, Ogre::Vector3::UNIT_Y, 0.0f, 0.3f, ev0, ev1, false);

            // Outer gutter slope (gutter bottom -> gutter outer edge)
            this->addRoadQuad(gutOutL0, gutL0, gutL1, gutOutL1, Ogre::Vector3::UNIT_Y, 0.3f, 0.5f, ev0, ev1, false);

            // Left curb inner wall
            this->addRoadQuad(gutOutL0, curbL0_top, curbL1_top, gutOutL1, perp0, 0.0f, curbH, ev0, ev1, false);

            // Left curb top
            this->addRoadQuad(curbL0_top, curbOutL0_top, curbOutL1_top, curbL1_top, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);

            // Left curb outer wall
            this->addRoadQuad(curbOutL0_top, curbOutL0, curbOutL1, curbOutL1_top, -perp0, 0.0f, curbH, ev0, ev1, false);

            // Right gutter
            this->addRoadQuad(cR0, gutR0, gutR1, cR1, Ogre::Vector3::UNIT_Y, 0.0f, 0.3f, ev0, ev1, false);

            this->addRoadQuad(gutR0, gutOutR0, gutOutR1, gutR1, Ogre::Vector3::UNIT_Y, 0.3f, 0.5f, ev0, ev1, false);

            // Right curb inner wall
            this->addRoadQuad(curbR0_top, gutOutR0, gutOutR1, curbR1_top, -perp0, 0.0f, curbH, ev0, ev1, false);

            // Right curb top
            this->addRoadQuad(curbOutR0_top, curbR0_top, curbR1_top, curbOutR1_top, Ogre::Vector3::UNIT_Y, 0.0f, 1.0f, ev0, ev1, false);

            // Right curb outer wall
            this->addRoadQuad(curbOutR0, curbOutR0_top, curbOutR1_top, curbOutR1, perp0, 0.0f, curbH, ev0, ev1, false);
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Attribute Setters/Getters
    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralRoadComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
    }

    bool ProceduralRoadComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void ProceduralRoadComponent::setRoadWidth(Ogre::Real width)
    {
        this->roadWidth->setValue(width);
        this->rebuildMesh();
    }

    Ogre::Real ProceduralRoadComponent::getRoadWidth(void) const
    {
        return this->roadWidth->getReal();
    }

    void ProceduralRoadComponent::setEdgeWidth(Ogre::Real width)
    {
        this->edgeWidth->setValue(width);
        this->rebuildMesh();
    }

    Ogre::Real ProceduralRoadComponent::getEdgeWidth(void) const
    {
        return this->edgeWidth->getReal();
    }

    void ProceduralRoadComponent::setRoadStyle(const Ogre::String& style)
    {
        this->roadStyle->setListSelectedValue(style);
        this->rebuildMesh();
    }

    Ogre::String ProceduralRoadComponent::getRoadStyle(void) const
    {
        return this->roadStyle->getListSelectedValue();
    }

    void ProceduralRoadComponent::setSnapToGrid(bool snap)
    {
        this->snapToGrid->setValue(snap);
    }

    bool ProceduralRoadComponent::getSnapToGrid(void) const
    {
        return this->snapToGrid->getBool();
    }

    void ProceduralRoadComponent::setGridSize(Ogre::Real size)
    {
        this->gridSize->setValue(size);
    }

    Ogre::Real ProceduralRoadComponent::getGridSize(void) const
    {
        return this->gridSize->getReal();
    }

    void ProceduralRoadComponent::setAdaptToGround(bool adapt)
    {
        this->adaptToGround->setValue(adapt);
        this->rebuildMesh();
    }

    bool ProceduralRoadComponent::getAdaptToGround(void) const
    {
        return this->adaptToGround->getBool();
    }

    void ProceduralRoadComponent::setHeightOffset(Ogre::Real offset)
    {
        this->heightOffset->setValue(offset);
        this->rebuildMesh();
    }

    Ogre::Real ProceduralRoadComponent::getHeightOffset(void) const
    {
        return this->heightOffset->getReal();
    }

    void ProceduralRoadComponent::setMaxGradient(Ogre::Real gradient)
    {
        this->maxGradient->setValue(gradient);
        this->rebuildMesh();
    }

    Ogre::Real ProceduralRoadComponent::getMaxGradient(void) const
    {
        return this->maxGradient->getReal();
    }

    void ProceduralRoadComponent::setSmoothingFactor(Ogre::Real factor)
    {
        this->smoothingFactor->setValue(Ogre::Math::Clamp(factor, 0.0f, 1.0f));
        this->rebuildMesh();
    }

    Ogre::Real ProceduralRoadComponent::getSmoothingFactor(void) const
    {
        return this->smoothingFactor->getReal();
    }

    void ProceduralRoadComponent::setEnableBanking(bool enable)
    {
        this->enableBanking->setValue(enable);
        this->rebuildMesh();
    }

    bool ProceduralRoadComponent::getEnableBanking(void) const
    {
        return this->enableBanking->getBool();
    }

    void ProceduralRoadComponent::setBankingAngle(Ogre::Real angle)
    {
        this->bankingAngle->setValue(angle);
        this->rebuildMesh();
    }

    Ogre::Real ProceduralRoadComponent::getBankingAngle(void) const
    {
        return this->bankingAngle->getReal();
    }

    void ProceduralRoadComponent::setCurveSubdivisions(int subdivisions)
    {
        this->curveSubdivisions->setValue(Ogre::Math::Clamp(subdivisions, 3, 50));
        this->rebuildMesh();
    }

    int ProceduralRoadComponent::getCurveSubdivisions(void) const
    {
        return this->curveSubdivisions->getInt();
    }

    void ProceduralRoadComponent::setCenterDatablock(const Ogre::String& datablock)
    {
        this->centerDatablock->setValue(datablock);

        // Apply datablock immediately if road exists
        if (this->roadItem && !datablock.empty())
        {
            GraphicsModule::RenderCommand renderCommand = [this, datablock]()
            {
                // Double-check roadItem still exists
                if (nullptr == this->roadItem)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] roadItem is null, datablock will be applied on next mesh creation");
                    return;
                }

                // Verify we have at least 1 submesh
                if (this->roadItem->getNumSubItems() < 1)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] roadItem has no submeshes! Cannot apply center datablock.");
                    return;
                }

                Ogre::HlmsDatablock* centerDb = Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(datablock);
                if (nullptr != centerDb)
                {
                    // Submesh 0 is ALWAYS center
                    this->roadItem->getSubItem(0)->setDatablock(centerDb);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Applied center datablock: " + datablock);
                }
                else
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Center datablock not found: " + datablock);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralRoadComponent::setCenterDatablock");
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Center datablock will be applied when mesh is created (roadItem: " + Ogre::StringConverter::toString(this->roadItem != nullptr) +
                                                                                   ", datablock empty: " + Ogre::StringConverter::toString(datablock.empty()) + ")");
        }
    }

    Ogre::String ProceduralRoadComponent::getCenterDatablock(void) const
    {
        return this->centerDatablock->getString();
    }

    void ProceduralRoadComponent::setEdgeDatablock(const Ogre::String& datablock)
    {
        this->edgeDatablock->setValue(datablock);

        // Apply datablock immediately if road exists
        if (this->roadItem && !datablock.empty())
        {
            GraphicsModule::RenderCommand renderCommand = [this, datablock]()
            {
                // Double-check roadItem still exists (could be destroyed between check and execution)
                if (nullptr == this->roadItem)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] roadItem is null, datablock will be applied on next mesh creation");
                    return;
                }

                // Verify we have at least 2 submeshes
                if (this->roadItem->getNumSubItems() < 2)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] roadItem has fewer than 2 submeshes! Cannot apply edge datablock.");
                    return;
                }

                Ogre::HlmsDatablock* edgeDb = Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(datablock);
                if (nullptr != edgeDb)
                {
                    // Submesh 1 is ALWAYS edges
                    this->roadItem->getSubItem(1)->setDatablock(edgeDb);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Applied edge datablock: " + datablock);
                }
                else
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Edge datablock not found: " + datablock);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralRoadComponent::setEdgeDatablock");
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Edge datablock will be applied when mesh is created (roadItem: " + Ogre::StringConverter::toString(this->roadItem != nullptr) +
                                                                                   ", datablock empty: " + Ogre::StringConverter::toString(datablock.empty()) + ")");
        }
    }

    Ogre::String ProceduralRoadComponent::getEdgeDatablock(void) const
    {
        return this->edgeDatablock->getString();
    }

    void ProceduralRoadComponent::setJunctionDatablock(const Ogre::String& datablock)
    {
        this->junctionDatablock->setValue(datablock);

        if (this->roadItem && !datablock.empty())
        {
            GraphicsModule::RenderCommand renderCommand = [this, datablock]()
            {
                if (nullptr == this->roadItem || this->roadItem->getNumSubItems() < 3)
                {
                    return;
                }
                Ogre::HlmsDatablock* db = Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(datablock);
                if (nullptr != db)
                {
                    this->roadItem->getSubItem(2)->setDatablock(db);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralRoadComponent::setJunctionDatablock");
        }
    }

    Ogre::String ProceduralRoadComponent::getJunctionDatablock(void) const
    {
        return this->junctionDatablock->getString();
    }

    void ProceduralRoadComponent::setCenterUVTiling(const Ogre::Vector2& tiling)
    {
        this->centerUVTiling->setValue(tiling);
        this->rebuildMesh();
    }

    Ogre::Vector2 ProceduralRoadComponent::getCenterUVTiling(void) const
    {
        return this->centerUVTiling->getVector2();
    }

    void ProceduralRoadComponent::setEdgeUVTiling(const Ogre::Vector2& tiling)
    {
        this->edgeUVTiling->setValue(tiling);
        this->rebuildMesh();
    }

    Ogre::Vector2 ProceduralRoadComponent::getEdgeUVTiling(void) const
    {
        return this->edgeUVTiling->getVector2();
    }

    void ProceduralRoadComponent::setCurbHeight(Ogre::Real height)
    {
        this->curbHeight->setValue(Ogre::Math::Clamp(height, 0.0f, 2.0f));
        if (false == this->roadSegments.empty())
        {
            this->rebuildMesh();
        }
    }

    Ogre::Real ProceduralRoadComponent::getCurbHeight(void) const
    {
        return this->curbHeight->getReal();
    }

    void ProceduralRoadComponent::setTerrainSampleInterval(Ogre::Real interval)
    {
        this->terrainSampleInterval->setValue(Ogre::Math::Clamp(interval, 0.5f, 20.0f));
        if (false == this->roadSegments.empty())
        {
            this->rebuildMesh();
        }
    }

    Ogre::Real ProceduralRoadComponent::getTerrainSampleInterval(void) const
    {
        return this->terrainSampleInterval->getReal();
    }

    void ProceduralRoadComponent::setSourceTerraLayer(Ogre::uint32 layer)
    {
        this->sourceTerraLayer->setValue(layer);
    }

    Ogre::uint32 ProceduralRoadComponent::getSourceTerraLayer(void) const
    {
        return this->sourceTerraLayer->getUInt();
    }

    void ProceduralRoadComponent::setTraceStepMeters(Ogre::Real step)
    {
        this->traceStepMeters->setValue(step);
    }

    Ogre::Real ProceduralRoadComponent::getTraceStepMeters(void) const
    {
        return this->traceStepMeters->getReal();
    }

    void ProceduralRoadComponent::setTraceThreshold(Ogre::uint32 threshold)
    {
        this->traceThreshold->setValue(threshold);
    }

    Ogre::uint32 ProceduralRoadComponent::getTraceThreshold(void) const
    {
        return this->traceThreshold->getUInt();
    }

    void ProceduralRoadComponent::setGenerateFromLayer(const Ogre::String& layer)
    {
        this->generateFromLayer->setValue(layer);
    }

    Ogre::String ProceduralRoadComponent::getGenerateFromLayer(void) const
    {
        return this->generateFromLayer->getString();
    }

    void ProceduralRoadComponent::setEditMode(const Ogre::String& editMode)
    {
        this->editMode->setListSelectedValue(editMode);
        this->selectedSegmentIndex = -1;

        // Cancel any in-progress drag when entering Segment mode
        if (this->getEditModeEnum() == EditMode::SEGMENT && this->buildState == BuildState::DRAGGING)
        {
            this->cancelRoad();
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] EditMode changed to: " + editMode + " | segments: " + Ogre::StringConverter::toString(this->roadSegments.size()) +
                                                                               " | isEditorMeshModifyMode: " + Ogre::StringConverter::toString(this->isEditorMeshModifyMode) + " | isSelected: " + Ogre::StringConverter::toString(this->isSelected));

        if (this->getEditModeEnum() == EditMode::SEGMENT)
        {
            // >>> One-shot resync against the GameObject's actual current
            // transform, exactly once per Segment-mode entry -- now covers
            // BOTH translation and rotation via the same shared-delta shift.
            if (true == this->hasRoadOrigin && true == this->roadFrameSet && nullptr != this->gameObjectPtr)
            {
                Ogre::SceneNode* node = this->gameObjectPtr->getSceneNode();
                if (nullptr != node)
                {
                    const Ogre::Vector3 liveWorldPos = node->_getDerivedPositionUpdated();
                    const Ogre::Quaternion liveOrientation = node->_getDerivedOrientationUpdated();

                    const Ogre::Vector3 expectedWorldPos = this->roadFrame * this->roadOrigin;
                    const bool positionChanged = false == MathHelper::getInstance()->vector3Equals(liveWorldPos, expectedWorldPos, 0.01f);
                    const bool orientationChanged = false == liveOrientation.equals(this->roadFrame, Ogre::Radian(0.001f));

                    if (true == positionChanged || true == orientationChanged)
                    {
                        // New frame = the node's actual current orientation.
                        const Ogre::Quaternion newFrame = liveOrientation;
                        // New origin, keeping the "node position == frame * origin"
                        // invariant used everywhere else in this file.
                        const Ogre::Vector3 newRoadOrigin = newFrame.Inverse() * liveWorldPos;
                        // Shared delta -- correct for translation, rotation, or
                        // both simultaneously (see the derivation above:
                        // cp.position - roadOrigin is a fixed invariant, so
                        // this single delta keeps that invariant true in the
                        // new frame for every stored point at once).
                        const Ogre::Vector3 delta = newRoadOrigin - this->roadOrigin;

                        for (RoadSegment& seg : this->roadSegments)
                        {
                            for (RoadControlPoint& cp : seg.controlPoints)
                            {
                                cp.position += delta;
                            }
                        }
                        this->roadOrigin = newRoadOrigin;
                        this->roadFrame = newFrame;

                        if (true == this->hasLoadedRoadEndpoint)
                        {
                            this->loadedRoadEndpoint += delta;
                        }

                        // Cached heights are keyed by LOCAL xz -- after the
                        // shift/rotation, the same local key now corresponds
                        // to a different world spot.
                        this->invalidateGroundHeightCache();

                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Segment mode entered: detected external GameObject move/rotate, resyncing "
                                                                                           "road data (positionChanged=" +
                                                                                               Ogre::StringConverter::toString(positionChanged) + ", orientationChanged=" + Ogre::StringConverter::toString(orientationChanged) + ")");

                        // ONE clean rebuild, not a repeated per-frame one.
                        this->rebuildMesh();
                    }
                }
            }

            // Go directly to mesh modify mode when switching to Segment edit mode, so the user can immediately select segments
            boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(NOWA::EditorManager::EDITOR_MESH_MODIFY_MODE, this->gameObjectPtr->getId(), ProceduralRoadComponent::getStaticClassName()));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
        }
        else
        {
            boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(NOWA::EditorManager::EDITOR_SELECT_MODE, this->gameObjectPtr->getId(), ProceduralRoadComponent::getStaticClassName()));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
        }
    }

    ProceduralRoadComponent::EditMode ProceduralRoadComponent::getEditModeEnum(void) const
    {
        return (this->editMode->getListSelectedValue() == "Segment") ? EditMode::SEGMENT : EditMode::OBJECT;
    }

    void ProceduralRoadComponent::deleteSelectedSegment(void)
    {
        if (this->selectedSegmentIndex < 0 || this->selectedSegmentIndex >= static_cast<int>(this->roadSegments.size()))
        {
            return;
        }

        std::vector<unsigned char> oldData = this->getRoadData();

        this->roadSegments.erase(this->roadSegments.begin() + this->selectedSegmentIndex);
        this->selectedSegmentIndex = -1;

        if (this->roadSegments.empty())
        {
            this->destroyRoadMesh();
            this->hasRoadOrigin = false;
            this->hasLoadedRoadEndpoint = false;
        }
        else
        {
            this->rebuildMesh();
            this->updateContinuationPoint();
        }

        // Overlay must update after the mesh rebuild (selectedSegmentIndex is -1 now)
        this->scheduleSegmentOverlayUpdate();

        // Wrap in undo transaction — identical pattern to confirmRoad/removeLastSegment
        std::vector<unsigned char> newData = this->getRoadData();

        boost::shared_ptr<EventDataCommandTransactionBegin> evtBegin(new EventDataCommandTransactionBegin("Delete Road Segment"));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtBegin);

        boost::shared_ptr<EventDataRoadModifyEnd> evtMod(new EventDataRoadModifyEnd(oldData, newData, this->gameObjectPtr->getId()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtMod);

        boost::shared_ptr<EventDataCommandTransactionEnd> evtEnd(new EventDataCommandTransactionEnd());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtEnd);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Deleted segment, remaining: " + Ogre::StringConverter::toString(this->roadSegments.size()));
    }

    int ProceduralRoadComponent::findNearestSegmentWithinRadius(const Ogre::Vector3& worldPos, Ogre::Real radius) const
    {
        if (this->roadSegments.empty())
        {
            return -1;
        }

        int bestSeg = -1;
        float bestDist = radius; // only accept hits within radius

        for (size_t si = 0; si < this->roadSegments.size(); ++si)
        {
            const RoadSegment& seg = this->roadSegments[si];
            for (size_t pi = 1; pi < seg.controlPoints.size(); ++pi)
            {
                Ogre::Vector3 a = seg.controlPoints[pi - 1].position;
                Ogre::Vector3 b = seg.controlPoints[pi].position;
                a.y = 0.0f;
                b.y = 0.0f;
                Ogre::Vector3 p(worldPos.x, 0.0f, worldPos.z);

                Ogre::Vector3 ab = b - a;
                float abLen2 = ab.dotProduct(ab);
                float t = (abLen2 > 1e-6f) ? Ogre::Math::Clamp((p - a).dotProduct(ab) / abLen2, 0.0f, 1.0f) : 0.0f;
                float dist = (a + ab * t - p).length();

                if (dist < bestDist)
                {
                    bestDist = dist;
                    bestSeg = static_cast<int>(si);
                }
            }
        }
        return bestSeg;
    }

    void ProceduralRoadComponent::createSegmentOverlay(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->segOverlayNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();

            this->segOverlayObject = this->gameObjectPtr->getSceneManager()->createManualObject();
            this->segOverlayObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
            this->segOverlayObject->setName("RoadSegOverlay_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()));
            this->segOverlayObject->setQueryFlags(0u);
            this->segOverlayObject->setCastShadows(false);
            this->segOverlayNode->attachObject(this->segOverlayObject);
            this->segOverlayNode->setVisible(false);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "ProceduralRoadComponent::createSegmentOverlay");
    }

    void ProceduralRoadComponent::destroySegmentOverlay(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            if (!this->segOverlayNode)
            {
                return;
            }
            this->segOverlayNode->detachAllObjects();
            if (this->segOverlayObject)
            {
                this->gameObjectPtr->getSceneManager()->destroyManualObject(this->segOverlayObject);
                this->segOverlayObject = nullptr;
            }
            this->segOverlayNode->getParentSceneNode()->removeAndDestroyChild(this->segOverlayNode);
            this->segOverlayNode = nullptr;
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "ProceduralRoadComponent::destroySegmentOverlay");
    }

    void ProceduralRoadComponent::scheduleSegmentOverlayUpdate(void)
    {
        if (true == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            return;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] scheduleSegmentOverlayUpdate: segmentMode=" + Ogre::StringConverter::toString(this->getEditModeEnum() == EditMode::SEGMENT) +
                                                                               " segments=" + Ogre::StringConverter::toString(this->roadSegments.size()) + " selectedIdx=" + Ogre::StringConverter::toString(this->selectedSegmentIndex) +
                                                                               " overlayObject=" + Ogre::StringConverter::toString(this->segOverlayObject != nullptr));

        if (nullptr == this->segOverlayObject || nullptr == this->gameObjectPtr)
        {
            return;
        }

        const bool segmentMode = (this->getEditModeEnum() == EditMode::SEGMENT);

        if (false == segmentMode || true == this->roadSegments.empty())
        {
            NOWA::GraphicsModule::RenderCommand hideCmd = [this]()
            {
                if (this->segOverlayObject)
                {
                    this->segOverlayObject->clear();
                }
                if (this->segOverlayNode)
                {
                    this->segOverlayNode->setVisible(false);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(hideCmd), "ProceduralRoadComponent::segOverlay_hide");
            return;
        }

        // ── Build line geometry entirely on main thread — NO raycasting ────────
        // Heights come from stored smoothedHeight on control points.
        // This is exactly the height the road mesh was built at, so the overlay
        // always sits on the road surface regardless of terrain shape.

        struct LV
        {
            Ogre::Vector3 pos;
            Ogre::ColourValue col;
        };
        std::vector<LV> lines;
        lines.reserve(this->roadSegments.size() * 32);

        const Ogre::Real halfW = this->roadWidth->getReal() * 0.5f + this->edgeWidth->getReal();
        const Ogre::Real pushY = 0.25f; // above road surface to avoid z-fighting
        const Ogre::Real crossR = std::max(0.3f, this->roadWidth->getReal() * 0.1f);

        const Ogre::ColourValue cGrey(0.35f, 0.35f, 0.35f, 1.0f);
        const Ogre::ColourValue cSelected(1.00f, 0.75f, 0.00f, 1.0f);
        const Ogre::ColourValue cEndpt(1.00f, 0.75f, 0.00f, 1.0f);

        auto addLine = [&](const Ogre::Vector3& a, const Ogre::Vector3& b, const Ogre::ColourValue& c)
        {
            lines.push_back({a, c});
            lines.push_back({b, c});
        };

        for (int si = 0; si < static_cast<int>(this->roadSegments.size()); ++si)
        {
            const RoadSegment& seg = this->roadSegments[si];
            if (seg.controlPoints.size() < 2)
            {
                continue;
            }

            const RoadControlPoint& cp0 = seg.controlPoints.front();
            const RoadControlPoint& cp1 = seg.controlPoints.back();
            const bool selected = (si == this->selectedSegmentIndex);
            const Ogre::ColourValue& lineCol = selected ? cSelected : cGrey;

            // Subdivide the segment and interpolate smoothedHeight linearly.
            // No raycasting — we use the heights that were already computed
            // when the segment was confirmed (smoothedHeight = what the road uses).
            const Ogre::Vector3 pA(cp0.position.x, 0.0f, cp0.position.z);
            const Ogre::Vector3 pB(cp1.position.x, 0.0f, cp1.position.z);
            const float segLen = Ogre::Vector2(pB.x - pA.x, pB.z - pA.z).length();
            const int N = std::max(4, static_cast<int>(segLen / 2.0f) + 1);

            const float h0 = cp0.smoothedHeight;
            const float h1 = cp1.smoothedHeight;

            std::vector<Ogre::Vector3> path;
            path.reserve(N + 1);
            for (int k = 0; k <= N; ++k)
            {
                const float t = static_cast<float>(k) / static_cast<float>(N);
                path.push_back(Ogre::Vector3(pA.x + (pB.x - pA.x) * t, h0 + (h1 - h0) * t + pushY, pA.z + (pB.z - pA.z) * t));
            }

            // Centerline
            for (int k = 0; k < static_cast<int>(path.size()) - 1; ++k)
            {
                addLine(path[k], path[k + 1], lineCol);
            }

            if (selected)
            {
                // Left and right edge strips
                for (int k = 0; k < static_cast<int>(path.size()) - 1; ++k)
                {
                    Ogre::Vector3 segDir = path[k + 1] - path[k];
                    segDir.y = 0.0f;
                    if (segDir.squaredLength() > 1e-6f)
                    {
                        segDir.normalise();
                    }
                    else
                    {
                        segDir = Ogre::Vector3::UNIT_Z;
                    }
                    const Ogre::Vector3 perp = Ogre::Vector3::UNIT_Y.crossProduct(segDir).normalisedCopy();

                    addLine(path[k] + perp * halfW, path[k + 1] + perp * halfW, cSelected);
                    addLine(path[k] + perp * -halfW, path[k + 1] + perp * -halfW, cSelected);
                }

                // Near cap
                {
                    Ogre::Vector3 segDir = path[1] - path[0];
                    segDir.y = 0.0f;
                    if (segDir.squaredLength() > 1e-6f)
                    {
                        segDir.normalise();
                    }
                    const Ogre::Vector3 perp = Ogre::Vector3::UNIT_Y.crossProduct(segDir).normalisedCopy();
                    addLine(path[0] + perp * halfW, path[0] + perp * -halfW, cSelected);
                }

                // Far cap
                {
                    const int last = static_cast<int>(path.size()) - 1;
                    Ogre::Vector3 segDir = path[last] - path[last - 1];
                    segDir.y = 0.0f;
                    if (segDir.squaredLength() > 1e-6f)
                    {
                        segDir.normalise();
                    }
                    const Ogre::Vector3 perp = Ogre::Vector3::UNIT_Y.crossProduct(segDir).normalisedCopy();
                    addLine(path[last] + perp * halfW, path[last] + perp * -halfW, cSelected);
                }

                // Endpoint crosses (flat in XZ at interpolated height)
                for (const Ogre::Vector3& ep : {path.front(), path.back()})
                {
                    addLine(ep + Ogre::Vector3(-crossR, 0, 0), ep + Ogre::Vector3(crossR, 0, 0), cEndpt);
                    addLine(ep + Ogre::Vector3(0, 0, -crossR), ep + Ogre::Vector3(0, 0, crossR), cEndpt);
                }
            }
        }

        // ── Upload on render thread ────────────────────────────────────────────
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[ProceduralRoadComponent] Overlay render cmd: lineCount=" + Ogre::StringConverter::toString(lines.size()) + " overlayObject=" + Ogre::StringConverter::toString(this->segOverlayObject != nullptr));

        NOWA::GraphicsModule::RenderCommand drawCmd = [this, lines = std::move(lines)]()
        {
            if (nullptr == this->segOverlayObject)
            {
                return;
            }
            this->segOverlayObject->clear();

            if (true == lines.empty())
            {
                if (this->segOverlayNode)
                {
                    this->segOverlayNode->setVisible(false);
                }
                return;
            }

            try
            {
                this->segOverlayObject->begin("WhiteNoLightingBackground", Ogre::OT_LINE_LIST);
                Ogre::uint32 idx = 0;
                for (const auto& v : lines)
                {
                    this->segOverlayObject->position(v.pos);
                    this->segOverlayObject->colour(v.col);
                    this->segOverlayObject->index(idx++);
                }
                this->segOverlayObject->end();

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralRoadComponent] Overlay committed, verts=" + Ogre::StringConverter::toString(idx));
            }
            catch (Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralRoadComponent] Overlay begin() FAILED: " + e.getDescription());
            }

            if (this->segOverlayNode)
            {
                this->segOverlayNode->setOrientation(this->roadFrame);
                this->segOverlayNode->setVisible(true);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(drawCmd), "ProceduralRoadComponent::segOverlay_draw");
    }

    // =========================================================================
    //  Lua API
    // =========================================================================

    ProceduralRoadComponent* getProceduralRoadComponent(GameObject* go)
    {
        return NOWA::makeStrongPtr(go->getComponent<ProceduralRoadComponent>()).get();
    }

    ProceduralRoadComponent* getProceduralRoadComponentFromName(GameObject* go, const Ogre::String& name)
    {
        return NOWA::makeStrongPtr(go->getComponentFromName<ProceduralRoadComponent>(name)).get();
    }

    void ProceduralRoadComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<ProceduralRoadComponent, GameObjectComponent>("ProceduralRoadComponent")

                // ── Activation ────────────────────────────────────────────────
                .def("setActivated", &ProceduralRoadComponent::setActivated)
                .def("isActivated", &ProceduralRoadComponent::isActivated)

                // ── Road dimensions ───────────────────────────────────────────
                .def("setRoadWidth", &ProceduralRoadComponent::setRoadWidth)
                .def("getRoadWidth", &ProceduralRoadComponent::getRoadWidth)
                .def("setEdgeWidth", &ProceduralRoadComponent::setEdgeWidth)
                .def("getEdgeWidth", &ProceduralRoadComponent::getEdgeWidth)
                .def("setCurbHeight", &ProceduralRoadComponent::setCurbHeight)
                .def("getCurbHeight", &ProceduralRoadComponent::getCurbHeight)
                .def("setHeightOffset", &ProceduralRoadComponent::setHeightOffset)
                .def("getHeightOffset", &ProceduralRoadComponent::getHeightOffset)

                // ── Road style ────────────────────────────────────────────────
                .def("setRoadStyle", &ProceduralRoadComponent::setRoadStyle)
                .def("getRoadStyle", &ProceduralRoadComponent::getRoadStyle)

                // ── Terrain adaptation ────────────────────────────────────────
                .def("setAdaptToGround", &ProceduralRoadComponent::setAdaptToGround)
                .def("getAdaptToGround", &ProceduralRoadComponent::getAdaptToGround)
                .def("setMaxGradient", &ProceduralRoadComponent::setMaxGradient)
                .def("getMaxGradient", &ProceduralRoadComponent::getMaxGradient)
                .def("setSmoothingFactor", &ProceduralRoadComponent::setSmoothingFactor)
                .def("getSmoothingFactor", &ProceduralRoadComponent::getSmoothingFactor)
                .def("setEnableBanking", &ProceduralRoadComponent::setEnableBanking)
                .def("getEnableBanking", &ProceduralRoadComponent::getEnableBanking)
                .def("setBankingAngle", &ProceduralRoadComponent::setBankingAngle)
                .def("getBankingAngle", &ProceduralRoadComponent::getBankingAngle)

                // ── Grid / snap ───────────────────────────────────────────────
                .def("setSnapToGrid", &ProceduralRoadComponent::setSnapToGrid)
                .def("getSnapToGrid", &ProceduralRoadComponent::getSnapToGrid)
                .def("setGridSize", &ProceduralRoadComponent::setGridSize)
                .def("getGridSize", &ProceduralRoadComponent::getGridSize)

                // ── Datablocks ────────────────────────────────────────────────
                .def("setCenterDatablock", &ProceduralRoadComponent::setCenterDatablock)
                .def("getCenterDatablock", &ProceduralRoadComponent::getCenterDatablock)
                .def("setEdgeDatablock", &ProceduralRoadComponent::setEdgeDatablock)
                .def("getEdgeDatablock", &ProceduralRoadComponent::getEdgeDatablock)
                .def("setJunctionDatablock", &ProceduralRoadComponent::setJunctionDatablock)
                .def("getJunctionDatablock", &ProceduralRoadComponent::getJunctionDatablock)

                // ── UV tiling ─────────────────────────────────────────────────
                .def("setCenterUVTiling", &ProceduralRoadComponent::setCenterUVTiling)
                .def("getCenterUVTiling", &ProceduralRoadComponent::getCenterUVTiling)
                .def("setEdgeUVTiling", &ProceduralRoadComponent::setEdgeUVTiling)
                .def("getEdgeUVTiling", &ProceduralRoadComponent::getEdgeUVTiling)

                // ── Curve quality ─────────────────────────────────────────────
                .def("setCurveSubdivisions", &ProceduralRoadComponent::setCurveSubdivisions)
                .def("getCurveSubdivisions", &ProceduralRoadComponent::getCurveSubdivisions)

                // ── Segment management ────────────────────────────────────────
                .def("getSegmentCount", &ProceduralRoadComponent::getSegmentCount)
                .def("addRoadSegment", &ProceduralRoadComponent::addRoadSegment)];

        // ── LuaScriptApi documentation ─────────────────────────────────────────
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralRoadComponent", "class inherits GameObjectComponent", ProceduralRoadComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralRoadComponent", "void setActivated(bool activated)", "Activates or deactivates the road component.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralRoadComponent", "void setRoadWidth(float width)", "Sets the road surface width in world units.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralRoadComponent", "void setEdgeWidth(float width)", "Sets the edge/curb width on each side of the road.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralRoadComponent", "void setCurbHeight(float height)", "Sets the height of the raised curb. 0 = flat edge strip.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralRoadComponent", "void setRoadStyle(string style)", "Sets road style. Values: 'Paved', 'Highway', 'Trail', 'Dirt', 'Cobblestone'.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralRoadComponent", "void setAdaptToGround(bool adapt)", "If true, road surface follows terrain height.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralRoadComponent", "void setCenterDatablock(string name)", "Sets the PBS datablock for the road center surface.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralRoadComponent", "void setEdgeDatablock(string name)", "Sets the PBS datablock for the road edge / curb.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralRoadComponent", "void setJunctionDatablock(string name)", "Sets the PBS datablock for the junction.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralRoadComponent", "int getSegmentCount()", "Returns the number of road segments currently placed.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralRoadComponent", "void addRoadSegment(Vector3 start, Vector3 end)", "Adds a single road segment from start to end world position and rebuilds.");

        // ── Register on GameObject and GameObjectController ────────────────────
        gameObjectClass.def("getProceduralRoadComponent", (ProceduralRoadComponent * (*)(GameObject*)) & getProceduralRoadComponent);
        gameObjectClass.def("getProceduralRoadComponentFromName", &getProceduralRoadComponentFromName);
        gameObjectControllerClass.def("castProceduralRoadComponent", &GameObjectController::cast<ProceduralRoadComponent>);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralRoadComponent getProceduralRoadComponent()", "Gets the ProceduralRoadComponent from this GameObject.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralRoadComponent getProceduralRoadComponentFromName(string name)", "Gets a named ProceduralRoadComponent from this GameObject.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "ProceduralRoadComponent castProceduralRoadComponent(ProceduralRoadComponent other)", "Casts for Lua auto-completion support.");
    }

} // namespace NOWA