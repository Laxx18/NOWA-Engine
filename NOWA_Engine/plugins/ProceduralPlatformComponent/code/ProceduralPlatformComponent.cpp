/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#include "NOWAPrecompiled.h"
#include "ProceduralPlatformComponent.h"
#include "camera/CameraManager.h"
#include "editor/EditorManager.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/GameObjectTitleComponent.h"
#include "gameobject/NodeComponent.h"
#include "gameobject/PhysicsArtifactComponent.h"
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
#include "Vao/OgreAsyncTicket.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

#include "OgreAbiUtils.h"

// <fstream> is still here for ONE reason: loadLegacyPlatformDataFile, the read-only import
// of pre-"Path Data" scenes. Nothing in this component writes to disk any more - the path
// goes into the scene XML (see serializePathData) and exportMesh goes through Ogre's own
// MeshSerializer. <filesystem> and <system_error> are gone with the file deletion code.
#include <fstream>

// =============================================================================
// STATUS: complete. Every method declared in ProceduralPlatformComponent.h is defined in
// this file (constructor, Plugin boilerplate, XML round-trip, input handling, placement
// lifecycle, rebuildMesh + curve/smoothing helpers, style generators, junction fill, mesh
// creation/destruction/preview, path serialisation + undo/redo, segment mode, snapping,
// cross-network merging, batch API, event handlers, Lua API).
//
// PERSISTENCE: the path is stored as a base64 "Path Data" property inside the scene XML
// (serializePathData / deserializePathData, written by writeXML, read by init). There is no
// "Platform_<id>.platformdata" file any more - any left over from an earlier build are
// orphans and can be deleted. The mesh is always swept from the path in handleSceneParsed
// rather than restored from a cache.
//
// Known deliberate scope differences from ProceduralRoadComponent (all flagged inline where
// they occur too):
//   - No closed-loop chain support (no isClosed/generateSeamQuad equivalent).
//   - No computeMiterData equivalent - Depth is orthogonal to the whole path plane and
//     uniform everywhere, so there is no per-point offset direction to precompute.
//   - Wood/Stone/Ice are structurally identical plain boxes (generatePlatformBox with
//     topBevel=0, rimHeight=0) - only Grass (chamfer bevel) and Metal (raised rim) get
//     distinct geometry; the rest rely on their assigned datablock texture for visual
//     distinction, same as most simple block-style platformers.
//   - Event type 0xF1A7F04D for EventDataPlatformModifyEnd and the "Platform" category name
//     are both still unconfirmed against your project's own registries - grep your
//     Events.h/category constants before relying on either.
// =============================================================================

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    ProceduralPlatformComponent::ProceduralPlatformComponent() :
        PlatformComponentBase(),
        name("ProceduralPlatformComponent"),
        activated(new Variant(ProceduralPlatformComponent::AttrActivated(), true, this->attributes)),
        platformDepth(new Variant(ProceduralPlatformComponent::AttrPlatformDepth(), 10.0f, this->attributes)),
        platformHeight(new Variant(ProceduralPlatformComponent::AttrPlatformHeight(), 1.0f, this->attributes)),
        keepGround(new Variant(ProceduralPlatformComponent::AttrKeepGround(), false, this->attributes)),
        platformStyle(new Variant(ProceduralPlatformComponent::AttrPlatformStyle(), {"Grass", "Wood", "Stone", "Ice", "Metal"}, this->attributes)),
        snapToGrid(new Variant(ProceduralPlatformComponent::AttrSnapToGrid(), false, this->attributes)),
        gridSize(new Variant(ProceduralPlatformComponent::AttrGridSize(), 1.0f, this->attributes)),
        smoothingFactor(new Variant(ProceduralPlatformComponent::AttrSmoothingFactor(), 0.5f, this->attributes)),
        useGrass(new Variant(ProceduralPlatformComponent::AttrUseGrass(), false, this->attributes)),
        grassMaterialName(new Variant(ProceduralPlatformComponent::AttrGrassMaterialName(), Ogre::String("SwayingGrass16Material"), this->attributes)),
        grassDensity(new Variant(ProceduralPlatformComponent::AttrGrassDensity(), 20.0f, this->attributes)),
        grassBladeWidth(new Variant(ProceduralPlatformComponent::AttrGrassBladeWidth(), 0.15f, this->attributes)),
        grassBladeHeight(new Variant(ProceduralPlatformComponent::AttrGrassBladeHeight(), 0.5f, this->attributes)),
        useTrees(new Variant(ProceduralPlatformComponent::AttrUseTrees(), false, this->attributes)),
        treeMeshName(new Variant(ProceduralPlatformComponent::AttrTreeMeshName(), Ogre::String("treeAOG-17birTall.mesh"), this->attributes)),
        treeSpacing(new Variant(ProceduralPlatformComponent::AttrTreeSpacing(), 8.0f, this->attributes)),
        treeZStart(new Variant(ProceduralPlatformComponent::AttrTreeZStart(), 0.5f, this->attributes)),
        treeScale(new Variant(ProceduralPlatformComponent::AttrTreeScale(), 1.0f, this->attributes)),
        treeBranchClusterCount(new Variant(ProceduralPlatformComponent::AttrTreeBranchClusterCount(), 8, this->attributes)),
        treeScaleVariation(new Variant(ProceduralPlatformComponent::AttrTreeScaleVariation(), 0.0f, this->attributes)),
        streamDistance(new Variant(ProceduralPlatformComponent::AttrStreamDistance(), 0.0f, this->attributes)),
        treeGapsX(new Variant(ProceduralPlatformComponent::AttrTreeGapsX(), Ogre::String(""), this->attributes)),
        curveSubdivisions(new Variant(ProceduralPlatformComponent::AttrCurveSubdivisions(), 10, this->attributes)),
        surfaceDatablock(new Variant(ProceduralPlatformComponent::AttrSurfaceDatablock(), "grass_clean", this->attributes)),
        groundDatablock(new Variant(ProceduralPlatformComponent::AttrGroundDatablock(), "rockClif_D", this->attributes)),
        surfaceUVTiling(new Variant(ProceduralPlatformComponent::AttrSurfaceUVTiling(), Ogre::Vector2(1.0f, 5.0f), this->attributes)),
        groundUVTiling(new Variant(ProceduralPlatformComponent::AttrGroundUVTiling(), Ogre::Vector2(1.0f, 1.0f), this->attributes)),
        editMode(new Variant(ProceduralPlatformComponent::AttrEditMode(), std::vector<Ogre::String>{"Object", "Segment"}, this->attributes)),
        convertToMesh(new Variant(ProceduralPlatformComponent::AttrConvertToMesh(), Ogre::String("Convert to Mesh"), this->attributes)),
        buildState(BuildState::IDLE),
        isEditorMeshModifyMode(false),
        isSelected(false),
        currentSurfaceVertexIndex(0),
        currentGroundVertexIndex(0),
        platformItem(nullptr),
        previewItem(nullptr),
        previewNode(nullptr),
        streamTimer(0.0f),
        streamingActive(false),
        isShiftPressed(true),
        isShiftKeyDown(false),
        isCtrlPressed(false),
        hasPlatformOrigin(false),
        platformFrame(Ogre::Quaternion::IDENTITY),
        keepGroundWorldY(0.0f),
        hasKeepGroundY(false),
        otherPlatformQuery(nullptr),
        pendingCrossNetworkSnap(false),
        pendingMergeOtherPlatform(nullptr),
        cachedNumSurfaceVertices(0),
        cachedNumGroundVertices(0),
        originPositionSet(false),
        hasLoadedPlatformEndpoint(false),
        loadedPlatformEndpointHeight(0.0f),
        selectedSegmentIndex(-1),
        segOverlayNode(nullptr),
        segOverlayObject(nullptr),
        isExtendingFromSegment(false),
        isSnapToOwnPlatform(false),
        snapToPlatformSegmentIdx(-1),
        snapRadius(0.0f),
        bBatchMode(false),
        platformLoadedFromScene(false),
        legacyPathDataMigrationPending(false),
        isCloning(false),
        physicsArtifactComponent(nullptr)
    {
        this->platformStyle->setDescription("Style of the platform to generate.");
        this->platformDepth->setDescription("Z-thickness of the platform slab - how far it extends front-to-back on the fixed depth plane (meters). "
                                            "Plays the same cross-section role roadWidth plays for a road, just on the depth axis instead of "
                                            "sideways, since the drawn path already IS the platform's walkable shape.");
        this->platformHeight->setDescription("How far the solid platform body extends downward from the top walkable surface (meters).");
        this->keepGround->setDescription("If true, the body is filled straight down from the top surface to the level's bottom border (the floor top of the "
                                         "ProceduralPlatformBoundaryComponent, else the lower scene bound), however high the platform is pulled. "
                                         "Platform Height is then only the minimum thickness.");
        this->smoothingFactor->setDescription("Amount of height smoothing between connected segments (0-1, higher = smoother gradients).");
        this->useGrass->setDescription("If true, scatters procedural cross-quad grass blades over the platform's walkable surface. "
                                       "Blades use the Wind HLMS datablock below and sway when a WindComponent exists in the scene. "
                                       "Blades are regenerated from the path, never saved with the platform data.");
        this->grassMaterialName->setDescription("Wind HLMS datablock name for grass blades (must be registered as HLMS_USER0). "
                                                "Falls back to a PBS datablock of the same name if the Wind HLMS does not have it.");
        this->grassDensity->setDescription("Grass blades per square meter of walkable surface.");
        this->grassDensity->setConstraints(0.1f, 200.0f);
        this->grassBladeWidth->setDescription("Half-width of one grass blade in meters. Wider = lush, narrower = fine grass.");
        this->grassBladeWidth->setConstraints(0.01f, 2.0f);
        this->grassBladeHeight->setDescription("Height of one grass blade in meters, measured along the surface normal - so blades stand "
                                               "up from a flat platform and stick out sideways from a vertical wall.");
        this->grassBladeHeight->setConstraints(0.05f, 5.0f);
        this->useTrees->setDescription("If true, places instances of the tree mesh below along the platform, standing upright in world "
                                       "space. Leaves sway when a WindComponent exists and a matching Swaying datablock is authored.");
        this->treeMeshName->setDescription("Mesh file used for the trees, e.g. 'Tree.mesh'. Any authored mesh works; submeshes whose "
                                           "datablock name contains leaf/leaves/twig are treated as foliage and made to sway, while "
                                           "bark/trunk/branch/wood submeshes stay rigid.");
        this->treeSpacing->setDescription("Distance in meters along the platform between two trees. Larger = fewer trees.");
        this->treeSpacing->setConstraints(0.5f, 200.0f);
        this->treeZStart->setDescription("Trees are only placed BEHIND this line, away from the camera. The value is the distance from "
                                         "the middle of the platform towards the back: 0 fills the whole back half, larger values push "
                                         "the trees further back and leave more of the running lane clear. At Platform Depth / 2 the "
                                         "window is empty and no trees are placed.");
        this->treeZStart->setConstraints(0.0f, 50.0f);
        this->treeScale->setDescription("Uniform scale applied to each tree instance.");
        this->treeScale->setConstraints(0.01f, 20.0f);
        this->treeBranchClusterCount->setDescription("Number of pseudo-branches the leaf vertices are clustered into. Each cluster sways "
                                                     "with its own phase offset, so the canopy does not move as one rigid block. "
                                                     "Higher = finer motion, at the cost of a longer one-off mesh preparation.");
        this->treeBranchClusterCount->setConstraints(1, 64);
        this->treeMeshName->setDescription("Tree mesh, or several separated by ';' (e.g. 'tree_jng1.mesh;tree_jng2.mesh;tree_jng2g.mesh'). "
                                           "Each tree picks one of them at random; the choice is the same after every rebuild.");
        this->treeScaleVariation->setDescription("Random size per tree: 0 = every tree has exactly Tree Scale, 0.3 = Tree Scale * (0.7 .. 1.3). "
                                                 "The size per tree is the same after every rebuild.");
        this->treeScaleVariation->setConstraints(0.0f, 0.95f);
        this->streamDistance->setDescription("Streaming of grass and trees for big platforms, in meters. 0 = off, everything always exists. "
                                             "Greater 0 = in the game (and while the simulation runs in the editor) only the 10 m cells "
                                             "within this x/y distance of the camera exist; they are loaded when the camera comes closer "
                                             "and unloaded 8 m further away. Use a bit more than half the visible width (e.g. 40), "
                                             "then the loading happens outside the view. In the editor without simulation everything is shown.");
        this->streamDistance->setConstraints(0.0f, 1000.0f);
        this->treeGapsX->setDescription("X ranges in world space without trees, 'min:max' separated by ';', e.g. '80:95;120:130'. "
                                        "For a gap in the forest behind the lane, where something passes through it. Empty = trees everywhere.");
        this->curveSubdivisions->setDescription("Number of segments for curved platform paths (higher = smoother).");

        this->surfaceDatablock->setDescription("The top walkable surface datablock to set (e.g. grass, wood plank top).");
        this->surfaceDatablock->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");
        this->groundDatablock->setDescription("PBS datablock for the platform body (sides/bottom, e.g. striped dirt, wood grain). "
                                              "Falls back to Surface Datablock when left empty. Also used for junction fan patches "
                                              "(where 3+ segments meet) - there is no separate junction property.");
        this->groundDatablock->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");

        this->editMode->setDescription("Object: click-drag to build platforms.\n"
                                       "Segment: LMB to select a segment, X to delete it, E to extend.");
        this->editMode->addUserData(GameObject::AttrActionNoUndo());

        this->convertToMesh->setDescription("Converts this procedural platform to a static mesh file. "
                                            "This is a ONE-WAY operation! After conversion:\n"
                                            "- The platform mesh is exported to the Procedural resource folder\n"
                                            "- This ProceduralPlatformComponent is removed\n"
                                            "- The GameObject will use the static mesh file\n"
                                            "- You can no longer edit the platform procedurally\n"
                                            "- The mesh will benefit from Ogre's graphics caching (no FPS drops)\n\n"
                                            "Use this when you're finished designing the platform and want optimal performance.");
        this->convertToMesh->addUserData(GameObject::AttrActionExec());
        this->convertToMesh->addUserData(GameObject::AttrActionNeedRefresh());
        this->convertToMesh->addUserData(GameObject::AttrActionExecId(), "ProceduralPlatformComponent.ConvertToMesh");
    }

    ProceduralPlatformComponent::~ProceduralPlatformComponent()
    {
    }

    void ProceduralPlatformComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<ProceduralPlatformComponent>(ProceduralPlatformComponent::getStaticClassId(), ProceduralPlatformComponent::getStaticClassName());
    }

    void ProceduralPlatformComponent::initialise()
    {
    }

    void ProceduralPlatformComponent::shutdown()
    {
    }

    void ProceduralPlatformComponent::uninstall()
    {
    }

    const Ogre::String& ProceduralPlatformComponent::getName() const
    {
        return this->name;
    }

    void ProceduralPlatformComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool ProceduralPlatformComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        this->platformLoadedFromScene = true;

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrPlatformDepth())
        {
            this->platformDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrPlatformHeight())
        {
            this->platformHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional: scenes saved before Keep Ground existed have no such property, then it stays false.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrKeepGround())
        {
            this->keepGround->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrPlatformStyle())
        {
            this->platformStyle->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrSnapToGrid())
        {
            this->snapToGrid->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrGridSize())
        {
            this->gridSize->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrSmoothingFactor())
        {
            this->smoothingFactor->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Each of these is guarded individually rather than as a block: a scene saved before
        // the grass attributes existed has none of them, and init() walks the property list
        // strictly in order, so every read must be skippable on its own.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrUseGrass())
        {
            this->useGrass->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrGrassMaterialName())
        {
            this->grassMaterialName->setValue(XMLConverter::getAttrib(propertyElement, "data", "SwayingGrass16Material"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrGrassDensity())
        {
            this->grassDensity->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 8.0f), 0.1f, 200.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrGrassBladeWidth())
        {
            this->grassBladeWidth->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.15f), 0.01f, 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrGrassBladeHeight())
        {
            this->grassBladeHeight->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.5f), 0.05f, 5.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrUseTrees())
        {
            this->useTrees->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrTreeMeshName())
        {
            this->treeMeshName->setValue(XMLConverter::getAttrib(propertyElement, "data", "Tree.mesh"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrTreeSpacing())
        {
            this->treeSpacing->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 8.0f), 0.5f, 200.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrTreeZStart())
        {
            this->treeZStart->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.5f), 0.0f, 50.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrTreeScale())
        {
            this->treeScale->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.0f), 0.01f, 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrTreeBranchClusterCount())
        {
            this->treeBranchClusterCount->setValue(Ogre::Math::Clamp(XMLConverter::getAttribInt(propertyElement, "data", 8), 1, 64));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional (since 2026-12-21): older scenes do not have them.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrTreeScaleVariation())
        {
            this->treeScaleVariation->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.0f), 0.0f, 0.95f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrStreamDistance())
        {
            this->streamDistance->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.0f), 0.0f, 1000.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional (since 2026-12-22): older scenes do not have it.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrTreeGapsX())
        {
            this->treeGapsX->setValue(XMLConverter::getAttrib(propertyElement, "data", ""));
            this->parseTreeGapsX();
            propertyElement = propertyElement->next_sibling("property");
        }
        // Backward compatibility: scenes saved before Max Gradient and Max Turn Angle were
        // removed still carry both properties, in this position, in their XML. init() walks
        // the property list strictly in order, so an unconsumed property would leave the
        // reader stuck on it and silently drop EVERY attribute after it. Skip over them
        // without reading their values. Note both are gone for good, not merely defaulted -
        // see smoothHeightTransitions and updatePlatformPreview for why neither has a
        // meaning any more.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Max Gradient")
        {
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Max Turn Angle")
        {
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrCurveSubdivisions())
        {
            this->curveSubdivisions->setValue(XMLConverter::getAttribInt(propertyElement, "data", 10));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrSurfaceDatablock())
        {
            this->surfaceDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrGroundDatablock())
        {
            this->groundDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Backward compatibility: scenes saved before Junction Datablock was removed (it now
        // always reuses Ground Datablock) still have this property in their XML - skip over
        // it without reading its value, so older saves keep loading correctly instead of
        // getting the reader stuck here and silently failing every property after it.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Junction Datablock")
        {
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrSurfaceUVTiling())
        {
            this->surfaceUVTiling->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrGroundUVTiling())
        {
            this->groundUVTiling->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // The path itself. Deliberately the LAST property, so every attribute above keeps the
        // exact position it had while the path still lived in a .platformdata file - a scene
        // saved before this change simply has no Path Data property here and loads with an
        // empty path, which is also what an old, now orphaned .platformdata file effectively
        // means (nothing reads it any more, it can just be deleted).
        //
        // Decoding happens here, but only into plain CPU-side data. Nothing Ogre-related is
        // touched: init() runs before postInit, so there is no scene node, no query and no
        // frame yet. The mesh is built later, in handleSceneParsed.
        //
        // Its mere PRESENCE - empty or not - is also what tells this component that the scene
        // was written by a build that already had this property. If it is missing entirely,
        // the scene is older than the change and its path still lives in a
        // "Platform_<id>.platformdata" file next to it, so the legacy import is armed for
        // handleSceneParsed. See loadLegacyPlatformDataFile.
        bool pathDataPropertyPresent = false;

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformComponent::AttrPathData())
        {
            pathDataPropertyPresent = true;

            const Ogre::String encodedPathData = XMLConverter::getAttrib(propertyElement, "data");
            propertyElement = propertyElement->next_sibling("property");

            if (false == encodedPathData.empty())
            {
                this->deserializePathData(encodedPathData);
            }
        }

        this->legacyPathDataMigrationPending = (false == pathDataPropertyPresent);

        return true;
    }

    GameObjectCompPtr ProceduralPlatformComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        ProceduralPlatformComponentPtr clonedCompPtr(boost::make_shared<ProceduralPlatformComponent>());

        clonedCompPtr->isCloning = true;

        // setOwner() must come before anything else - the setters below reach through
        // gameObjectPtr, and a null owner there would crash rather than silently do nothing.
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        // ORDER MATTERS, and it is the reverse of what looks natural: the attribute setters
        // run FIRST, while the clone's path is still EMPTY, and the path is copied in
        // afterwards.
        //
        // Copying the path first looks like the safer order (every rebuild-triggering setter
        // guards itself with "if (false == this->platformSegments.empty())", so with an empty
        // path none of them build anything) - but that is exactly what has to be avoided
        // here. A setter that rebuilds at THIS point runs createPlatformMeshInternal against
        // a component whose postInit() has not happened yet: no platformFrame, no
        // platformPlaneAnchor, no preview node, and - the part that actually breaks it - a
        // GameObject that has not been initialised. createPlatformMeshInternal ends with
        // attachObject + gameObjectPtr->init(platformItem), and the cloned GameObject's own
        // initialisation afterwards replaces that, so the item is built, thrown away, and the
        // clone ends up with correct attributes and no visible mesh - with no error anywhere,
        // because nothing actually failed.
        //
        // So: attributes now, path as plain data, and ONE rebuild later in postInit(), where
        // the environment is guaranteed - the same deferral the scene-load path uses.
        clonedCompPtr->setPlatformDepth(this->platformDepth->getReal());
        clonedCompPtr->setPlatformHeight(this->platformHeight->getReal());
        clonedCompPtr->setKeepGround(this->keepGround->getBool());
        clonedCompPtr->setPlatformStyle(this->platformStyle->getListSelectedValue());
        clonedCompPtr->setSnapToGrid(this->snapToGrid->getBool());
        clonedCompPtr->setGridSize(this->gridSize->getReal());
        clonedCompPtr->setSmoothingFactor(this->smoothingFactor->getReal());
        clonedCompPtr->setCurveSubdivisions(this->curveSubdivisions->getInt());
        clonedCompPtr->setSurfaceDatablock(this->surfaceDatablock->getString());
        clonedCompPtr->setGroundDatablock(this->groundDatablock->getString());
        clonedCompPtr->setSurfaceUVTiling(this->surfaceUVTiling->getVector2());
        clonedCompPtr->setGroundUVTiling(this->groundUVTiling->getVector2());
        clonedCompPtr->setUseGrass(this->useGrass->getBool());
        clonedCompPtr->setGrassMaterialName(this->grassMaterialName->getString());
        clonedCompPtr->setGrassDensity(this->grassDensity->getReal());
        clonedCompPtr->setGrassBladeWidth(this->grassBladeWidth->getReal());
        clonedCompPtr->setGrassBladeHeight(this->grassBladeHeight->getReal());
        clonedCompPtr->setUseTrees(this->useTrees->getBool());
        clonedCompPtr->setTreeMeshName(this->treeMeshName->getString());
        clonedCompPtr->setTreeSpacing(this->treeSpacing->getReal());
        clonedCompPtr->setTreeZStart(this->treeZStart->getReal());
        clonedCompPtr->setTreeScale(this->treeScale->getReal());
        clonedCompPtr->setTreeBranchClusterCount(this->treeBranchClusterCount->getInt());
        clonedCompPtr->setTreeScaleVariation(this->treeScaleVariation->getReal());
        clonedCompPtr->setStreamDistance(this->streamDistance->getReal());
        clonedCompPtr->setTreeGapsX(this->treeGapsX->getString());

        // Edit Mode is deliberately NOT cloned - it is transient editor state (see its
        // AttrActionNoUndo tag and its exclusion from writeXML), not part of the object's
        // data. A cloned platform starts in Object mode regardless of this one's mode.

        clonedCompPtr->setActivated(this->activated->getBool());

        // The path, as plain data. Direct member assignment on purpose: there is no setter
        // for it, and there must not be one that builds - see the block above.
        clonedCompPtr->platformSegments = this->platformSegments;

        // The origin has to come along with the path, and it is the piece that is easiest to
        // forget: rebuildMesh subtracts it from every control point to get the mesh's LOCAL
        // space (see "originToUse" there). Left at zero, the clone's vertices would come out
        // in absolute path coordinates while its node sits somewhere else entirely - a
        // platform drawn hundreds of units away from where the object is, which reads as
        // "nothing was generated" just as convincingly as an actual failure.
        clonedCompPtr->platformOrigin = this->platformOrigin;
        clonedCompPtr->cachedPlatformOrigin = this->platformOrigin;
        clonedCompPtr->hasPlatformOrigin = this->hasPlatformOrigin;

        // Pre-set, so createPlatformMeshInternal does NOT snap the clone's scene node onto
        // the source's origin. Where the clone sits is the editor's decision (same spot, or
        // offset by whatever the clone action applies), and postInit re-anchors the copied
        // path onto that position rather than the other way round.
        clonedCompPtr->originPositionSet = true;

        clonedCompPtr->platformClonedNeedsRebuild = (false == this->platformSegments.empty());

        clonedGameObjectPtr->addComponent(clonedCompPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        clonedCompPtr->isCloning = false;

        return clonedCompPtr;
    }

    bool ProceduralPlatformComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Init platform component for game object: " + this->gameObjectPtr->getName());

        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformComponent::handleMeshModifyMode), NOWA::EventDataEditorMode::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformComponent::handleGameObjectSelected), NOWA::EventDataGameObjectSelected::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformComponent::handleComponentManuallyDeleted), EventDataDeleteComponent::getStaticEventType());

        this->gameObjectPtr->changeCategory("Platform");

        // Separate query, ALL_CATEGORIES_ID, so it can see ANY other GameObject's platform
        // item regardless of category - deliberately independent of any obstacle/ground
        // category scoping. Used only by findOtherPlatformNearby().
        this->otherPlatformQuery = this->gameObjectPtr->getSceneManager()->createRayQuery(Ogre::Ray(), GameObjectController::ALL_CATEGORIES_ID);
        this->otherPlatformQuery->setSortByDistance(true);

        // Capture the fixed depth plane from the GameObject's OWN current transform.
        // Unlike ProceduralRoadComponent::roadFrame (derived from a terrain-hit normal, so
        // it can only be known once the user's first click lands somewhere), this doesn't
        // need to wait for anything: "fixed -Z-axis" means the depth layer is already
        // decided by wherever this (empty) GameObject was placed - via the normal gizmo -
        // before this component was added. Works identically whether the GameObject was
        // just created (fresh build) or is being restored from a saved scene (the saved
        // node transform already encodes the intended plane).
        this->platformFrame = this->gameObjectPtr->getSceneNode()->_getDerivedOrientationUpdated();
        this->platformPlaneAnchor = this->gameObjectPtr->getSceneNode()->_getDerivedPositionUpdated();

        assert(GraphicsModule::getInstance()->isRenderThread() && "postInit() must be called from the main/logic thread! Use queueEvent() from other threads.");

        // A cloned GameObject can still carry the source platform's generated Items on
        // its scene node. The cloned component does not own those pointers yet, so its
        // normal destroy path cannot remove them. Clear every inherited Item before the
        // first clone rebuild; otherwise the old platform (including grass/trees) remains
        // renderable and selectable beside the resized clone.
        std::vector<Ogre::Item*> itemsToDestroy;

        Ogre::SceneNode* sceneNode = this->gameObjectPtr->getSceneNode();
        if (nullptr != sceneNode)
        {
            Ogre::SceneNode::ObjectIterator objectIterator = sceneNode->getAttachedObjectIterator();

            while (objectIterator.hasMoreElements())
            {
                Ogre::MovableObject* movableObject = objectIterator.getNext();

                Ogre::Item* item = dynamic_cast<Ogre::Item*>(movableObject);
                if (nullptr != item)
                {
                    itemsToDestroy.push_back(item);
                }
            }

            for (Ogre::Item* item : itemsToDestroy)
            {
                sceneNode->detachObject(item);
                this->gameObjectPtr->getSceneManager()->destroyItem(item);
                this->currentGroundVertexIndex = 0;
                this->currentSurfaceVertexIndex = 0;
            }
        }

        this->platformItem = nullptr;
        this->gameObjectPtr->nullMovableObject();

        // Create preview scene node
        this->previewNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();

        // Start with add-platform mode by default
        this->isShiftPressed = true;

        if (true == this->platformLoadedFromScene)
        {
            // Loaded from a saved scene is NOT regenerated here - deferred to
            // handleSceneParsed(), which fires once every GameObject in the scene has
            // finished its own postInit(). See ProceduralRoadComponent::postInit for the
            // detailed rationale (category/query safety during scene load); this component
            // has no such terrain/category dependency itself, but the deferral is kept for
            // consistency and because it costs nothing to wait one extra event.
            this->platformLoadedFromScene = false;

            AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformComponent::handleSceneParsed), EventDataSceneParsed::getStaticEventType());
        }

        this->createSegmentOverlay();

        // Adjust snap radius here
        this->snapRadius = this->platformDepth->getReal() * 0.4f;

        // A CLONE has neither an init() nor an EventDataSceneParsed to hang its first build
        // on - it is created while the scene is already running, so the deferral above does
        // not apply to it. clone() therefore copies the path as plain data and sets this
        // flag, and the single rebuild happens HERE, at the one point where the scene node,
        // platformFrame, platformPlaneAnchor, the preview node and the GameObject's own
        // initialisation all exist.
        if (true == this->platformClonedNeedsRebuild)
        {
            this->platformClonedNeedsRebuild = false;

            if (false == this->platformSegments.empty())
            {
                // Re-anchor the copied path onto the CLONE's node before sweeping it.
                //
                // Control points are stored in absolute platform space, not relative to the
                // object - the mesh only becomes local by subtracting platformOrigin. So a
                // clone that is dropped somewhere else would render correctly (node transform
                // moves the finished mesh) but would be UNEDITABLE: the moment the user
                // extends it, the new point comes from a mouse ray in the clone's world
                // position while every existing point still describes the source's, and the
                // platform jumps across the level.
                //
                // Shifting the points AND the origin by the same delta leaves every local
                // vertex identical - the mesh looks exactly like the source's - while putting
                // the path into the clone's own coordinate space, where further editing
                // behaves like a freshly drawn platform.
                const Ogre::Vector3 sourceNodePosition = this->platformFrame * this->platformOrigin;
                const Ogre::Vector3 delta = this->platformPlaneAnchor - sourceNodePosition;

                if (false == delta.positionEquals(Ogre::Vector3::ZERO, 0.0001f))
                {
                    for (PlatformSegment& seg : this->platformSegments)
                    {
                        for (PlatformControlPoint& cp : seg.controlPoints)
                        {
                            // Only x and z live in position - the height is carried by
                            // rawHeight/smoothedHeight and position.y is always 0 in this
                            // component (see the local point build in rebuildMesh). The
                            // vertical part of the delta therefore goes to the two height
                            // fields, NOT to position.y.
                            cp.position.x += delta.x;
                            cp.position.z += delta.z;
                            cp.rawHeight += delta.y;
                            cp.smoothedHeight += delta.y;
                            cp.renderZ = cp.position.z;
                        }
                    }

                    this->platformOrigin += delta;
                    this->cachedPlatformOrigin = this->platformOrigin;
                }

                this->rebuildMesh();

                this->regenerateGrass();
                this->regenerateTrees();

                this->updateContinuationPoint();

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[ProceduralPlatformComponent] Rebuilt cloned platform with " + Ogre::StringConverter::toString(this->platformSegments.size()) + " segments for game object: " + this->gameObjectPtr->getName());
            }
        }

        return true;
    }

    void ProceduralPlatformComponent::handleSceneParsed(NOWA::EventDataPtr eventData)
    {
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformComponent::handleSceneParsed), EventDataSceneParsed::getStaticEventType());

        // The path itself was already decoded in init(), straight out of the scene XML's
        // "Path Data" property. The one exception is a scene saved by an older build, which
        // has no such property - there the path is imported from the legacy side car file
        // once, here, because this needs Core's current project path and scene name to be
        // settled, which they are by the time the scene is parsed.
        if (true == this->legacyPathDataMigrationPending)
        {
            this->legacyPathDataMigrationPending = false;

            if (true == this->platformSegments.empty())
            {
                this->loadLegacyPlatformDataFile();
            }
        }

        // What is left to do is the part that needs a live scene: sweep the path into geometry.
        if (true == this->platformSegments.empty())
        {
            return;
        }

        // ALWAYS a full rebuild, never a cache restore.
        //
        // The old .platformdata file also carried the finished vertex and index buffers, and
        // loading those straight into createPlatformMeshInternal skipped the sweep entirely.
        // That was a genuine load-time saving, but it cost a class of bug that is not worth
        // it: grass and tree placement frames are produced BY the sweep (rebuildMesh ->
        // generatePlatformBox -> collectSurfaceFrames), because a blade needs the surface
        // point plus the mitered surface normal. Restoring from cache left surfaceFrames
        // empty, so all foliage silently vanished on the first save/load round trip while the
        // attributes themselves still read true - which made it look like a lost setting
        // rather than lost geometry.
        //
        // Rebuilding unconditionally also means the geometry can never be stale with respect
        // to the attributes: change Platform Height in a text editor, reload, and the mesh
        // follows instead of restoring an old cached shape.
        // Keep Ground: every game object of the scene exists now, also the boundary.
        if (true == this->keepGround->getBool())
        {
            this->updateKeepGroundY();
        }
        this->rebuildMesh();

        this->regenerateGrass();
        this->regenerateTrees();

        this->updateContinuationPoint();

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

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Successfully rebuilt platform from scene path data with " + Ogre::StringConverter::toString(this->platformSegments.size()) + " segments");
    }

    bool ProceduralPlatformComponent::connect(void)
    {
        // Streaming (Stream Distance) starts with the next update; the first step unloads what is far away.
        this->streamingActive = true;
        this->streamTimer = 0.0f;

        if (this->segOverlayNode)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this]()
            {
                if (this->segOverlayNode)
                {
                    this->segOverlayNode->setVisible(false);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "ProceduralPlatformComponent::connect::hideSegOverlay");
        }

        return true;
    }

    bool ProceduralPlatformComponent::disconnect(void)
    {
        this->destroyPreviewMesh();
        this->buildState = BuildState::IDLE;

        // Simulation stopped in the editor: streaming is over, show all grass and trees again for building.
        const bool wasStreaming = this->isStreaming();
        this->streamingActive = false;
        if (true == wasStreaming && false == this->isStreaming() && false == this->surfaceFrames.empty())
        {
            this->regenerateGrass();
            this->regenerateTrees();
        }

        return true;
    }

    bool ProceduralPlatformComponent::onCloned(void)
    {
        return true;
    }

    void ProceduralPlatformComponent::onAddComponent(void)
    {
        // Claiming form: a freshly added platform component takes editing on its GameObject.
        boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(EditorManager::EDITOR_MESH_MODIFY_MODE, this->gameObjectPtr->getId(), ProceduralPlatformComponent::getStaticClassName()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);

        // Causes correct platform selection, if new platform game object is added so that
        // platforms can be merged together
        boost::shared_ptr<NOWA::EventDataGameObjectSelected> eventDataGameObjectSelected(new NOWA::EventDataGameObjectSelected(this->gameObjectPtr->getId(), true, false));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGameObjectSelected);

        this->isSelected = true;
        this->addInputListener();
    }

    void ProceduralPlatformComponent::onRemoveComponent(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Destructor platform component for game object: " + this->gameObjectPtr->getName());

        this->pendingMergeOtherPlatform = nullptr;
        this->physicsArtifactComponent = nullptr;

        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformComponent::handleMeshModifyMode), NOWA::EventDataEditorMode::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformComponent::handleGameObjectSelected), NOWA::EventDataGameObjectSelected::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformComponent::handleComponentManuallyDeleted), EventDataDeleteComponent::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformComponent::handleSceneParsed), EventDataSceneParsed::getStaticEventType());

        if (nullptr != this->otherPlatformQuery)
        {
            this->gameObjectPtr->getSceneManager()->destroyQuery(this->otherPlatformQuery);
            this->otherPlatformQuery = nullptr;
        }

        InputDeviceCore::getSingletonPtr()->removeKeyListener(ProceduralPlatformComponent::getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()));
        InputDeviceCore::getSingletonPtr()->removeMouseListener(ProceduralPlatformComponent::getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()));

        // Grass first: its nodes are CHILDREN of the GameObject's own scene node, so they
        // have to be detached and destroyed before anything upstream tears that node down.
        // Routed through regenerateGrass with Use Grass irrelevant would recreate them, so
        // the destroy is enqueued directly.
        {
            GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->destroyGrassItems();
                this->destroyTreeItems();
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformComponent::onRemoveComponent::destroyGrassAndTrees");
        }
        this->surfaceFrames.clear();
        this->grassCellFrames.clear();
        this->treePlacements.clear();
        this->cellBounds.clear();
        this->grassLoadedKeys.clear();
        this->treeLoadedKeys.clear();

        this->destroyPlatformMesh();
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

    void ProceduralPlatformComponent::onOtherComponentRemoved(unsigned int index)
    {
        if (nullptr != this->physicsArtifactComponent && index == this->physicsArtifactComponent->getIndex())
        {
            this->physicsArtifactComponent = nullptr;
        }
    }

    void ProceduralPlatformComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // Only called while connected (game / simulation), so this is where the grass and tree streaming runs.
        this->updateStreaming(dt);
    }

    void ProceduralPlatformComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (ProceduralPlatformComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (ProceduralPlatformComponent::AttrPlatformDepth() == attribute->getName())
        {
            this->setPlatformDepth(attribute->getReal());
        }
        else if (ProceduralPlatformComponent::AttrPlatformHeight() == attribute->getName())
        {
            this->setPlatformHeight(attribute->getReal());
        }
        else if (ProceduralPlatformComponent::AttrKeepGround() == attribute->getName())
        {
            this->setKeepGround(attribute->getBool());
        }
        else if (ProceduralPlatformComponent::AttrPlatformStyle() == attribute->getName())
        {
            this->setPlatformStyle(attribute->getListSelectedValue());
        }
        else if (ProceduralPlatformComponent::AttrSnapToGrid() == attribute->getName())
        {
            this->setSnapToGrid(attribute->getBool());
        }
        else if (ProceduralPlatformComponent::AttrGridSize() == attribute->getName())
        {
            this->setGridSize(attribute->getReal());
        }
        else if (ProceduralPlatformComponent::AttrUseGrass() == attribute->getName())
        {
            this->setUseGrass(attribute->getBool());
        }
        else if (ProceduralPlatformComponent::AttrGrassMaterialName() == attribute->getName())
        {
            this->setGrassMaterialName(attribute->getString());
        }
        else if (ProceduralPlatformComponent::AttrGrassDensity() == attribute->getName())
        {
            this->setGrassDensity(attribute->getReal());
        }
        else if (ProceduralPlatformComponent::AttrGrassBladeWidth() == attribute->getName())
        {
            this->setGrassBladeWidth(attribute->getReal());
        }
        else if (ProceduralPlatformComponent::AttrGrassBladeHeight() == attribute->getName())
        {
            this->setGrassBladeHeight(attribute->getReal());
        }
        else if (ProceduralPlatformComponent::AttrUseTrees() == attribute->getName())
        {
            this->setUseTrees(attribute->getBool());
        }
        else if (ProceduralPlatformComponent::AttrTreeMeshName() == attribute->getName())
        {
            this->setTreeMeshName(attribute->getString());
        }
        else if (ProceduralPlatformComponent::AttrTreeSpacing() == attribute->getName())
        {
            this->setTreeSpacing(attribute->getReal());
        }
        else if (ProceduralPlatformComponent::AttrTreeZStart() == attribute->getName())
        {
            this->setTreeZStart(attribute->getReal());
        }
        else if (ProceduralPlatformComponent::AttrTreeScale() == attribute->getName())
        {
            this->setTreeScale(attribute->getReal());
        }
        else if (ProceduralPlatformComponent::AttrTreeBranchClusterCount() == attribute->getName())
        {
            this->setTreeBranchClusterCount(attribute->getInt());
        }
        else if (ProceduralPlatformComponent::AttrTreeScaleVariation() == attribute->getName())
        {
            this->setTreeScaleVariation(attribute->getReal());
        }
        else if (ProceduralPlatformComponent::AttrStreamDistance() == attribute->getName())
        {
            this->setStreamDistance(attribute->getReal());
        }
        else if (ProceduralPlatformComponent::AttrTreeGapsX() == attribute->getName())
        {
            this->setTreeGapsX(attribute->getString());
        }
        else if (ProceduralPlatformComponent::AttrSmoothingFactor() == attribute->getName())
        {
            this->setSmoothingFactor(attribute->getReal());
        }
        else if (ProceduralPlatformComponent::AttrCurveSubdivisions() == attribute->getName())
        {
            this->setCurveSubdivisions(attribute->getInt());
        }
        else if (ProceduralPlatformComponent::AttrSurfaceDatablock() == attribute->getName())
        {
            this->setSurfaceDatablock(attribute->getString());
        }
        else if (ProceduralPlatformComponent::AttrGroundDatablock() == attribute->getName())
        {
            this->setGroundDatablock(attribute->getString());
        }
        else if (ProceduralPlatformComponent::AttrSurfaceUVTiling() == attribute->getName())
        {
            this->setSurfaceUVTiling(attribute->getVector2());
        }
        else if (ProceduralPlatformComponent::AttrGroundUVTiling() == attribute->getName())
        {
            this->setGroundUVTiling(attribute->getVector2());
        }
        else if (ProceduralPlatformComponent::AttrEditMode() == attribute->getName())
        {
            this->setEditMode(attribute->getListSelectedValue());
        }
    }

    void ProceduralPlatformComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrActivated().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrPlatformDepth().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->platformDepth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrPlatformHeight().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->platformHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrKeepGround().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->keepGround->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrPlatformStyle().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->platformStyle->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrSnapToGrid().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->snapToGrid->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrGridSize().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->gridSize->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrSmoothingFactor().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->smoothingFactor->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrUseGrass().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useGrass->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrGrassMaterialName().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->grassMaterialName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrGrassDensity().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->grassDensity->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrGrassBladeWidth().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->grassBladeWidth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrGrassBladeHeight().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->grassBladeHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrUseTrees().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useTrees->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrTreeMeshName().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeMeshName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrTreeSpacing().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeSpacing->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrTreeZStart().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeZStart->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrTreeScale().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeScale->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrTreeBranchClusterCount().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeBranchClusterCount->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrTreeScaleVariation().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeScaleVariation->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrStreamDistance().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->streamDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrTreeGapsX().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeGapsX->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrCurveSubdivisions().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->curveSubdivisions->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrSurfaceDatablock().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfaceDatablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrGroundDatablock().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->groundDatablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrSurfaceUVTiling().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfaceUVTiling->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrGroundUVTiling().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->groundUVTiling->getVector2())));
        propertiesXML->append_node(propertyXML);

        // The path, base64 encoded, as an ordinary string property (type 7). This is what
        // used to be savePlatformDataToFile() - one "Platform_<id>.platformdata" file per
        // GameObject, which meant a level with 30 platforms scattered 30 binary files around
        // the project folder.
        //
        // allocate_string is required here rather than handing over serializePathData()'s
        // return value directly: rapidxml does not copy the strings it is given, and that
        // temporary dies at the end of this statement.
        //
        // Written unconditionally, even when the path is empty. An always-present property
        // keeps the sequence init() walks identical for every saved platform, which matters
        // because that reader stops dead on the first property whose name does not match and
        // would then silently drop everything after it.
        const Ogre::String encodedPathData = this->serializePathData();

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformComponent::AttrPathData().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", doc.allocate_string(encodedPathData.c_str())));
        propertiesXML->append_node(propertyXML);
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    bool ProceduralPlatformComponent::canStaticAddComponent(GameObject* gameObject)
    {
        return false;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Input Handling
    ///////////////////////////////////////////////////////////////////////////////////////////////

    // ------------------------------------------------------------------------
    // Convert WORLD raycast hits to PLATFORM-LOCAL right after the raycast.
    // Everything downstream (snapToGridFunc, detectSnapToOwnPlatform,
    // findNearestSegmentOnScreen, startPlatformPlacement, updatePlatformPreview,
    // confirmPlatform, loadedPlatformEndpoint) then runs uniformly in LOCAL space, exactly
    // like ProceduralRoadComponent. platformFrame is ALREADY known by the time any of this
    // runs (captured in postInit - see the comment there), so there is no first-click
    // frame-derivation step here the way ProceduralRoadComponent needs for roadFrame.
    // ------------------------------------------------------------------------
    bool ProceduralPlatformComponent::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
    {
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
                this->confirmPlatform();
                return false;
            }

            // BUGFIX: this used to raycast ONE plane - the platform's base plane - and hand
            // the resulting point to the picker for every segment alike. Once a chain is
            // ramped along the depth axis, a segment drawn at a different depth appears at a
            // different place on screen, so the ray through the pixel the user clicked
            // crosses the BASE plane somewhere else entirely. Pure parallax: the miss grows
            // with the offset and with how oblique the camera is, and it made the last
            // segments of a nudged loop simply unselectable.
            //
            // Each segment is now tested against a plane at its OWN drawn depth, so the
            // comparison happens in the plane the user is actually looking at.
            // Keep segment picking independent from the platform's depth. The overlay and
            // the hit test must describe the same small editing area.
            const Ogre::Real radius = 1.0f;
            this->selectedSegmentIndex = this->findNearestSegmentOnScreen(screenX, screenY, radius);

            this->scheduleSegmentOverlayUpdate();
            return false;
        }

        // ── OBJECT MODE ───────────────────────────────────────────────────────
        // NOTE: unlike ProceduralRoadComponent, there is no "did this click land on my own
        // already-built item" scene-raycast guard here (Object-mode positioning is pure
        // plane math, not a scene raycast, so there is no hitMovableObject to compare
        // against). Practical effect: clicking on top of an already-built platform while
        // idle in Object mode starts a new drag from that point rather than bubbling to
        // the selection system - use Segment mode (which IS selection-first) to pick an
        // existing platform instead. Flagging this as a deliberate scope trade-off, not an
        // oversight.
        Ogre::Vector3 hitPosition;
        if (this->raycastFixedPlane(screenX, screenY, hitPosition))
        {
            // Cross-network check for a DIFFERENT platform's path. On a hit, remember the
            // endpoint AND (via dynamic_cast) the concrete component - confirmPlatform()
            // will merge its segments into this platform and delete it once the current
            // segment is confirmed. Mirrors ProceduralRoadComponent's cross-network snap
            // exactly.
            Ogre::Vector3 otherPlatformSnapWorld;
            PlatformComponentBase* otherPlatform = this->findOtherPlatformNearby(hitPosition, this->snapRadius, otherPlatformSnapWorld);
            if (nullptr != otherPlatform)
            {
                hitPosition = otherPlatformSnapWorld;
                this->pendingCrossNetworkSnap = true;
                this->pendingMergeOtherPlatform = dynamic_cast<ProceduralPlatformComponent*>(otherPlatform);
            }
            else
            {
                this->pendingCrossNetworkSnap = false;
                this->pendingMergeOtherPlatform = nullptr;
            }

            hitPosition = this->platformFrame.Inverse() * hitPosition;

            if (this->snapToGrid->getBool() && nullptr == otherPlatform)
            {
                hitPosition = this->snapToGridFunc(hitPosition);
            }

            if (this->buildState == BuildState::IDLE)
            {
                if (this->isShiftPressed && this->hasLoadedPlatformEndpoint && false == this->platformSegments.empty())
                {
                    PlatformControlPoint startPoint;
                    startPoint.position = this->loadedPlatformEndpoint;
                    startPoint.position.y = 0.0f;
                    startPoint.rawHeight = this->loadedPlatformEndpointHeight;
                    startPoint.smoothedHeight = startPoint.rawHeight;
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
                    this->startPlatformPlacement(hitPosition);
                    this->hasLoadedPlatformEndpoint = false;
                }
            }
            else if (this->buildState == BuildState::DRAGGING)
            {
                this->confirmPlatform();
            }

            return false;
        }

        return false;
    }

    bool ProceduralPlatformComponent::mouseMoved(const OIS::MouseEvent& evt)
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
        if (this->raycastFixedPlane(screenX, screenY, hitPosition))
        {
            Ogre::Vector3 otherPlatformSnapWorld;
            PlatformComponentBase* otherPlatform = this->findOtherPlatformNearby(hitPosition, this->snapRadius, otherPlatformSnapWorld);
            bool snappedToOtherPlatform = false;
            if (nullptr != otherPlatform)
            {
                hitPosition = otherPlatformSnapWorld;
                snappedToOtherPlatform = true;
            }

            hitPosition = this->platformFrame.Inverse() * hitPosition;

            if (true == this->snapToGrid->getBool() && false == snappedToOtherPlatform)
            {
                hitPosition = this->snapToGridFunc(hitPosition);
            }

            Ogre::Vector3 previewPos = hitPosition;

            if (false == snappedToOtherPlatform)
            {
                // Snapping is an editor affordance, not a function of the rendered slab
                // depth. A fixed radius keeps the target predictable for every size.
                const Ogre::Real sr = 1.0f;
                this->detectSnapToOwnPlatform(hitPosition, sr);
                previewPos = this->isSnapToOwnPlatform ? this->snapToPlatformPoint : hitPosition;
                this->pendingCrossNetworkSnap = false;
                this->pendingMergeOtherPlatform = nullptr;
            }
            else
            {
                // Reuse the existing snap-indicator state for the cross-network case too -
                // no separate indicator state needed.
                this->isSnapToOwnPlatform = true;
                this->snapToPlatformPoint = hitPosition;
                previewPos = hitPosition;

                this->pendingCrossNetworkSnap = true;
                this->pendingMergeOtherPlatform = dynamic_cast<ProceduralPlatformComponent*>(otherPlatform);
            }

            this->updatePlatformPreview(previewPos);
            this->scheduleSnapIndicatorUpdate();
        }

        return true;
    }

    bool ProceduralPlatformComponent::mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
    {
        if (false == this->activated->getBool())
        {
            return true; // not handled -> bubble
        }

        if (id == OIS::MB_Right)
        {
            // Cancel current platform segment in progress
            this->cancelPlatform();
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

    bool ProceduralPlatformComponent::keyPressed(const OIS::KeyEvent& evt)
    {
        if (false == this->activated->getBool())
        {
            return true;
        }

        if (evt.key == OIS::KC_LSHIFT || evt.key == OIS::KC_RSHIFT)
        {
            this->isShiftPressed = true;
            this->isShiftKeyDown = true;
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
                const PlatformSegment& sel = this->platformSegments[this->selectedSegmentIndex];
                const PlatformControlPoint& tail = sel.controlPoints.back();

                PlatformControlPoint startPoint;
                startPoint.position = tail.position;
                startPoint.position.y = 0.0f;
                // Start the extension at the depth the tail is actually DRAWN at, not the
                // authored offset. For a chain end the two agree, but extending from a
                // segment further in means the ramp has carried the surface away from its
                // authored value, and the new segment would otherwise begin at a depth the
                // old one no longer occupies.
                startPoint.position.z = tail.renderZ;
                startPoint.renderZ = tail.renderZ;
                startPoint.rawHeight = tail.smoothedHeight;
                startPoint.smoothedHeight = tail.smoothedHeight;
                startPoint.distFromStart = 0.0f;

                this->currentSegment.controlPoints.clear();
                this->currentSegment.controlPoints.push_back(startPoint);
                this->currentSegment.isCurved = false;
                this->currentSegment.curvature = 0.0f;

                this->buildState = BuildState::DRAGGING;
                this->lastValidPosition = startPoint.position;
                this->isShiftPressed = true;         // auto-chain on confirm
                this->isExtendingFromSegment = true; // allow preview in segment mode

                return false;
            }

            // ── Depth nudge (Sonic-style crossover): U / SHIFT+U ─────────────
            // Shifts the whole selected segment along the platform's depth axis, so a loop's
            // entry and exit lanes can be made to pass in front of / behind each other
            // instead of intersecting. The offset lives in each control point's position.z,
            // which is a field that already existed and is already written and read by BOTH
            // serialisation paths (the "Path Data" scene property and the undo/redo blob) - so
            // this needed no version bump anywhere, and a path saved before the nudge existed
            // simply carries the same base-plane value in every point, which is exactly
            // "no offset".
            //
            // One press moves by a full Platform Depth. That is the smallest offset that
            // makes two crossing lanes stop overlapping at all.
            //
            // The nudge writes into the SELECTED segment's own control points, but what gets
            // rendered is a ramp between the offsets stored at the chain's two ENDS (see
            // rebuildMesh). So nudging the last segment of a loop tilts the whole loop into a
            // gentle helix, which is the intended use. The corollary is that nudging a
            // segment in the MIDDLE of a chain has no visible effect - it does not own either
            // chain end, so it does not move either end of the ramp. Documented in
            // getStaticInfoText rather than silently prevented, because "select an end
            // segment" is the natural thing to do anyway.
            //
            // U because the two obvious candidates are taken: PageUp/PageDown collides with
            // the editor camera's own up/down, and Z is already occupied.
            //
            // Note the modifier is isShiftKeyDown, NOT isShiftPressed: despite its name the
            // latter is the auto-chain flag, initialised to true and force-set in several
            // places (the E-extend handler, confirmPlatform), so it does not track the
            // physical key and cannot decide a direction. isShiftKeyDown is touched only by
            // keyPressed and keyReleased.
            if (evt.key == OIS::KC_U && this->selectedSegmentIndex >= 0)
            {
                Ogre::Real step = this->platformDepth->getReal();
                if (true == this->isShiftKeyDown)
                {
                    step = -step;
                }

                std::vector<unsigned char> oldData = this->getPlatformData();

                PlatformSegment& sel = this->platformSegments[this->selectedSegmentIndex];
                for (PlatformControlPoint& cp : sel.controlPoints)
                {
                    cp.position.z += step;
                }

                this->rebuildMesh();
                this->regenerateGrass();
                this->regenerateTrees();
                this->scheduleSegmentOverlayUpdate();

                // Same old-data/new-data transaction deleteSelectedSegment uses, so a depth
                // nudge is a normal undo step rather than a silent edit.
                std::vector<unsigned char> newData = this->getPlatformData();

                boost::shared_ptr<EventDataCommandTransactionBegin> evtBegin(new EventDataCommandTransactionBegin("Move Platform Segment Depth"));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtBegin);

                boost::shared_ptr<EventDataPlatformModifyEnd> evtMod(new EventDataPlatformModifyEnd(oldData, newData, this->gameObjectPtr->getId()));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtMod);

                boost::shared_ptr<EventDataCommandTransactionEnd> evtEnd(new EventDataCommandTransactionEnd());
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtEnd);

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
            this->cancelPlatform();
            this->removeInputListener();
            return false;
        }

        return true;
    }

    bool ProceduralPlatformComponent::keyReleased(const OIS::KeyEvent& evt)
    {
        if (false == this->activated->getBool())
        {
            return true;
        }

        if (evt.key == OIS::KC_LSHIFT || evt.key == OIS::KC_RSHIFT)
        {
            this->isShiftPressed = false;
            this->isShiftKeyDown = false;
        }
        else if (evt.key == OIS::KC_LCONTROL || evt.key == OIS::KC_RCONTROL)
        {
            this->isCtrlPressed = false;
        }

        return false; // handled -> do not bubble
    }

    bool ProceduralPlatformComponent::executeAction(const Ogre::String& actionId, NOWA::Variant* attribute)
    {
        if ("ProceduralPlatformComponent.ConvertToMesh" == actionId)
        {
            return this->convertToMeshApply();
        }
        return true;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    bool ProceduralPlatformComponent::raycastFixedPlane(Ogre::Real screenX, Ogre::Real screenY, Ogre::Vector3& hitPosition, Ogre::Real localZOffset)
    {
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        if (nullptr == camera)
        {
            return false;
        }

        Ogre::Ray ray = camera->getCameraToViewportRay(screenX, screenY);

        // Plane through platformPlaneAnchor with normal = platformFrame * UNIT_Z. Using the
        // (normal, d) constructor confirmed by ProceduralRoadComponent's own fallback plane
        // usage (Ogre::Plane(normal, constant) where normal.dotProduct(p) == constant for
        // any point p on the plane), rather than assuming a (normal, point) overload exists.
        //
        // localZOffset slides that plane along its own normal. platformFrame is a Quaternion,
        // so planeNormal is a pure rotated UNIT_Z and therefore already unit length - adding
        // the offset straight onto the plane constant moves the plane by exactly that much,
        // no renormalising needed. Callers pass 0 for the platform's own base plane; Segment
        // mode passes a segment's drawn depth so the pick lands where the geometry LOOKS, not
        // where the base plane happens to be.
        const Ogre::Vector3 planeNormal = this->platformFrame * Ogre::Vector3::UNIT_Z;
        const Ogre::Real planeD = planeNormal.dotProduct(this->platformPlaneAnchor) + localZOffset;
        Ogre::Plane workingPlane(planeNormal, planeD);

        std::pair<bool, Ogre::Real> result = ray.intersects(workingPlane);
        if (true == result.first && result.second > 0.0f)
        {
            hitPosition = ray.getPoint(result.second);
            return true;
        }

        return false;
    }

    void ProceduralPlatformComponent::startPlatformPlacement(const Ogre::Vector3& worldPosition)
    {
        Ogre::Vector3 startPos = this->snapToGrid->getBool() ? this->snapToGridFunc(worldPosition) : worldPosition;
        // Newly drawn platforms always start on the editor's fixed depth lane.
        // Do not inherit the raycast plane's z value; doing so caused a later
        // switch to Segment mode to restore the old depth.
        startPos.z = -10.0f;

        PlatformControlPoint startPoint;
        startPoint.position = startPos;
        startPoint.position.y = 0.0f; // horizontal only, height is separate
        // Unlike ProceduralRoadComponent::getGroundHeight (a SECOND raycast, needed
        // because the first click's hit might have landed on an arbitrary obstacle rather
        // than the ground), the fixed-plane hit already IS the intended point - no second
        // raycast needed, its local Y component is directly the platform's height here.
        startPoint.rawHeight = startPos.y;
        startPoint.smoothedHeight = startPoint.rawHeight;
        startPoint.distFromStart = 0.0f;

        this->currentSegment.controlPoints.clear();
        this->currentSegment.controlPoints.push_back(startPoint);
        this->currentSegment.isCurved = false;
        this->currentSegment.curvature = 0.0f;

        if (false == this->hasPlatformOrigin)
        {
            this->platformOrigin = startPoint.position;
            this->platformOrigin.y = startPoint.rawHeight;
            this->hasPlatformOrigin = true;
        }

        this->buildState = BuildState::DRAGGING;
        this->lastValidPosition = startPoint.position;
    }

    void ProceduralPlatformComponent::updatePlatformPreview(const Ogre::Vector3& worldPosition)
    {
        if (true == this->currentSegment.controlPoints.empty())
        {
            return;
        }

        // If isSnapToOwnPlatform is already true (set by either detectSnapToOwnPlatform for
        // an own-network snap, or by mouseMoved for a cross-network snap), worldPosition IS
        // ALREADY the resolved, exact snap point - re-applying grid snapping here would
        // silently nudge it off that point again.
        Ogre::Vector3 currentPos = (this->snapToGrid->getBool() && false == this->isSnapToOwnPlatform) ? this->snapToGridFunc(worldPosition) : worldPosition;

        // Constrain to axis if ctrl is held: lock either the horizontal position or the
        // height, whichever moved less - mirrors ProceduralRoadComponent's X/Z axis
        // constraint, just on this component's two in-plane axes (horizontal, height)
        // instead of Road's two ground-plane axes (X, Z).
        if (true == this->isCtrlPressed)
        {
            Ogre::Vector3 delta = currentPos - this->currentSegment.controlPoints.front().position;
            Ogre::Real deltaHeight = std::abs(currentPos.y - this->currentSegment.controlPoints.front().rawHeight);
            if (std::abs(delta.x) > deltaHeight)
            {
                currentPos.y = this->currentSegment.controlPoints.front().rawHeight;
            }
            else
            {
                currentPos.x = this->currentSegment.controlPoints.front().position.x;
            }
        }

        // REMOVED: the Max Turn Angle drag clamp.
        //
        // It used to rotate the dragged endpoint back onto an allowed cone around the
        // previous segment's direction whenever the turn exceeded Max Turn Angle. That is
        // exactly the "strange offset once some angle is exceeded" seen while drawing a
        // loop: the preview endpoint silently stops following the mouse and swings to the
        // cone boundary instead, so each segment of the loop lands somewhere the user did
        // not point at.
        //
        // Its original justification was that a sharp reversal would self-intersect the
        // fixed-depth extrusion, so it had to be made undrawable. That is no longer true:
        // generatePlatformBox miters along the path normal now, and rebuildMesh classifies
        // each waypoint by its real turn angle - a bend is swept as one continuous run, and
        // only a near-180 degree hairpin is cut into two capped runs. The geometry copes
        // with any turn the user can draw, so nothing needs to be forbidden at drag time.

        PlatformControlPoint endPoint;
        endPoint.position = currentPos;
        endPoint.position.y = 0.0f;
        // Inherit the depth offset from the point this drag started at, rather than taking
        // the one raycastFixedPlane just returned (which is always the platform's own base
        // plane). Otherwise a segment extended from a lane that has been nudged along the
        // depth axis would silently slope back to the base plane over its own length, and
        // rebuildMesh would then see a depth step in the middle of a single segment.
        endPoint.position.z = this->currentSegment.controlPoints.front().position.z;
        endPoint.rawHeight = currentPos.y;
        endPoint.smoothedHeight = endPoint.rawHeight;
        // NOTE: mirrors ProceduralRoadComponent's own preview distFromStart exactly -
        // front().position always has y=0 (placeholder) while currentPos still carries its
        // real height at this point, so this is a slightly approximate PREVIEW distance.
        // rebuildMesh() recomputes the real accumulated distance properly once confirmed
        // (see the accumDist loop there) - this value is only ever used for the live preview
        // mesh's UVs before confirm.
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

    void ProceduralPlatformComponent::confirmPlatform(void)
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
        if (length < 0.05f && std::abs(this->currentSegment.controlPoints.front().rawHeight - this->currentSegment.controlPoints.back().rawHeight) < 0.05f)
        {
            this->cancelPlatform();
            return;
        }

        // ── Snap-to-platform: just override the endpoint position ─────────────
        const bool wasSnapping = this->isSnapToOwnPlatform;

        if (wasSnapping)
        {
            PlatformControlPoint& endCP = this->currentSegment.controlPoints.back();
            endCP.position = this->snapToPlatformPoint;
            endCP.position.y = 0.0f;
            endCP.rawHeight = this->snapToPlatformPoint.y;
            endCP.smoothedHeight = this->snapToPlatformPoint.y;

            this->isSnapToOwnPlatform = false;
            this->snapToPlatformSegmentIdx = -1;
            this->pendingCrossNetworkSnap = false;
        }

        // Closing a loop always terminates - never keep chaining
        bool shouldChain = this->isShiftPressed && !wasSnapping;

        boost::shared_ptr<NOWA::EventDataCommandTransactionBegin> eventDataUndoBegin(new NOWA::EventDataCommandTransactionBegin("Add Platform Segment"));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataUndoBegin);

        std::vector<unsigned char> oldData = this->getPlatformData();

        this->smoothHeightTransitions(this->currentSegment.controlPoints);

        PlatformControlPoint exactEndpoint = this->currentSegment.controlPoints.back();

        this->platformSegments.push_back(this->currentSegment);

        this->destroyPreviewMesh();
        if (this->previewNode)
        {
            this->previewNode->setPosition(Ogre::Vector3::ZERO);
        }

        this->rebuildMesh();
        this->regenerateGrass();
        this->regenerateTrees();

        std::vector<unsigned char> newData = this->getPlatformData();

        boost::shared_ptr<EventDataPlatformModifyEnd> eventDataPlatformModifyEnd(new EventDataPlatformModifyEnd(oldData, newData, this->gameObjectPtr->getId()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataPlatformModifyEnd);

        boost::shared_ptr<NOWA::EventDataCommandTransactionEnd> eventDataUndoEnd(new NOWA::EventDataCommandTransactionEnd());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataUndoEnd);

        this->updateContinuationPoint();

        if (shouldChain)
        {
            PlatformControlPoint startPoint;
            startPoint.position = exactEndpoint.position;
            startPoint.position.y = 0.0f;
            startPoint.rawHeight = exactEndpoint.smoothedHeight;
            startPoint.smoothedHeight = exactEndpoint.smoothedHeight;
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
            this->buildState = BuildState::IDLE;
            this->currentSegment.controlPoints.clear();
            this->isExtendingFromSegment = false;
            this->removeInputListener();
        }

        // >>> MERGE: if this confirm closed a cross-network snap, absorb the other
        // platform's segments into this one and remove its GameObject. Placed at the very
        // end, after our own segment is fully committed (pushed, meshed, undo-recorded), so
        // the merge only ever touches an already-consistent state. Mirrors
        // ProceduralRoadComponent::confirmRoad exactly.
        if (nullptr != this->pendingMergeOtherPlatform)
        {
            ProceduralPlatformComponent* otherPlatform = this->pendingMergeOtherPlatform;
            this->pendingMergeOtherPlatform = nullptr;
            this->mergeOtherPlatformIntoThis(otherPlatform);
        }
    }

    void ProceduralPlatformComponent::updateContinuationPoint(void)
    {
        if (!this->platformSegments.empty())
        {
            const PlatformSegment& lastSegment = this->platformSegments.back();
            if (!lastSegment.controlPoints.empty())
            {
                const PlatformControlPoint& lastCP = lastSegment.controlPoints.back();

                this->loadedPlatformEndpoint = lastCP.position;
                this->loadedPlatformEndpointHeight = lastCP.smoothedHeight;
                this->hasLoadedPlatformEndpoint = true;
            }
        }
        else
        {
            this->hasLoadedPlatformEndpoint = false;
        }
    }

    void ProceduralPlatformComponent::cancelPlatform(void)
    {
        this->destroyPreviewMesh();
        this->buildState = BuildState::IDLE;
        this->currentSegment.controlPoints.clear();

        // Reset modifier key flags when canceling
        this->isShiftPressed = false;
        this->isCtrlPressed = false;
    }

    void ProceduralPlatformComponent::removeLastSegment(void)
    {
        if (true == this->platformSegments.empty())
        {
            return;
        }

        std::vector<unsigned char> oldData = this->getPlatformData();

        this->platformSegments.pop_back();

        if (true == this->platformSegments.empty())
        {
            this->destroyPlatformMesh();
            this->hasPlatformOrigin = false;
            this->hasLoadedPlatformEndpoint = false;
        }
        else
        {
            this->rebuildMesh();
            this->updateContinuationPoint();
        }
        this->regenerateGrass();
        this->regenerateTrees();

        std::vector<unsigned char> newData = this->getPlatformData();

        boost::shared_ptr<EventDataPlatformModifyEnd> eventDataPlatformModifyEnd(new EventDataPlatformModifyEnd(oldData, newData, this->gameObjectPtr->getId()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataPlatformModifyEnd);
    }

    void ProceduralPlatformComponent::clearAllSegments(void)
    {
        if (true == this->platformSegments.empty())
        {
            return;
        }

        std::vector<unsigned char> oldData = this->getPlatformData();

        this->platformSegments.clear();
        this->destroyPlatformMesh();
        this->hasPlatformOrigin = false;
        this->hasLoadedPlatformEndpoint = false;
        this->bBatchMode = false;
        this->originPositionSet = false;

        if (false == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            std::vector<unsigned char> newData; // Empty = cleared platform

            boost::shared_ptr<EventDataPlatformModifyEnd> eventDataPlatformModifyEnd(new EventDataPlatformModifyEnd(oldData, newData, this->gameObjectPtr->getId()));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataPlatformModifyEnd);
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Mesh Generation
    ///////////////////////////////////////////////////////////////////////////////////////////////

    namespace
    {
        // Per-run depth override for generatePlatformBox. Not a class member - deliberately
        // file-local so no header change is needed. rebuildMesh sets this to a slightly
        // smaller-than-platformDepth value for every monotonic run after the first one at a
        // direction-reversal split (see the loop below), then resets it to the -1 sentinel
        // (meaning "use this->platformDepth as normal") right after that one generatePlatformSegment
        // call, so every other call to generatePlatformBox anywhere else is completely
        // unaffected. See the comment at its use site in rebuildMesh for why: however
        // precisely the split point is located, two runs meeting at an exact corner still
        // produce end caps that sit in the exact same plane there and can z-fight/overlap by
        // even a fraction of a millimetre of leftover geometry on either side. A tiny,
        // deliberate depth taper on the later run means its whole cross-section (and end cap)
        // is nested strictly inside the earlier run's at that shared corner instead of being
        // coincident with it, so there is no plane left to fight over.
        thread_local Ogre::Real g_platformRunDepthOverride = -1.0f;

        // True only while rebuildMesh is sweeping the REAL platform. generatePlatformBox is
        // also the preview mesh's generator (updatePreviewMesh -> generateStraightPlatform),
        // and a preview segment must not contribute grass: its frames would be appended to
        // whatever the last rebuild left behind, so the drag preview would sprout grass and
        // every mouse-move would add more of it. Same file-local mechanism, and for the same
        // reason, as g_platformRunDepthOverride above.
        thread_local bool g_platformCollectSurfaceFrames = false;

        // Keep Ground (see ProceduralPlatformComponent::setKeepGround): set by rebuildMesh and updatePreviewMesh before they sweep,
        // in the local space of the points that generatePlatformBox gets (the real mesh has its origin at platformOrigin, the preview
        // at the start point of the dragged segment). Same file-local mechanism as the two above.
        thread_local bool g_platformKeepGround = false;
        thread_local Ogre::Real g_platformGroundLocalY = 0.0f;

        // Platform paths live in exactly TWO axes: horizontal (x) and height - unlike
        // ProceduralRoadComponent, where XZ (ground plane) is one independent quantity and Y
        // (terrain height) is a SEPARATE, independently-raycast quantity that Road
        // deliberately excludes from its own arc-length/distance math (position.y is always
        // zeroed before any position.distance() call there). For platform, height is NOT
        // independent - it is exactly as much a part of the path as the horizontal axis (a
        // steep ramp, or a near-vertical ladder-like chain, has real path LENGTH coming
        // almost entirely from height), so every arc-length/gradient calculation in this file
        // combines x AND height together via this helper, rather than reusing
        // Ogre::Vector3::distance() the way the reference does (which would silently drop the
        // height term here, since position.y/z stay at 0 as placeholders - see
        // PlatformControlPoint's comment in the header).
        inline Ogre::Real pathDistance2D(Ogre::Real x0, Ogre::Real h0, Ogre::Real x1, Ogre::Real h1)
        {
            const Ogre::Real dx = x1 - x0;
            const Ogre::Real dh = h1 - h0;
            return std::sqrt(dx * dx + dh * dh);
        }
    }

    void ProceduralPlatformComponent::rebuildMesh(void)
    {
        if (true == this->isCloning)
        {
            return;
        }

        this->surfaceVertices.clear();
        this->surfaceIndices.clear();
        this->currentSurfaceVertexIndex = 0;

        this->groundVertices.clear();
        this->groundIndices.clear();
        this->currentGroundVertexIndex = 0;

        // Refilled by generatePlatformBox -> collectSurfaceFrames as the sweep runs. Turning
        // them into Items is a separate, much more expensive step that regenerateGrass does
        // on its own schedule - see the comment there.
        this->surfaceFrames.clear();

        if (this->platformSegments.empty())
        {
            return;
        }

        // Armed AFTER the early return above, not before it: leaving the flag set on a
        // bail-out would mean the next drag preview - which runs through the same
        // generatePlatformBox - quietly started contributing grass frames.
        g_platformCollectSurfaceFrames = true;

        // Default every point's DRAWN depth to its authored one before any chain is walked.
        // The per-chain ramp below overwrites this for everything it reaches; the default is
        // what guarantees renderZ is never left at a meaningless 0 for a segment the ramp
        // does not reach, or for one that has only just been created. That matters because
        // Segment-mode picking derives its plane offset from renderZ, and a stale 0 there
        // pushes the pick plane off by the whole plane constant - which makes the segment
        // unselectable rather than merely slightly off.
        for (PlatformSegment& seg : this->platformSegments)
        {
            for (PlatformControlPoint& cp : seg.controlPoints)
            {
                cp.renderZ = cp.position.z;
            }
        }

        Ogre::Vector3 originToUse = this->platformOrigin;

        // Keep Ground: the level's bottom border in the local space of the points below (frame space, relative to the origin).
        g_platformKeepGround = false;
        if (true == this->keepGround->getBool())
        {
            if (false == this->hasKeepGroundY)
            {
                this->updateKeepGroundY();
            }
            if (true == this->hasKeepGroundY)
            {
                g_platformKeepGround = true;
                g_platformGroundLocalY = (this->platformFrame.Inverse() * Ogre::Vector3(0.0f, this->keepGroundWorldY, 0.0f)).y - originToUse.y;
            }
        }

        struct QKey
        {
            int ix, ih;
            bool operator<(const QKey& o) const
            {
                return ix < o.ix || (ix == o.ix && ih < o.ih);
            }
        };
        auto quantise = [](float v) -> int
        {
            return static_cast<int>(std::round(v * 10.0f));
        };

        // ── Junction detection ─────────────────────────────────────────────────
        std::map<QKey, std::vector<size_t>> endpointMap;
        for (size_t si = 0; si < this->platformSegments.size(); ++si)
        {
            const PlatformSegment& seg = this->platformSegments[si];
            if (seg.controlPoints.size() < 2)
            {
                continue;
            }
            for (const PlatformControlPoint* cp : {&seg.controlPoints.front(), &seg.controlPoints.back()})
            {
                QKey k{quantise(cp->position.x), quantise(cp->rawHeight)};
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
                for (const auto& cp : this->platformSegments[si2].controlPoints)
                {
                    if (quantise(cp.position.x) == key.ix && quantise(cp.rawHeight) == key.ih)
                    {
                        jp.worldPos = Ogre::Vector3(cp.position.x, cp.smoothedHeight, 0.0f);
                        found = true;
                        break;
                    }
                }
            }

            jp.segIndices.assign(distinct.begin(), distinct.end());

            for (size_t si2 : distinct)
            {
                const PlatformSegment& seg2 = this->platformSegments[si2];
                bool isStart = (quantise(seg2.controlPoints.front().position.x) == key.ix && quantise(seg2.controlPoints.front().rawHeight) == key.ih);
                const PlatformControlPoint& otherCp = isStart ? seg2.controlPoints.back() : seg2.controlPoints.front();
                Ogre::Vector3 dir(otherCp.position.x - jp.worldPos.x, otherCp.smoothedHeight - jp.worldPos.y, 0.0f);
                if (dir.squaredLength() > 1e-6f)
                {
                    dir.normalise();
                }
                // Kept purely so the [JUNCTION-DEBUG] log can report which way each arm
                // leaves the junction. The angle-driven armTrimDists that used to be
                // computed here are gone with the trimming itself - arms are no longer cut
                // back at a junction at all (see generateJunctionPatch).
                jp.armDirs.push_back(dir);
            }

            junctions.push_back(jp);
        }

        std::map<QKey, size_t> junctionByKey;
        for (size_t ji = 0; ji < junctions.size(); ++ji)
        {
            QKey k{quantise(junctions[ji].worldPos.x), quantise(junctions[ji].worldPos.y)};
            junctionByKey[k] = ji;
        }

        // Records the trimmed-boundary point for one arm, as (x, height, 0) - one point per
        // arm, unlike ProceduralRoadComponent's two (left/right width-offset corners) per
        // arm - see the header comment on JunctionPoint::patchCorners for why. depthAtArm is
        // whatever depth THIS arm's own connecting geometry actually uses there (see
        // JunctionPoint::armDepths) - lets the junction fan match each arm's real footprint
        // instead of assuming one uniform depth for the whole fan.
        auto storePatchCorner = [&](size_t ji, Ogre::Real x, Ogre::Real height, Ogre::Real depthAtArm)
        {
            junctions[ji].patchCorners.push_back(Ogre::Vector3(x, height, 0.0f));
            junctions[ji].armDepths.push_back(depthAtArm);
        };

        // ── Chain building (undirected graph walk, handles 2-way snap joins) ────
        // NOTE: unlike ProceduralRoadComponent, closed-loop chains are not supported here
        // (see the class doc comment and header) - no closedLoop tracking needed.
        std::map<QKey, std::vector<std::pair<size_t, bool>>> pointSegs; // bool = touches via FRONT
        for (size_t si = 0; si < this->platformSegments.size(); ++si)
        {
            const PlatformSegment& seg = this->platformSegments[si];
            if (seg.controlPoints.size() < 2)
            {
                continue;
            }
            QKey kf{quantise(seg.controlPoints.front().position.x), quantise(seg.controlPoints.front().rawHeight)};
            QKey kb{quantise(seg.controlPoints.back().position.x), quantise(seg.controlPoints.back().rawHeight)};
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

        std::vector<bool> processed(this->platformSegments.size(), false);

        // Per-junction arm counter, used to nest each arm's depth slightly (see the
        // g_platformRunDepthOverride assignment further down). The first arm registered at a
        // junction keeps the full platform depth, every following one is inset by 1 cm, so no
        // two arms of the same junction share the z = +/- depth/2 planes their front and back
        // faces live on. Without this, two arms whose footprints overlap in XY - which is now
        // the normal case, since arms are no longer trimmed back - would z-fight on exactly
        // those two planes.
        std::map<size_t, int> junctionArmCounter;

        for (size_t i = 0; i < this->platformSegments.size(); ++i)
        {
            if (processed[i])
            {
                continue;
            }

            std::vector<std::pair<size_t, bool>> chainIndices;
            chainIndices.push_back({i, false});
            processed[i] = true;

            // ── Extend forward from the chain's tail ───────────────────────────
            {
                bool extending = true;
                while (extending)
                {
                    extending = false;

                    const PlatformSegment& tailSeg = this->platformSegments[chainIndices.back().first];
                    const bool tailReversed = chainIndices.back().second;
                    const PlatformControlPoint& tailCp = tailReversed ? tailSeg.controlPoints.front() : tailSeg.controlPoints.back();
                    QKey tailKey{quantise(tailCp.position.x), quantise(tailCp.rawHeight)};

                    if (distinctCountAt(tailKey) >= 3)
                    {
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
            {
                bool extending = true;
                while (extending)
                {
                    extending = false;

                    const PlatformSegment& headSeg = this->platformSegments[chainIndices.front().first];
                    const bool headReversed = chainIndices.front().second;
                    const PlatformControlPoint& headCp = headReversed ? headSeg.controlPoints.back() : headSeg.controlPoints.front();
                    QKey headKey{quantise(headCp.position.x), quantise(headCp.rawHeight)};

                    if (distinctCountAt(headKey) >= 3)
                    {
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

            // ── Collect waypoints (respecting per-segment reversal) ────────────
            // waypointOwners records where each collected waypoint CAME FROM, as (segment
            // index, control point index). It exists so the depth ramp computed below can be
            // written back onto the real control points as renderZ - see there for why the
            // overlay and the picking need that.
            std::vector<PlatformControlPoint> chainWaypoints;
            std::vector<std::pair<size_t, size_t>> waypointOwners;

            for (size_t ci = 0; ci < chainIndices.size(); ++ci)
            {
                const PlatformSegment& seg = this->platformSegments[chainIndices[ci].first];
                const bool reversed = chainIndices[ci].second;

                if (false == reversed)
                {
                    for (size_t pi = 0; pi < seg.controlPoints.size(); ++pi)
                    {
                        const PlatformControlPoint& cp = seg.controlPoints[pi];
                        if (false == chainWaypoints.empty() && pathDistance2D(chainWaypoints.back().position.x, chainWaypoints.back().rawHeight, cp.position.x, cp.rawHeight) < 0.01f)
                        {
                            continue;
                        }
                        chainWaypoints.push_back(cp);
                        waypointOwners.push_back({chainIndices[ci].first, pi});
                    }
                }
                else
                {
                    for (size_t pi = seg.controlPoints.size(); pi-- > 0;)
                    {
                        const PlatformControlPoint& cp = seg.controlPoints[pi];
                        if (false == chainWaypoints.empty() && pathDistance2D(chainWaypoints.back().position.x, chainWaypoints.back().rawHeight, cp.position.x, cp.rawHeight) < 0.01f)
                        {
                            continue;
                        }
                        chainWaypoints.push_back(cp);
                        waypointOwners.push_back({chainIndices[ci].first, pi});
                    }
                }
            }

            if (chainWaypoints.size() < 2)
            {
                continue;
            }

            // ── Publish the depth ramp back onto the real control points ─────────
            // BUGFIX: position.z is the AUTHORED offset (what U / SHIFT+U writes, what gets
            // serialized), but what actually gets DRAWN is the ramp between the chain's two
            // ends. Anything that has to agree with the drawn geometry therefore cannot read
            // position.z - and the segment overlay and the Segment-mode picking both did.
            //
            // Symptoms: the overlay lines stayed on the authored offsets while the mesh
            // ramped away from them, and clicking a segment missed, because the pick raycasts
            // a plane at a single depth while the geometry the user is aiming at is drawn at
            // a different one - pure parallax, so the miss grows with the offset and with how
            // oblique the camera is.
            //
            // renderZ is derived, never serialized, and recomputed on every rebuild. It is
            // ramped by the waypoint polyline's arc length while the mesh is ramped by the
            // dense path's - the two differ by the usual chord-versus-curve amount, a couple
            // of percent of chain length, which on a one-depth ramp is a centimetre or two.
            // Far below the pick radius and invisible in an overlay line.
            {
                const Ogre::Real startZ = chainWaypoints.front().position.z;
                const Ogre::Real endZ = chainWaypoints.back().position.z;

                std::vector<Ogre::Real> waypointDist(chainWaypoints.size(), 0.0f);
                Ogre::Real waypointTotal = 0.0f;
                for (size_t wi = 1; wi < chainWaypoints.size(); ++wi)
                {
                    waypointTotal += pathDistance2D(chainWaypoints[wi - 1].position.x, chainWaypoints[wi - 1].rawHeight, chainWaypoints[wi].position.x, chainWaypoints[wi].rawHeight);
                    waypointDist[wi] = waypointTotal;
                }

                for (size_t wi = 0; wi < chainWaypoints.size(); ++wi)
                {
                    Ogre::Real rampedZ = startZ;
                    if (waypointTotal > 1e-4f)
                    {
                        rampedZ = startZ + (endZ - startZ) * (waypointDist[wi] / waypointTotal);
                    }

                    chainWaypoints[wi].renderZ = rampedZ;
                    this->platformSegments[waypointOwners[wi].first].controlPoints[waypointOwners[wi].second].renderZ = rampedZ;
                }

                // A shared joint waypoint is collected once, so the duplicate copy on the
                // neighbouring segment never got written above. Give it the same value, or
                // that one point would still report the authored offset.
                for (size_t ci = 0; ci < chainIndices.size(); ++ci)
                {
                    PlatformSegment& seg = this->platformSegments[chainIndices[ci].first];
                    for (PlatformControlPoint& cp : seg.controlPoints)
                    {
                        bool wasWritten = false;
                        for (size_t wi = 0; wi < chainWaypoints.size(); ++wi)
                        {
                            if (waypointOwners[wi].first == chainIndices[ci].first)
                            {
                                if (pathDistance2D(chainWaypoints[wi].position.x, chainWaypoints[wi].rawHeight, cp.position.x, cp.rawHeight) < 0.01f)
                                {
                                    cp.renderZ = chainWaypoints[wi].renderZ;
                                    wasWritten = true;
                                    break;
                                }
                            }
                        }
                        if (false == wasWritten)
                        {
                            // Not part of this chain's collected waypoints at all (only
                            // possible for a point deduplicated against a NEIGHBOURING
                            // segment); fall back to the nearest collected waypoint's value.
                            Ogre::Real bestDist = std::numeric_limits<Ogre::Real>::max();
                            for (size_t wi = 0; wi < chainWaypoints.size(); ++wi)
                            {
                                const Ogre::Real d = pathDistance2D(chainWaypoints[wi].position.x, chainWaypoints[wi].rawHeight, cp.position.x, cp.rawHeight);
                                if (d < bestDist)
                                {
                                    bestDist = d;
                                    cp.renderZ = chainWaypoints[wi].renderZ;
                                }
                            }
                        }
                    }
                }
            }

            // ── Classify every interior waypoint by its TURN ANGLE ───────────────
            // REPLACES the old X-sign-flip reversal detection. That test was the last
            // leftover of the road model, where the path is a height function over a 1D
            // horizontal axis: "the path reversed" was taken to mean "dx changed sign".
            // Now that generatePlatformBox extrudes along the path normal (see the miter
            // rework there), the path is genuinely 2D and dx tells us nothing useful - a
            // vertical wall has dx = 0 throughout, so noise decided whether it counted as a
            // reversal, and a real 90 degree corner between a vertical and a horizontal leg
            // registered as no turn at all.
            //
            // The angle between the incoming and outgoing tangent is the correct measure,
            // and it splits into three cases:
            //   SMOOTH  (turn <  cornerTurnThresholdDeg) - Catmull-Rom curves through it.
            //   CORNER  (turn >= cornerTurnThresholdDeg) - kept as an exact vertex. The
            //           curve is cut here so it does not round the corner off, but the path
            //           stays CONTINUOUS: the mitered extrusion joins the two legs by
            //           itself, which is exactly what an L-shaped wall-into-ceiling needs.
            //   REVERSAL(turn >= reversalTurnThresholdDeg) - a genuine hairpin. The miter
            //           cannot resolve a near-180 degree fold, so the chain is cut into two
            //           separately meshed runs here, each with its own end cap and a 1 cm
            //           depth nesting offset (unchanged from before).
            //
            // TUNING: cornerTurnThresholdDeg decides what still counts as "a curve the user
            // drew" versus "a corner the user drew". It has to sit above the per-waypoint
            // turn of a deliberately smooth arc (a hand-placed loop turns roughly 30-45
            // degrees per waypoint) and below a structural corner (90 degrees). 60 is the
            // midpoint of that gap.
            const Ogre::Real cornerTurnThresholdDeg = 60.0f;
            const Ogre::Real reversalTurnThresholdDeg = 160.0f;

            std::vector<size_t> cornerWaypoints;   // indices into chainWaypoints - curve is cut, path stays continuous
            std::vector<size_t> reversalWaypoints; // indices into chainWaypoints - mesh is cut into separate runs

            // ── Depth offset (Sonic crossover) ───────────────────────────────────
            // position.z carries each control point's depth offset, set by Segment mode's
            // U / SHIFT+U nudge. The rendered offset is NOT read per waypoint: it is ramped
            // linearly, by arc length, from the offset stored at the chain's FIRST waypoint to
            // the one at its LAST, and applied to the finished path further down.
            //
            // This replaces the first attempt, which treated a change in the offset as a hard
            // step: the chain got cut into two separately meshed runs there, each swept at its
            // own depth. It worked, and it looked wrong - the whole point of a Sonic loop is
            // that the track drifts smoothly across in depth over the entire loop, so the
            // entry and exit lanes miss each other while the surface stays continuous the
            // whole way round. A step in the middle of a loop is a hole to fall through.
            //
            // Ramping instead of stepping also means no extra mesh cuts, no extra end caps,
            // and no special cases anywhere in the sweep - just a per-point Z that
            // generatePlatformBox now reads directly (see zFrontAt/zBackAt there).
            for (size_t wi = 1; wi + 1 < chainWaypoints.size(); ++wi)
            {
                Ogre::Vector2 tangentIn(chainWaypoints[wi].position.x - chainWaypoints[wi - 1].position.x, chainWaypoints[wi].smoothedHeight - chainWaypoints[wi - 1].smoothedHeight);
                Ogre::Vector2 tangentOut(chainWaypoints[wi + 1].position.x - chainWaypoints[wi].position.x, chainWaypoints[wi + 1].smoothedHeight - chainWaypoints[wi].smoothedHeight);

                if (tangentIn.squaredLength() < 1e-8f || tangentOut.squaredLength() < 1e-8f)
                {
                    continue;
                }

                tangentIn.normalise();
                tangentOut.normalise();

                const Ogre::Real cosTurn = Ogre::Math::Clamp(tangentIn.dotProduct(tangentOut), -1.0f, 1.0f);
                const Ogre::Real turnDeg = Ogre::Math::RadiansToDegrees(std::acos(cosTurn));

                if (turnDeg >= reversalTurnThresholdDeg)
                {
                    reversalWaypoints.push_back(wi);
                    cornerWaypoints.push_back(wi);
                }
                else if (turnDeg >= cornerTurnThresholdDeg)
                {
                    cornerWaypoints.push_back(wi);
                }
            }

            // ── Build final path, one smooth group at a time ─────────────────────
            // A "group" is a maximal stretch of waypoints containing no corner in its
            // interior. Curving, uniform resampling and height smoothing all run PER GROUP,
            // so a corner waypoint is always the first or last point of its group - and all
            // three of those steps leave first and last points exactly where they are. That
            // is what keeps an authored corner sharp: previously the whole chain went
            // through one Catmull-Rom pass, which threaded a smooth curve through the corner
            // and turned a vertical-plus-horizontal L into a single banana-shaped bend.
            //
            // The groups are concatenated into ONE finalPath (the shared corner point is not
            // duplicated), so the result is still a single continuous path. Only a REVERSAL
            // additionally cuts the mesh, and its index in finalPath is recorded directly
            // here - which replaces the old two-pass "find the authored corner's nearest
            // dense sample, then refine to the true local X extremum" search entirely. That
            // search existed only because the split points were expressed as world X values;
            // knowing the index at construction time is both exact and far simpler.
            std::vector<PlatformControlPoint> finalPath;
            std::vector<size_t> meshCutPathIndices;

            {
                // cornerWaypoints is filled by two independent passes (depth steps, then turn
                // angles), so it arrives unsorted and can contain the same index twice when a
                // waypoint is both. groupBounds must be strictly increasing for the group loop
                // below to work at all, so it is built by walking the waypoints in order and
                // asking whether each one is a corner - which also makes it duplicate-free by
                // construction. Chains have waypoint counts in the tens, not the dense path's
                // thousands, so the nested scan is not worth optimising away.
                std::vector<size_t> groupBounds;
                groupBounds.push_back(0);
                for (size_t wi = 1; wi + 1 < chainWaypoints.size(); ++wi)
                {
                    for (size_t ci : cornerWaypoints)
                    {
                        if (ci == wi)
                        {
                            groupBounds.push_back(wi);
                            break;
                        }
                    }
                }
                groupBounds.push_back(chainWaypoints.size() - 1);

                const int subdivisions = this->curveSubdivisions->getInt();

                for (size_t gi = 0; gi + 1 < groupBounds.size(); ++gi)
                {
                    const size_t lo = groupBounds[gi];
                    const size_t hi = groupBounds[gi + 1];
                    if (hi <= lo)
                    {
                        continue;
                    }

                    std::vector<PlatformControlPoint> groupWaypoints(chainWaypoints.begin() + lo, chainWaypoints.begin() + hi + 1);

                    std::vector<PlatformControlPoint> groupPath;
                    if (groupWaypoints.size() >= 3)
                    {
                        std::vector<PlatformControlPoint> densePath;
                        densePath.reserve((groupWaypoints.size() - 1) * static_cast<size_t>(subdivisions) + 1);

                        for (size_t pi = 0; pi + 1 < groupWaypoints.size(); ++pi)
                        {
                            for (int j = 0; j < subdivisions; ++j)
                            {
                                Ogre::Real t = static_cast<Ogre::Real>(j) / subdivisions;
                                Ogre::Real globalT = static_cast<Ogre::Real>(pi) + t;

                                // Interpolates x AND height TOGETHER - see evaluateCatmullRom's
                                // own comment for why there is no independent oracle to consult
                                // afterward the way ProceduralRoadComponent consults terrain.
                                Ogre::Vector2 xh = this->evaluateCatmullRom(groupWaypoints, globalT);

                                PlatformControlPoint cp;
                                cp.position = Ogre::Vector3(xh.x, 0.0f, 0.0f);
                                cp.rawHeight = xh.y;
                                if (0 == pi && 0 == j)
                                {
                                    cp.rawHeight = groupWaypoints.front().smoothedHeight;
                                }
                                cp.smoothedHeight = cp.rawHeight;
                                cp.distFromStart = 0.0f;
                                densePath.push_back(cp);
                            }
                        }
                        PlatformControlPoint lastCp = groupWaypoints.back();
                        lastCp.position.y = 0.0f;
                        densePath.push_back(lastCp);

                        // Reparametrize to uniform arc-length spacing - fixes the same
                        // texture-stretching-on-curves issue ProceduralRoadComponent's
                        // resamplePathUniformly was written for. BUGFIX: the step must scale
                        // with curveSubdivisions, not be a hardcoded meter value - a fixed step
                        // (e.g. 1m) silently caps the final mesh resolution at ~1 vertex/meter
                        // regardless of how high Curve Subdivisions is set, which is exactly the
                        // faceted/angular look on tight curves even at Curve Subdivisions=50.
                        Ogre::Real totalWaypointLength = 0.0f;
                        for (size_t pi = 0; pi + 1 < groupWaypoints.size(); ++pi)
                        {
                            totalWaypointLength += pathDistance2D(groupWaypoints[pi].position.x, groupWaypoints[pi].rawHeight, groupWaypoints[pi + 1].position.x, groupWaypoints[pi + 1].rawHeight);
                        }
                        const int totalSamples = std::max(1, static_cast<int>(groupWaypoints.size() - 1) * subdivisions);
                        const Ogre::Real resampleStep = std::max(0.02f, totalWaypointLength / static_cast<Ogre::Real>(totalSamples));
                        groupPath = this->resamplePathUniformly(densePath, resampleStep);
                    }
                    else
                    {
                        groupPath = this->subdivideWithHeightInterpolation(groupWaypoints);
                    }

                    // ── Height smoothing (per group - corners are its pinned endpoints) ──
                    this->smoothHeightTransitions(groupPath);

                    if (true == finalPath.empty())
                    {
                        finalPath = groupPath;
                    }
                    else
                    {
                        // The shared boundary point is already the last entry of finalPath.
                        // Record it as a MESH cut only for a genuine reversal, where a miter
                        // cannot resolve a near-180 degree fold. An ordinary corner is not a
                        // mesh cut - the path stays continuous there and the miter joins the
                        // two legs - and neither is a depth change, which is ramped smoothly
                        // across the whole chain rather than stepped.
                        const size_t joinIndex = finalPath.size() - 1;
                        bool isMeshCut = false;
                        for (size_t rw : reversalWaypoints)
                        {
                            if (rw == lo)
                            {
                                isMeshCut = true;
                                break;
                            }
                        }
                        if (true == isMeshCut)
                        {
                            meshCutPathIndices.push_back(joinIndex);
                        }
                        finalPath.insert(finalPath.end(), groupPath.begin() + 1, groupPath.end());
                    }
                }
            }

            if (finalPath.size() < 2)
            {
                continue;
            }

            // ── UV distance ─────────────────────────────────────────────────────
            Ogre::Real accumDist = 0.0f;
            for (size_t pi = 0; pi < finalPath.size(); ++pi)
            {
                if (pi > 0)
                {
                    accumDist += pathDistance2D(finalPath[pi - 1].position.x, finalPath[pi - 1].smoothedHeight, finalPath[pi].position.x, finalPath[pi].smoothedHeight);
                }
                finalPath[pi].distFromStart = accumDist;
            }

            // ── Ramp the depth offset across the whole chain ─────────────────────
            // Done here because it needs distFromStart, which the loop above has just filled
            // in. Curving, resampling and height smoothing all discard position.z (they build
            // fresh control points), so nothing earlier could have carried it anyway - and
            // nothing needs to, since only these two endpoint values are ever read.
            //
            // Linear in ARC LENGTH, not in point index: the path is resampled to roughly
            // uniform spacing but not exactly, and a loop's samples bunch up on tight curves.
            // Ramping by index would drift faster through the tight parts of a loop and
            // slower through the straights, which reads as an uneven wobble in depth.
            const Ogre::Real chainStartZ = chainWaypoints.front().position.z;
            const Ogre::Real chainEndZ = chainWaypoints.back().position.z;
            const Ogre::Real chainLength = finalPath.back().distFromStart;

            for (PlatformControlPoint& fp : finalPath)
            {
                if (chainLength > 1e-4f)
                {
                    const Ogre::Real t = fp.distFromStart / chainLength;
                    fp.position.z = chainStartZ + (chainEndZ - chainStartZ) * t;
                }
                else
                {
                    fp.position.z = chainStartZ;
                }
            }

            // ── Junction membership of this chain's two ends ─────────────────────
            // Only WHETHER each end sits on a junction (and which one) matters now. The
            // trim-distance machinery that used to live here - a per-arm distance derived
            // from the angular gap to the neighbouring arms, then capped against the chain's
            // own length so the two ends could not trim past each other - is gone with the
            // trimming itself. Arms run all the way into the junction and simply overlap
            // (see generateJunctionPatch for why that is correct here).
            bool hasFrontJunction = false;
            size_t frontJi = 0;

            bool hasBackJunction = false;
            size_t backJi = 0;

            {
                QKey frontKey{quantise(chainWaypoints.front().position.x), quantise(chainWaypoints.front().rawHeight)};
                auto it = junctionByKey.find(frontKey);
                if (it != junctionByKey.end())
                {
                    hasFrontJunction = true;
                    frontJi = it->second;
                }
            }
            {
                QKey backKey{quantise(chainWaypoints.back().position.x), quantise(chainWaypoints.back().rawHeight)};
                auto it = junctionByKey.find(backKey);
                if (it != junctionByKey.end())
                {
                    hasBackJunction = true;
                    backJi = it->second;
                }
            }

            const Ogre::Real junctionOvershoot = std::min(0.05f, this->platformHeight->getReal() * 0.1f);

            int nestLevel = 0;
            if (true == hasFrontJunction)
            {
                nestLevel = std::max(nestLevel, junctionArmCounter[frontJi]++);
            }
            if (true == hasBackJunction)
            {
                nestLevel = std::max(nestLevel, junctionArmCounter[backJi]++);
            }

            // ── Snap front endpoint onto the junction and overshoot slightly ─────
            if (true == hasFrontJunction)
            {
                const size_t ji = frontJi;
                const Ogre::Real jX = junctions[ji].worldPos.x;
                const Ogre::Real jH = junctions[ji].worldPos.y;

                if (finalPath.size() >= 2)
                {
                    // Snap exactly onto the junction centre first. Endpoint detection
                    // quantises to 0.1, so two arms of the same junction can otherwise sit
                    // up to that far apart and leave a hairline crack between their slabs.
                    PlatformControlPoint bp = finalPath.front();
                    bp.position.x = jX;
                    bp.smoothedHeight = jH;
                    bp.rawHeight = jH;
                    bp.distFromStart = 0.0f;
                    finalPath.front() = bp;

                    // Then push the endpoint a little PAST the centre, along this arm's own
                    // outward direction. That direction always points into the interior of the
                    // union of all arms, so the extra sliver is guaranteed to be buried inside
                    // solid geometry. This is what keeps this arm's end cap from landing
                    // coplanar with another arm's end cap on the shared junction plane - the
                    // one pair the depth nesting cannot separate, since nesting offsets Z
                    // while the caps are X planes.
                    Ogre::Vector3 outward(finalPath.front().position.x - finalPath[1].position.x, finalPath.front().smoothedHeight - finalPath[1].smoothedHeight, 0.0f);
                    if (outward.squaredLength() > 1e-8f)
                    {
                        outward.normalise();
                        finalPath.front().position.x += outward.x * junctionOvershoot;
                        finalPath.front().smoothedHeight += outward.y * junctionOvershoot;
                        finalPath.front().rawHeight = finalPath.front().smoothedHeight;
                    }

                    storePatchCorner(ji, finalPath.front().position.x, finalPath.front().smoothedHeight, this->platformDepth->getReal());
                }
            }

            // ── Snap back endpoint onto the junction and overshoot slightly ──────
            if (true == hasBackJunction)
            {
                const size_t ji = backJi;
                const Ogre::Real jX = junctions[ji].worldPos.x;
                const Ogre::Real jH = junctions[ji].worldPos.y;

                if (finalPath.size() >= 2)
                {
                    PlatformControlPoint bp = finalPath.back();
                    bp.position.x = jX;
                    bp.smoothedHeight = jH;
                    bp.rawHeight = jH;
                    finalPath.back() = bp;

                    const size_t lastIdx = finalPath.size() - 1;
                    Ogre::Vector3 outward(finalPath[lastIdx].position.x - finalPath[lastIdx - 1].position.x, finalPath[lastIdx].smoothedHeight - finalPath[lastIdx - 1].smoothedHeight, 0.0f);
                    if (outward.squaredLength() > 1e-8f)
                    {
                        outward.normalise();
                        finalPath[lastIdx].position.x += outward.x * junctionOvershoot;
                        finalPath[lastIdx].smoothedHeight += outward.y * junctionOvershoot;
                        finalPath[lastIdx].rawHeight = finalPath[lastIdx].smoothedHeight;
                    }

                    // Recorded for the [JUNCTION-DEBUG] arm list only - no junction geometry
                    // is built from these corners any more.
                    storePatchCorner(ji, finalPath.back().position.x, finalPath.back().smoothedHeight, this->platformDepth->getReal());
                }
            }

            // Re-accumulate UV after trimming
            accumDist = 0.0f;
            for (size_t pi = 0; pi < finalPath.size(); ++pi)
            {
                if (pi > 0)
                {
                    accumDist += pathDistance2D(finalPath[pi - 1].position.x, finalPath[pi - 1].smoothedHeight, finalPath[pi].position.x, finalPath[pi].smoothedHeight);
                }
                finalPath[pi].distFromStart = accumDist;
            }

            if (finalPath.size() < 2)
            {
                continue;
            }

            // ── Transform to local (mesh) space ─────────────────────────────────
            std::vector<PlatformControlPoint> localPath;
            localPath.reserve(finalPath.size());
            for (const auto& cp : finalPath)
            {
                PlatformControlPoint lp;
                // position.z is the depth offset, made relative to the mesh origin exactly
                // like x and height. It used to be hard-zeroed here, back when every point of
                // every platform sat on the one fixed depth plane and the origin carried that
                // plane constant on its own.
                lp.position = Ogre::Vector3(cp.position.x - originToUse.x, 0.0f, cp.position.z - originToUse.z);
                lp.rawHeight = cp.rawHeight - originToUse.y;
                lp.smoothedHeight = cp.smoothedHeight - originToUse.y;
                lp.distFromStart = cp.distFromStart;
                localPath.push_back(lp);
            }

            // ── Generate platform geometry for this chain ───────────────────────
            // The chain is meshed as ONE piece unless it contains a genuine hairpin
            // reversal or a deliberate depth step. meshCutPathIndices was recorded while the
            // path was built (see the turn-angle and depth-step classification above), so the
            // cut points are exact indices into this path - no searching needed.
            //
            // REPLACES: the old "cut into runs monotonic in local X" machinery, plus its two
            // helper passes (nearest-sample anchor per authored corner, then refinement to
            // the true local X extremum within a window). All of that existed to compensate
            // for a straight-down extrusion, which folds through itself the moment X-progress
            // reverses regardless of how gentle the actual turn is. The mitered extrusion in
            // generatePlatformBox has no such constraint: it follows the path normal, so an
            // ordinary bend of any steepness - including a vertical wall, where X does not
            // progress at all - sweeps cleanly as one continuous run. Only a near-180 degree
            // fold is genuinely unresolvable by a miter, and that is precisely what the
            // reversal threshold now selects.
            //
            // Every cut point is duplicated into both neighbouring runs and gets a real end
            // cap on each side, so the two runs meet as a closed corner joint instead of an
            // open fold.
            std::vector<std::vector<PlatformControlPoint>> meshRuns;
            {
                size_t runStart = 0;
                for (size_t si : meshCutPathIndices)
                {
                    if (si > runStart && si + 1 < localPath.size())
                    {
                        meshRuns.emplace_back(localPath.begin() + runStart, localPath.begin() + si + 1);
                        runStart = si;
                    }
                }
                meshRuns.emplace_back(localPath.begin() + runStart, localPath.end());
            }

            for (size_t ri = 0; ri < meshRuns.size(); ++ri)
            {
                if (meshRuns[ri].size() < 2)
                {
                    continue;
                }

                PlatformSegment localSegment;
                localSegment.controlPoints = meshRuns[ri];
                localSegment.isCurved = false;
                localSegment.curvature = 0.0f;
                // Every run is closed at both ends. Three separate reasons converged on this:
                //
                //   - A junction end needs a real cap, because junctions build no geometry any
                //     more and nothing else would close the slab's hollow interior there. The
                //     cap is buried inside the neighbouring arms' solid volume by the
                //     overshoot applied above, so it is never actually visible.
                //   - A REVERSAL cut does put the two caps at the same place, which is what
                //     the old skipFrontCap was avoiding. They cannot z-fight though: they face
                //     in opposite directions, so each is backface-culled from the side the
                //     other is visible from, and the depth nesting below offsets them anyway.
                localSegment.skipFrontCap = false;
                localSegment.skipBackCap = false;

                // BUGFIX 4: even with the refined split point (BUGFIX 3 above), a residual
                // sliver of overlap can still show up right at a reversal joint - floating
                // point means "the true turning sample" and "where the two runs visually
                // meet" are only ever equal to within some epsilon, not exactly. Nudging every
                // run after the first slightly narrower in depth means its whole
                // cross-section - including its end cap - sits strictly NESTED inside the
                // previous run's footprint at the shared corner instead of flush with it, so
                // there's no shared plane left to z-fight over even if the split location is
                // imperfect. 1cm per run is small enough not to read as a visible step on the
                // sides, but enough to be well clear of float noise. g_platformRunDepthOverride
                // is a file-local (not a class member - see its declaration up top), reset to
                // the "no override" sentinel right after this one call so nothing else
                // (including the very next run, or a junction patch) is affected.
                //
                // ARCHITECTURE CHANGE: nestLevel (computed per junction further up) is added
                // to the run index here, so the exact same nesting now also separates the
                // arms of a junction from each other. Since arms are no longer trimmed back,
                // two arms meeting at a junction genuinely overlap in XY, and their front and
                // back faces would otherwise be coplanar at z = +/- depth/2 and z-fight. 1 cm
                // per level is far too small to read as a step on the sides, but well clear
                // of float noise.
                g_platformRunDepthOverride = std::max(0.05f, this->platformDepth->getReal() - 0.01f * (static_cast<Ogre::Real>(nestLevel) + static_cast<Ogre::Real>(ri)));
                // No run-wide depth offset any more: each control point carries its own in
                // position.z and generatePlatformBox reads it per point, so the ramp simply
                // travels with the path.
                this->generatePlatformSegment(localSegment);
                g_platformRunDepthOverride = -1.0f;
            }
        }

        g_platformCollectSurfaceFrames = false;
        g_platformKeepGround = false;

        // ── Junction patches ────────────────────────────────────────────────────
        // ARCHITECTURE CHANGE: this no longer builds anything - generateJunctionPatch is
        // logging only now. The arms above are untrimmed and overlap each other at every
        // junction, and their union is already the correct solid. The call is kept solely so
        // the [JUNCTION-DEBUG] arm list still gets emitted once per rebuild.
        // The ARM/JUNCTION-WEDGE labelling the diagnostics used to do is gone with it: every
        // triangle now comes from regular per-chain box generation, so there is nothing left
        // to distinguish.
        for (const JunctionPoint& jp : junctions)
        {
            this->generateJunctionPatch(jp, originToUse);
        }

        if (this->currentSurfaceVertexIndex > 0 || this->currentGroundVertexIndex > 0)
        {
            this->createPlatformMesh();
        }
    }

    Ogre::Vector2 ProceduralPlatformComponent::evaluateCatmullRom(const std::vector<PlatformControlPoint>& points, Ogre::Real t)
    {
        int segment = static_cast<int>(t);
        Ogre::Real localT = t - segment;

        int p0 = Ogre::Math::Clamp(segment - 1, 0, static_cast<int>(points.size()) - 1);
        int p1 = Ogre::Math::Clamp(segment, 0, static_cast<int>(points.size()) - 1);
        int p2 = Ogre::Math::Clamp(segment + 1, 0, static_cast<int>(points.size()) - 1);
        int p3 = Ogre::Math::Clamp(segment + 2, 0, static_cast<int>(points.size()) - 1);

        // Unlike ProceduralRoadComponent (which interpolates points[i].position directly,
        // since both its active axes - X,Z - live there), this pulls x from position and
        // height from rawHeight (the pre-smoothing value, matching which field
        // ProceduralRoadComponent's own position.z would have held at this same pipeline
        // stage) into one combined (x, height) pair per control point, so a single
        // Catmull-Rom evaluation produces both axes together.
        Ogre::Vector2 v0(points[p0].position.x, points[p0].rawHeight);
        Ogre::Vector2 v1(points[p1].position.x, points[p1].rawHeight);
        Ogre::Vector2 v2(points[p2].position.x, points[p2].rawHeight);
        Ogre::Vector2 v3(points[p3].position.x, points[p3].rawHeight);

        // BUGFIX: this used to be a plain uniform Catmull-Rom (fixed cubic Hermite blend,
        // tangents estimated from the chord between neighbours regardless of how sharp the
        // turn there is). At a near-reversal waypoint - left-to-right then immediately
        // right-to-left, the user's reported case - that tangent estimate overshoots
        // wildly and the curve loops out away from the corner instead of tracking it: the
        // mouth of that loop is the hole in the mesh, and the far side of the loop is the
        // overlapping triangles. This is the textbook failure mode of UNIFORM
        // parametrization. Centripetal parametrization (Barry-Goldman construction,
        // alpha=0.5, knot spacing ~ sqrt(chord length)) is the standard fix and is proven
        // to never loop or self-intersect within a segment for any control point
        // configuration, including hairpins - so no separate sharp-turn special case is
        // needed, this replaces the formula unconditionally. Same external contract as
        // before (t = segment index + local fraction), so both call sites (the dense-path
        // loop in rebuildMesh and generateCurvePoints) need no changes.
        auto knotDelta = [](const Ogre::Vector2& a, const Ogre::Vector2& b) -> Ogre::Real
        {
            // alpha = 0.5; floored so two coincident control points (start/end boundary
            // duplication via the Clamp() calls above, or an accidental zero-length
            // waypoint gap) never divide by zero below.
            return std::max(1e-4f, std::sqrt(a.distance(b)));
        };

        const Ogre::Real k0 = 0.0f;
        const Ogre::Real k1 = k0 + knotDelta(v0, v1);
        const Ogre::Real k2 = k1 + knotDelta(v1, v2);
        const Ogre::Real k3 = k2 + knotDelta(v2, v3);

        const Ogre::Real kt = k1 + Ogre::Math::Clamp(localT, 0.0f, 1.0f) * (k2 - k1);

        const Ogre::Vector2 A1 = v0 * ((k1 - kt) / (k1 - k0)) + v1 * ((kt - k0) / (k1 - k0));
        const Ogre::Vector2 A2 = v1 * ((k2 - kt) / (k2 - k1)) + v2 * ((kt - k1) / (k2 - k1));
        const Ogre::Vector2 A3 = v2 * ((k3 - kt) / (k3 - k2)) + v3 * ((kt - k2) / (k3 - k2));

        const Ogre::Vector2 B1 = A1 * ((k2 - kt) / (k2 - k0)) + A2 * ((kt - k0) / (k2 - k0));
        const Ogre::Vector2 B2 = A2 * ((k3 - kt) / (k3 - k1)) + A3 * ((kt - k1) / (k3 - k1));

        return B1 * ((k2 - kt) / (k2 - k1)) + B2 * ((kt - k1) / (k2 - k1));
    }

    std::vector<Ogre::Vector2> ProceduralPlatformComponent::generateCurvePoints(const std::vector<PlatformControlPoint>& controlPoints, int subdivisions)
    {
        std::vector<Ogre::Vector2> result;

        if (controlPoints.size() < 2)
        {
            return result;
        }

        if (controlPoints.size() == 2)
        {
            for (int i = 0; i <= subdivisions; ++i)
            {
                Ogre::Real t = static_cast<Ogre::Real>(i) / subdivisions;
                result.push_back(Ogre::Vector2(controlPoints[0].position.x, controlPoints[0].rawHeight) * (1.0f - t) + Ogre::Vector2(controlPoints[1].position.x, controlPoints[1].rawHeight) * t);
            }
            return result;
        }

        for (size_t i = 0; i < controlPoints.size() - 1; ++i)
        {
            for (int j = 0; j < subdivisions; ++j)
            {
                Ogre::Real t = static_cast<Ogre::Real>(j) / subdivisions;
                result.push_back(this->evaluateCatmullRom(controlPoints, i + t));
            }
        }

        result.push_back(Ogre::Vector2(controlPoints.back().position.x, controlPoints.back().rawHeight));
        return result;
    }

    std::vector<ProceduralPlatformComponent::PlatformControlPoint> ProceduralPlatformComponent::subdivideWithHeightInterpolation(const std::vector<PlatformControlPoint>& points)
    {
        if (points.size() < 2)
        {
            return points;
        }

        std::vector<PlatformControlPoint> result;
        const Ogre::Real interval = 1.0f;

        for (size_t i = 0; i < points.size() - 1; ++i)
        {
            const PlatformControlPoint& p0 = points[i];
            const PlatformControlPoint& p1 = points[i + 1];

            const Ogre::Real segLength = pathDistance2D(p0.position.x, p0.rawHeight, p1.position.x, p1.rawHeight);
            int numSamples = std::max(2, static_cast<int>(segLength / interval) + 1);

            for (int j = 0; j < numSamples; ++j)
            {
                // BUGFIX: this used to be gated by "i < points.size() - 2", i.e. it only
                // skipped the duplicate on segments that are NOT the last one. For a chain
                // with exactly 2 raw points (the single-segment case - the only case that
                // ever reaches this function, see the size()<3 branch in rebuildMesh), the
                // loop only ever runs i=0, and "0 < points.size() - 2" is "0 < 0" = false,
                // so the last sample (t=1, identical to p1) was NOT skipped here - and then
                // points.back() (the same p1) was pushed again right below, producing two
                // near-duplicate points at the very end. That degenerate near-zero-length
                // tail segment survived height smoothing with a tiny float offset and showed
                // up in generatePlatformBox as a thin extra wedge sticking out past the real
                // end face. Skipping the last sample unconditionally on every segment is
                // correct in general: the trailing points.back() push below always supplies
                // the true final point exactly once, and for multi-segment chains the next
                // segment's own j=0 sample already supplies the shared boundary point.
                if (j == numSamples - 1)
                {
                    continue; // Skip duplicate endpoint - always, not just for non-last segments
                }

                Ogre::Real t = static_cast<Ogre::Real>(j) / (numSamples - 1);

                PlatformControlPoint cp;
                cp.position = Ogre::Vector3(p0.position.x * (1.0f - t) + p1.position.x * t, 0.0f, 0.0f);
                // A straight line between exactly two known points has no independent
                // "terrain" to resample - unlike ProceduralRoadComponent's version, plain
                // linear interpolation IS the correct height here (and naturally reproduces
                // the exact endpoint heights at t=0/t=1, so no special-casing is needed).
                cp.rawHeight = Ogre::Math::lerp(p0.smoothedHeight, p1.smoothedHeight, t);
                cp.smoothedHeight = cp.rawHeight;
                cp.distFromStart = 0.0f;
                result.push_back(cp);
            }
        }

        result.push_back(points.back());
        return result;
    }

    std::vector<ProceduralPlatformComponent::PlatformControlPoint> ProceduralPlatformComponent::resamplePathUniformly(const std::vector<PlatformControlPoint>& densePath, Ogre::Real stepMeters)
    {
        if (densePath.size() < 3)
        {
            return densePath;
        }

        std::vector<Ogre::Real> cumDist(densePath.size(), 0.0f);
        for (size_t i = 1; i < densePath.size(); ++i)
        {
            cumDist[i] = cumDist[i - 1] + pathDistance2D(densePath[i - 1].position.x, densePath[i - 1].rawHeight, densePath[i].position.x, densePath[i].rawHeight);
        }
        const Ogre::Real totalLength = cumDist.back();

        const Ogre::Real step = std::max(0.1f, stepMeters);
        const int numSteps = std::max(1, static_cast<int>(std::round(totalLength / step)));

        std::vector<PlatformControlPoint> resampled;
        resampled.reserve(static_cast<size_t>(numSteps) + 1);

        size_t searchStart = 0;

        for (int s = 0; s <= numSteps; ++s)
        {
            Ogre::Real targetDist = (s == 0) ? 0.0f : (s == numSteps) ? totalLength : (static_cast<Ogre::Real>(s) / static_cast<Ogre::Real>(numSteps)) * totalLength;

            while (searchStart + 1 < cumDist.size() && cumDist[searchStart + 1] < targetDist)
            {
                ++searchStart;
            }

            const size_t i0 = searchStart;
            const size_t i1 = std::min(i0 + 1, densePath.size() - 1);
            const Ogre::Real segLen = cumDist[i1] - cumDist[i0];
            const Ogre::Real t = (segLen > 1e-6f) ? Ogre::Math::Clamp((targetDist - cumDist[i0]) / segLen, 0.0f, 1.0f) : 0.0f;

            PlatformControlPoint cp;
            cp.position = Ogre::Vector3(densePath[i0].position.x * (1.0f - t) + densePath[i1].position.x * t, 0.0f, 0.0f);
            cp.rawHeight = densePath[i0].rawHeight * (1.0f - t) + densePath[i1].rawHeight * t;
            cp.smoothedHeight = densePath[i0].smoothedHeight * (1.0f - t) + densePath[i1].smoothedHeight * t;
            cp.distFromStart = 0.0f; // recomputed by the caller afterward, as before
            resampled.push_back(cp);
        }

        return resampled;
    }

    ///////////////////////////////////////////////////////////////////////////
    // smoothHeightTransitions - 5-tap Gaussian passes over the interior points, with the
    // first and last point pinned. Called once per smooth GROUP by rebuildMesh, never over
    // a whole chain, so its two pinned points are always either a chain end or an authored
    // corner.
    ///////////////////////////////////////////////////////////////////////////

    void ProceduralPlatformComponent::smoothHeightTransitions(std::vector<PlatformControlPoint>& points)
    {
        if (points.size() < 3)
        {
            return;
        }

        // ── REMOVED: the whole Max Gradient machinery ────────────────────────────────────
        // This function was a direct port of ProceduralRoadComponent's version and carried
        // that component's core assumption with it: that height is a FUNCTION of horizontal
        // distance, so a slope can be measured as heightDiff / horizontalDist and clamped.
        // A road can never be vertical; a platform can, and must - that is what a
        // Metroidvania wall is. For a vertical stretch horizontalDist goes to zero, so the
        // clamp demanded a height change of ~0 and flattened exactly the geometry the user
        // had deliberately drawn. Two symptoms came from it, both reported: a vertical leg
        // followed by a horizontal one collapsed into a single diagonal beam on confirm
        // (the "bridge mode" chord fallback re-lerped every interior height along CUMULATIVE
        // HORIZONTAL distance, and the corner's was 0), and every following drag preview
        // appeared offset from the chain end, because the bidirectional clamp loops moved
        // points.front() and points.back() as well as interior points.
        //
        // An intermediate fix kept the clamp but floored the allowed height difference at
        // whatever the path already had on entry, so it could never make a pair shallower
        // than the user drew it. That made the clamp a no-op in practice, and this is why it
        // is now gone entirely rather than merely defanged: the smoothing below is a
        // weighted average of neighbouring heights, and an average always lands inside the
        // convex hull of its inputs - it cannot produce a slope steeper than the steepest
        // one already present. There was never anything left for a gradient clamp to catch.
        //
        // The Max Gradient attribute is removed along with it. It no longer had a meaning
        // that could be stated honestly in a tooltip, and a slider reading 45 while the user
        // builds a 90 degree wall is worse than no slider.
        const Ogre::Real smoothing = this->smoothingFactor->getReal();

        const Ogre::Real startHeight = points.front().smoothedHeight;
        const Ogre::Real endHeight = points.back().smoothedHeight;

        const int smoothPasses = static_cast<int>(smoothing * 8.0f) + 1;

        for (int pass = 0; pass < smoothPasses; ++pass)
        {
            std::vector<Ogre::Real> newHeights(points.size());

            for (size_t i = 0; i < points.size(); ++i)
            {
                if (i == 0 || i == points.size() - 1)
                {
                    newHeights[i] = points[i].rawHeight;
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

                newHeights[i] = Ogre::Math::lerp(points[i].rawHeight, heightSum / weightSum, smoothing);
            }

            for (size_t i = 1; i < points.size() - 1; ++i)
            {
                points[i].smoothedHeight = newHeights[i];
            }
        }

        // The first and last point are pinned. rebuildMesh calls this once per smooth GROUP
        // (a stretch of the chain with no authored corner inside it), so these two are always
        // either a chain end or an authored corner - both of which have to stay exactly where
        // the user put them. That is what keeps a drag preview starting flush with the built
        // chain instead of offset from it, and what keeps a 90 degree corner from being
        // rounded away.
        points.front().smoothedHeight = startHeight;
        points.back().smoothedHeight = endHeight;
    }

    Ogre::Vector3 ProceduralPlatformComponent::snapToGridFunc(const Ogre::Vector3& position)
    {
        if (false == this->snapToGrid->getBool())
        {
            return position;
        }

        Ogre::Real gridSz = this->gridSize->getReal();

        // Unlike ProceduralRoadComponent (which never snaps Y, since it comes from terrain,
        // not from the user), platform snaps BOTH axes - horizontal AND height - since both
        // are directly placed by the user and there is no terrain to be inconsistent with.
        return Ogre::Vector3(Ogre::Math::Floor(position.x / gridSz + 0.5f) * gridSz, Ogre::Math::Floor(position.y / gridSz + 0.5f) * gridSz, position.z);
    }

    ProceduralPlatformComponent::PlatformStyle ProceduralPlatformComponent::getPlatformStyleEnum(void) const
    {
        Ogre::String styleStr = this->platformStyle->getListSelectedValue();

        if (styleStr == "Grass")
        {
            return PlatformStyle::GRASS;
        }
        else if (styleStr == "Wood")
        {
            return PlatformStyle::WOOD;
        }
        else if (styleStr == "Stone")
        {
            return PlatformStyle::STONE;
        }
        else if (styleStr == "Ice")
        {
            return PlatformStyle::ICE;
        }
        else if (styleStr == "Metal")
        {
            return PlatformStyle::METAL;
        }

        return PlatformStyle::GRASS;
    }

    void ProceduralPlatformComponent::generatePlatformSegment(const PlatformSegment& segment)
    {
        if (segment.controlPoints.size() < 2)
        {
            return;
        }

        if (segment.isCurved)
        {
            this->generateCurvedPlatform(segment.controlPoints, segment.curvature, segment.skipFrontCap, segment.skipBackCap);
        }
        else
        {
            this->generateStraightPlatform(segment.controlPoints, segment.skipFrontCap, segment.skipBackCap);
        }
    }

    void ProceduralPlatformComponent::generateStraightPlatform(const std::vector<PlatformControlPoint>& points, bool skipFrontCap, bool skipBackCap)
    {
        if (points.size() < 2)
        {
            return;
        }

        // NOTE: unlike ProceduralRoadComponent's generateStraightRoad, no computeMiterData
        // call - see the class doc comment: depth is orthogonal to the whole path plane and
        // uniform everywhere, so there is no per-point miter/offset direction to precompute.
        // Each style generator works directly off the (x, height) points plus the
        // platformDepth/platformHeight Variants.
        switch (this->getPlatformStyleEnum())
        {
        case PlatformStyle::GRASS:
            this->generateGrassPlatform(points, skipFrontCap, skipBackCap);
            break;
        case PlatformStyle::WOOD:
            this->generateWoodPlatform(points, skipFrontCap, skipBackCap);
            break;
        case PlatformStyle::STONE:
            this->generateStonePlatform(points, skipFrontCap, skipBackCap);
            break;
        case PlatformStyle::ICE:
            this->generateIcePlatform(points, skipFrontCap, skipBackCap);
            break;
        case PlatformStyle::METAL:
            this->generateMetalPlatform(points, skipFrontCap, skipBackCap);
            break;
        default:
            this->generateGrassPlatform(points, skipFrontCap, skipBackCap);
            break;
        }
    }

    void ProceduralPlatformComponent::generateCurvedPlatform(const std::vector<PlatformControlPoint>& points, Ogre::Real curvature, bool skipFrontCap, bool skipBackCap)
    {
        // Secondary path for an explicitly-curved single segment (e.g. a scripted/Lua call
        // setting isCurved+curvature directly) - the interactive multi-point chain path in
        // rebuildMesh always produces its own Catmull-Rom fit regardless of this flag, so
        // this is rarely exercised in normal editor use. Kept for parity with
        // ProceduralRoadComponent::generateCurvedRoad.
        if (points.size() < 2)
        {
            return;
        }

        const int subdivisions = this->curveSubdivisions->getInt();
        std::vector<Ogre::Vector2> curvePoints = this->generateCurvePoints(points, subdivisions);

        if (curvePoints.size() < 2)
        {
            return;
        }

        std::vector<PlatformControlPoint> expanded;
        expanded.reserve(curvePoints.size());
        for (const auto& xh : curvePoints)
        {
            PlatformControlPoint cp;
            cp.position = Ogre::Vector3(xh.x, 0.0f, 0.0f);
            cp.rawHeight = xh.y;
            cp.smoothedHeight = xh.y;
            expanded.push_back(cp);
        }

        Ogre::Real accumDist = 0.0f;
        for (size_t pi = 0; pi < expanded.size(); ++pi)
        {
            if (pi > 0)
            {
                accumDist += pathDistance2D(expanded[pi - 1].position.x, expanded[pi - 1].smoothedHeight, expanded[pi].position.x, expanded[pi].smoothedHeight);
            }
            expanded[pi].distFromStart = accumDist;
        }

        this->generateStraightPlatform(expanded, skipFrontCap, skipBackCap);
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Style Generators
    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralPlatformComponent::addPlatformQuad(const Ogre::Vector3& v0, const Ogre::Vector3& v1, const Ogre::Vector3& v2, const Ogre::Vector3& v3, const Ogre::Vector3& normal, Ogre::Real u0, Ogre::Real u1, Ogre::Real v0Val, Ogre::Real v1Val,
        PlatformMeshBuffer targetBuffer)
    {
        this->addPlatformQuadUV(v0, v1, v2, v3, normal, Ogre::Vector2(u0, v0Val), Ogre::Vector2(u1, v0Val), Ogre::Vector2(u1, v1Val), Ogre::Vector2(u0, v1Val), targetBuffer);
    }

    void ProceduralPlatformComponent::addPlatformQuadUV(const Ogre::Vector3& v0, const Ogre::Vector3& v1, const Ogre::Vector3& v2, const Ogre::Vector3& v3, const Ogre::Vector3& normal, const Ogre::Vector2& uv0, const Ogre::Vector2& uv1,
        const Ogre::Vector2& uv2, const Ogre::Vector2& uv3, PlatformMeshBuffer targetBuffer)
    {
        std::vector<float>& verts = (targetBuffer == PlatformMeshBuffer::SURFACE) ? this->surfaceVertices : this->groundVertices;
        std::vector<Ogre::uint32>& inds = (targetBuffer == PlatformMeshBuffer::SURFACE) ? this->surfaceIndices : this->groundIndices;
        Ogre::uint32& currentIdx = (targetBuffer == PlatformMeshBuffer::SURFACE) ? this->currentSurfaceVertexIndex : this->currentGroundVertexIndex;

        Ogre::Vector3 edge1 = v1 - v0;
        Ogre::Vector3 edge2 = v2 - v0;
        Ogre::Vector3 triNormal = edge1.crossProduct(edge2);

        // BUGFIX: the old check compared the cross product's squared length against a fixed
        // absolute 0.0001f. That works for "normal sized" quads, but at fine curve
        // subdivision (short segments => short edge1) the cross product shrinks right along
        // with the edge length, and can drop below a FIXED threshold even for a perfectly
        // valid, non-degenerate quad. When that happens this function silently stops
        // correcting the winding at all (falls into the "else" branch below) - exactly at
        // the densely-subdivided spots, i.e. exactly on curves. Compare against a threshold
        // that scales with the edge lengths instead, so "is this quad degenerate" and "are
        // these edges short" stay two separate questions.
        const Ogre::Real edgeScale = std::max(edge1.squaredLength(), edge2.squaredLength());
        const Ogre::Real degenerateThreshold = std::max(1e-10f, edgeScale * 1e-6f);

        bool flipWinding = false;
        if (triNormal.squaredLength() > degenerateThreshold)
        {
            triNormal.normalise();
            if (triNormal.dotProduct(normal) < 0.0f)
            {
                flipWinding = true;
                triNormal = -triNormal;
            }
        }
        else
        {
            triNormal = normal;
        }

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
        addVertex(v0, uv0.x, uv0.y);
        addVertex(v1, uv1.x, uv1.y);
        addVertex(v2, uv2.x, uv2.y);
        addVertex(v3, uv3.x, uv3.y);

        if (false == flipWinding)
        {
            inds.push_back(baseIdx + 0);
            inds.push_back(baseIdx + 1);
            inds.push_back(baseIdx + 2);

            inds.push_back(baseIdx + 0);
            inds.push_back(baseIdx + 2);
            inds.push_back(baseIdx + 3);
        }
        else
        {
            inds.push_back(baseIdx + 0);
            inds.push_back(baseIdx + 2);
            inds.push_back(baseIdx + 1);

            inds.push_back(baseIdx + 0);
            inds.push_back(baseIdx + 3);
            inds.push_back(baseIdx + 2);
        }

        currentIdx += 4;
    }

    void ProceduralPlatformComponent::collectSurfaceFrames(const std::vector<PlatformControlPoint>& points, const std::vector<Ogre::Vector2>& topPoints, const std::vector<Ogre::Vector2>& downDirs, Ogre::Real depth)
    {
        // One frame per path SEGMENT (not per point), positioned at the segment's midpoint.
        // createGrassCells then scatters spanAlong * spanAcross * density blades over each.
        // Sampling per segment rather than per point keeps the blade count tied to real
        // surface AREA instead of to Curve Subdivisions - otherwise raising the subdivision
        // count to smooth a curve would silently multiply the grass on it.
        for (size_t i = 0; i + 1 < points.size(); ++i)
        {
            const Ogre::Vector2 a = topPoints[i];
            const Ogre::Vector2 b = topPoints[i + 1];

            Ogre::Vector2 along = b - a;
            const Ogre::Real spanAlong = along.length();
            if (spanAlong < 1e-4f)
            {
                continue;
            }
            along /= spanAlong;

            // downDirs points INTO the slab, so the outward surface normal is its negation.
            // Averaging the two endpoints keeps a frame centred on the piece of surface it
            // represents, the same way the sweep averages segment normals into vertex ones.
            Ogre::Vector2 outward = -(downDirs[i] + downDirs[i + 1]);
            if (outward.squaredLength() < 1e-8f)
            {
                continue;
            }
            outward.normalise();

            const Ogre::Real zCentre = (points[i].position.z + points[i + 1].position.z) * 0.5f;

            PlatformSurfaceFrame frame;
            frame.position = Ogre::Vector3((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, zCentre);
            frame.normal = Ogre::Vector3(outward.x, outward.y, 0.0f);
            frame.tangent = Ogre::Vector3(along.x, along.y, 0.0f);
            frame.spanAlong = spanAlong;
            frame.spanAcross = depth;

            this->surfaceFrames.push_back(frame);
        }
    }

    void ProceduralPlatformComponent::createGrassCells(const std::map<int, std::vector<PlatformSurfaceFrame>>& cells)
    {
        //  RUNS ON RENDER THREAD!
        //
        // Adapted from ProceduralFoliageVolumeComponent::createGrassItems. Same cross-quad
        // blade, same vertex layout, same wind UV convention:
        //   Bottom vertices: uv.y = 1.0 -> windFactor = 0 (rooted, no sway)
        //   Top vertices:    uv.y = 0.0 -> windFactor = 1 (tip, full sway)
        //
        // What differs, and why:
        //   - A blade is built in the SURFACE's frame (normal / tangent / binormal) rather
        //     than around world Y, so it stands off the platform at whatever angle that
        //     piece of platform happens to face.
        //   - Cells hang off the GameObject's own scene node in mesh-local space instead of
        //     the static root in world space, so grass moves with the platform.
        //
        // Since 2026-12-21 the cells come in as COPIES of their surface frames (key = 10 m cell along the path, see buildStreamCells): with
        // 'Stream Distance' only the cells near the camera are built, and the streaming runs as an asynchronous render command, which must not
        // read this->surfaceFrames while the logic thread may rebuild them.
        if (true == cells.empty())
        {
            return;
        }

        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

        const Ogre::Real bw = this->grassBladeWidth->getReal();
        const Ogre::Real bh = this->grassBladeHeight->getReal();
        const Ogre::Real density = this->grassDensity->getReal();

        const size_t floatsPerVertex = 8u;
        const size_t vertsPerBlade = 8u;
        const size_t idxPerBlade = 12u;

        // Wind HLMS first, PBS as fallback - your own note in the foliage component: the
        // datablock lives in the Wind HLMS whether or not a WindComponent is in the scene,
        // and the component only decides whether the sway actually animates.
        Ogre::HlmsDatablock* grassDatablock = nullptr;
        {
            Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();

            Ogre::Hlms* hlmsWind = hlmsManager->getHlms(Ogre::HLMS_USER0);
            if (nullptr != hlmsWind)
            {
                grassDatablock = hlmsWind->getDatablock(this->grassMaterialName->getString());
            }

            if (nullptr == grassDatablock)
            {
                Ogre::Hlms* hlmsPbs = hlmsManager->getHlms(Ogre::HLMS_PBS);
                if (nullptr != hlmsPbs)
                {
                    grassDatablock = hlmsPbs->getDatablock(this->grassMaterialName->getString());
                }
            }

            if (nullptr == grassDatablock)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Grass datablock '" + this->grassMaterialName->getString() + "' not found in Wind HLMS or PBS. Grass will not be created.");
                return;
            }
        }

        bool isCutoutOrBlended = false;
        Ogre::HlmsPbsDatablock* pbsDb = static_cast<Ogre::HlmsPbsDatablock*>(grassDatablock);
        if (nullptr != pbsDb)
        {
            // Keep alpha_hash - it is correct for foliage; forcing setAlphaTest() here would
            // override the material and break the hash pattern.
            const Ogre::HlmsBlendblock* bb = pbsDb->getBlendblock();
            isCutoutOrBlended = bb->mIsTransparent != 0;
        }
        Ogre::uint8 renderQueue = NOWA::RENDER_QUEUE_V2_MESH;
        if (true == isCutoutOrBlended)
        {
            renderQueue = RENDER_QUEUE_V2_TRANSPARENT;
        }

        const bool parentIsStatic = this->gameObjectPtr->getSceneNode()->isStatic();
        Ogre::SceneMemoryMgrTypes memoryType = Ogre::SCENE_DYNAMIC;
        if (true == parentIsStatic)
        {
            memoryType = Ogre::SCENE_STATIC;
        }

        for (const auto& cellEntry : cells)
        {
            const std::vector<PlatformSurfaceFrame>& cellFrames = cellEntry.second;
            const int cellIndex = cellEntry.first;

            // Blade count per frame is area * density, so density stays in blades per square
            // meter regardless of how finely the path happens to be subdivided.
            std::vector<size_t> bladesPerFrame(cellFrames.size(), 0u);
            size_t bladesInCell = 0u;
            for (size_t k = 0; k < cellFrames.size(); ++k)
            {
                const PlatformSurfaceFrame& f = cellFrames[k];
                const size_t count = static_cast<size_t>(std::max(0.0f, f.spanAlong * f.spanAcross * density));
                bladesPerFrame[k] = count;
                bladesInCell += count;
            }

            if (0u == bladesInCell)
            {
                continue;
            }

            const size_t totalVerts = bladesInCell * vertsPerBlade;
            const size_t totalIdx = bladesInCell * idxPerBlade;

            float* vd = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(totalVerts * floatsPerVertex * sizeof(float), Ogre::MEMCATEGORY_GEOMETRY));
            Ogre::uint32* id = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(totalIdx * sizeof(Ogre::uint32), Ogre::MEMCATEGORY_GEOMETRY));

            Ogre::Vector3 cellMin(std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
            Ogre::Vector3 cellMax(-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max());

            size_t bi = 0u;

            for (size_t k = 0; k < cellFrames.size(); ++k)
            {
                const PlatformSurfaceFrame& f = cellFrames[k];

                // Orthonormal surface frame. binormal is the depth axis: the platform's path
                // lives entirely in the XY plane, so tangent x normal comes out along Z.
                Ogre::Vector3 up = f.normal;
                Ogre::Vector3 along = f.tangent;
                Ogre::Vector3 across = along.crossProduct(up);
                if (across.squaredLength() < 1e-8f)
                {
                    continue;
                }
                across.normalise();

                // The front edge (+Z, camera side) gets a small margin: a blade is bw wide on each side of its root, so roots right at the edge
                // grew out over the front face of the platform. 'across' can point to +Z or -Z, depending on the path direction.
                const Ogre::Real frontSign = (across.z >= 0.0f) ? 1.0f : -1.0f;
                const Ogre::Real frontInset = std::min(bw + 0.05f, f.spanAcross * 0.5f);
                const Ogre::Real usableAcross = f.spanAcross - frontInset;

                for (size_t b = 0; b < bladesPerFrame[k]; ++b)
                {
                    // Deterministic scatter, same idea as the foliage component's
                    // position-derived hash: no per-blade state is stored, yet a rebuild with
                    // unchanged attributes reproduces exactly the same field.
                    const Ogre::Real seed = f.position.x * 127.1f + f.position.y * 311.7f + f.position.z * 74.7f + static_cast<Ogre::Real>(b) * 43.3f;
                    const Ogre::Real r0 = std::fmod(std::abs(std::sin(seed) * 43758.5453f), 1.0f);
                    const Ogre::Real r1 = std::fmod(std::abs(std::sin(seed * 1.7f + 19.1f) * 24634.6345f), 1.0f);
                    const Ogre::Real r2 = std::fmod(std::abs(std::sin(seed * 2.3f + 7.7f) * 12784.1234f), 1.0f);

                    // From the back edge up to the front edge minus frontInset (in +Z), see above
                    const Ogre::Real acrossOffset = (-0.5f * f.spanAcross + r1 * usableAcross) * frontSign;
                    const Ogre::Vector3 root = f.position + along * ((r0 - 0.5f) * f.spanAlong) + across * acrossOffset;

                    const Ogre::Real angle = r2 * Ogre::Math::TWO_PI;
                    const Ogre::uint32 vBase = static_cast<Ogre::uint32>(bi * vertsPerBlade);

                    for (int q = 0; q < 2; ++q)
                    {
                        const Ogre::Real qa = angle + static_cast<Ogre::Real>(q) * Ogre::Math::HALF_PI;
                        // The blade's width axis, spun about the SURFACE normal rather than
                        // world Y - this is what makes the blade lie in the platform's own
                        // tangent plane at any orientation.
                        const Ogre::Vector3 widthAxis = (along * std::cos(qa) + across * std::sin(qa)) * bw;

                        for (int v = 0; v < 4; ++v)
                        {
                            Ogre::Real side = 1.0f;
                            if (0 == v || 3 == v)
                            {
                                side = -1.0f;
                            }
                            Ogre::Real vTop = 0.0f;
                            if (2 == v || 3 == v)
                            {
                                vTop = 1.0f;
                            }

                            const Ogre::Vector3 pos = root + widthAxis * side + up * (bh * vTop);

                            cellMin.makeFloor(pos);
                            cellMax.makeCeil(pos);

                            const size_t o = (bi * vertsPerBlade + static_cast<size_t>(q) * 4u + static_cast<size_t>(v)) * floatsPerVertex;
                            vd[o + 0] = pos.x;
                            vd[o + 1] = pos.y;
                            vd[o + 2] = pos.z;
                            // Normal = the surface normal, so blades are lit as part of the
                            // surface they grow from. The wind shader does not read it.
                            vd[o + 3] = up.x;
                            vd[o + 4] = up.y;
                            vd[o + 5] = up.z;
                            // UV: u = left(0)/right(1); v = bottom(1)/top(0), which is what
                            // gives windFactor 0 at the root and 1 at the tip.
                            vd[o + 6] = 0.0f;
                            if (side > 0.0f)
                            {
                                vd[o + 6] = 1.0f;
                            }
                            vd[o + 7] = 1.0f;
                            if (vTop > 0.0f)
                            {
                                vd[o + 7] = 0.0f;
                            }
                        }

                        const size_t ii = (bi * idxPerBlade) + static_cast<size_t>(q) * 6u;
                        const Ogre::uint32 qv = vBase + static_cast<Ogre::uint32>(q * 4);
                        id[ii + 0] = qv + 0;
                        id[ii + 1] = qv + 1;
                        id[ii + 2] = qv + 2;
                        id[ii + 3] = qv + 0;
                        id[ii + 4] = qv + 2;
                        id[ii + 5] = qv + 3;
                    }

                    ++bi;
                }
            }

            if (0u == bi)
            {
                OGRE_FREE_SIMD(vd, Ogre::MEMCATEGORY_GEOMETRY);
                OGRE_FREE_SIMD(id, Ogre::MEMCATEGORY_GEOMETRY);
                continue;
            }

            if (cellMin.x > cellMax.x)
            {
                cellMin = cellMax = Ogre::Vector3::ZERO;
            }
            const Ogre::Vector3 cellCentre = (cellMin + cellMax) * 0.5f;

            for (size_t vi = 0u; vi < totalVerts; ++vi)
            {
                const size_t o = vi * floatsPerVertex;
                vd[o + 0] -= cellCentre.x;
                vd[o + 1] -= cellCentre.y;
                vd[o + 2] -= cellCentre.z;
            }

            Ogre::VertexElement2Vec elems;
            elems.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
            elems.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
            elems.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

            Ogre::VertexBufferPacked* vb = nullptr;
            try
            {
                vb = vaoManager->createVertexBuffer(elems, totalVerts, Ogre::BT_IMMUTABLE, vd, true);
            }
            catch (const Ogre::Exception& e)
            {
                OGRE_FREE_SIMD(vd, Ogre::MEMCATEGORY_GEOMETRY);
                OGRE_FREE_SIMD(id, Ogre::MEMCATEGORY_GEOMETRY);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[ProceduralPlatformComponent] Grass createVertexBuffer failed for cell " + Ogre::StringConverter::toString(static_cast<unsigned int>(cellIndex)) + ": " + e.getDescription());
                continue;
            }

            Ogre::IndexBufferPacked* ib = nullptr;
            try
            {
                ib = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, totalIdx, Ogre::BT_IMMUTABLE, id, true);
            }
            catch (const Ogre::Exception& e)
            {
                OGRE_FREE_SIMD(id, Ogre::MEMCATEGORY_GEOMETRY);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[ProceduralPlatformComponent] Grass createIndexBuffer failed for cell " + Ogre::StringConverter::toString(static_cast<unsigned int>(cellIndex)) + ": " + e.getDescription());
                continue;
            }

            Ogre::VertexBufferPackedVec vbVec;
            vbVec.push_back(vb);
            Ogre::VertexArrayObject* mergedVao = vaoManager->createVertexArrayObject(vbVec, ib, Ogre::OT_TRIANGLE_LIST);

            const Ogre::String cellMeshName = "PlatformGrassCell_GO" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_C" + Ogre::StringConverter::toString(static_cast<unsigned int>(cellIndex));

            {
                Ogre::ResourcePtr existing = Ogre::MeshManager::getSingleton().getByName(cellMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
                if (false == existing.isNull())
                {
                    Ogre::MeshManager::getSingleton().remove(existing->getHandle());
                }
            }

            Ogre::MeshPtr cellMesh = Ogre::MeshManager::getSingleton().createManual(cellMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, &NOWA::gDummyMeshLoader);
            cellMesh->_setVaoManager(vaoManager);

            Ogre::SubMesh* cellSM = cellMesh->createSubMesh();
            cellSM->mVao[Ogre::VpNormal].push_back(mergedVao);
            cellSM->mVao[Ogre::VpShadow].push_back(mergedVao);

            if (nullptr != grassDatablock->getNameStr())
            {
                cellSM->mMaterialName = *grassDatablock->getNameStr();
            }

            Ogre::Aabb localAabb;
            localAabb.setExtents(cellMin - cellCentre, cellMax - cellCentre);
            cellMesh->_setBounds(localAabb, false);
            cellMesh->_setBoundingSphereRadius(localAabb.getRadius());

            if (false == cellMesh->hasValidShadowMappingVaos())
            {
                cellMesh->prepareForShadowMapping(true);
            }

            Ogre::Item* cellItem = sceneManager->createItem(cellMesh, memoryType);
            cellItem->setName("PlatformGrassItem_GO" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_C" + Ogre::StringConverter::toString(static_cast<unsigned int>(cellIndex)));

            if (cellItem->getNumSubItems() > 0u)
            {
                cellItem->getSubItem(0u)->setDatablock(grassDatablock);
            }

            cellItem->setRenderQueueGroup(renderQueue);
            cellItem->setQueryFlags(this->gameObjectPtr->getCategoryId());
            // cellItem->setVisibilityFlags(NOWA::VISIBILITY_FLAG_GRASS);

            // Child of the platform's own node, in mesh-local space - the same space the
            // frames were collected in - so the grass follows the platform if the GameObject
            // is moved or reoriented.
            Ogre::SceneNode* cellNode = this->gameObjectPtr->getSceneNode()->createChildSceneNode(memoryType);
            cellNode->setPosition(cellCentre);
            cellNode->setOrientation(Ogre::Quaternion::IDENTITY);
            cellNode->setScale(Ogre::Vector3::UNIT_SCALE);
            cellNode->attachObject(cellItem);
            cellItem->setCastShadows(false);

            if (Ogre::SCENE_STATIC == memoryType)
            {
                // See ProceduralFoliageVolumeComponent: notifyStaticDirty(Node*) alone does
                // not refresh the Item's world AABB, and a stale one gets the grass culled
                // out of every view on the first rendered frame.
                sceneManager->notifyStaticAabbDirty(cellItem);
            }

            this->grassItems.push_back(cellItem);
            this->grassNodes.push_back(cellNode);
            this->grassCellKeys.push_back(cellIndex);
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Grass: " + Ogre::StringConverter::toString(static_cast<unsigned int>(cells.size())) + " cells -> " +
                                                                               Ogre::StringConverter::toString(static_cast<unsigned int>(this->grassItems.size())) + " cell Items, material=" + this->grassMaterialName->getString());
    }

    void ProceduralPlatformComponent::destroyGrassItems(void)
    {
        //  RUNS ON RENDER THREAD!
        if (true == this->grassItems.empty() && true == this->grassNodes.empty())
        {
            return;
        }

        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

        for (size_t i = 0; i < this->grassItems.size(); ++i)
        {
            if (nullptr != this->grassNodes[i])
            {
                this->grassNodes[i]->detachAllObjects();
                NOWA::GraphicsModule::getInstance()->removeTrackedNode(this->grassNodes[i]);
                sceneManager->destroySceneNode(this->grassNodes[i]);
                this->grassNodes[i] = nullptr;
            }

            if (nullptr != this->grassItems[i])
            {
                // Remove the cell mesh from MeshManager before destroying the Item, so the
                // next regenerate can create fresh meshes under the same names.
                Ogre::MeshPtr meshToRemove = this->grassItems[i]->getMesh();
                sceneManager->destroyItem(this->grassItems[i]);
                this->grassItems[i] = nullptr;

                if (false == meshToRemove.isNull())
                {
                    if (meshToRemove->getName().find("PlatformGrassCell_") != Ogre::String::npos)
                    {
                        Ogre::MeshManager::getSingleton().remove(meshToRemove->getHandle());
                    }
                }
            }
        }

        this->grassItems.clear();
        this->grassNodes.clear();
        this->grassCellKeys.clear();
    }

    void ProceduralPlatformComponent::destroyGrassCells(const std::vector<int>& cellKeys)
    {
        //  RUNS ON RENDER THREAD!
        if (true == cellKeys.empty() || true == this->grassItems.empty())
        {
            return;
        }

        const std::set<int> keySet(cellKeys.begin(), cellKeys.end());
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

        // Backwards, so erasing does not shift the entries still to be visited.
        for (size_t n = this->grassItems.size(); n > 0u; --n)
        {
            const size_t i = n - 1u;
            if (keySet.end() == keySet.find(this->grassCellKeys[i]))
            {
                continue;
            }

            if (nullptr != this->grassNodes[i])
            {
                this->grassNodes[i]->detachAllObjects();
                NOWA::GraphicsModule::getInstance()->removeTrackedNode(this->grassNodes[i]);
                sceneManager->destroySceneNode(this->grassNodes[i]);
            }

            if (nullptr != this->grassItems[i])
            {
                Ogre::MeshPtr meshToRemove = this->grassItems[i]->getMesh();
                sceneManager->destroyItem(this->grassItems[i]);

                if (false == meshToRemove.isNull())
                {
                    if (meshToRemove->getName().find("PlatformGrassCell_") != Ogre::String::npos)
                    {
                        Ogre::MeshManager::getSingleton().remove(meshToRemove->getHandle());
                    }
                }
            }

            this->grassItems.erase(this->grassItems.begin() + i);
            this->grassNodes.erase(this->grassNodes.begin() + i);
            this->grassCellKeys.erase(this->grassCellKeys.begin() + i);
        }
    }

    bool ProceduralPlatformComponent::isLeavesSubMesh(Ogre::HlmsDatablock* datablock) const
    {
        // Same rule as ProceduralFoliageVolumeComponent::isLeavesSubMesh, minus the transparency
        // fallback. That fallback exists there because foliage meshes come from anywhere; here
        // the tree mesh is named explicitly in an attribute, so the name test alone is both
        // sufficient and predictable. Its ordering is kept exactly, and for the reasons recorded
        // there: bark datablocks can report transparency they do not have, and leaf datablocks
        // often use alpha_test rather than blending, so neither signal is reliable on its own -
        // but an explicit bark/trunk/branch/wood name always wins over a leaf-ish one.
        if (nullptr == datablock || nullptr == datablock->getNameStr())
        {
            return false;
        }

        Ogre::String lowerName = *datablock->getNameStr();
        Ogre::StringUtil::toLowerCase(lowerName);

        if (lowerName.find("bark") != Ogre::String::npos || lowerName.find("trunk") != Ogre::String::npos || lowerName.find("branch") != Ogre::String::npos || lowerName.find("wood") != Ogre::String::npos)
        {
            return false;
        }

        if (lowerName.find("leaf") != Ogre::String::npos || lowerName.find("leaves") != Ogre::String::npos || lowerName.find("twig") != Ogre::String::npos)
        {
            return true;
        }

        return false;
    }

    void ProceduralPlatformComponent::clusterLeafVerticesIntoBranches(const std::vector<Ogre::Vector3>& positions, int clusterCount, std::vector<int>& outBranchIds) const
    {
        // Greedy farthest-point seeding, then one assignment pass. Condensed from
        // ProceduralFoliageVolumeComponent::clusterLeafVerticesIntoBranches: the Lloyd refinement
        // iterations and the pivot output are dropped, because the shader only consumes the
        // branch ID and its derived phase - the pivots were never read here.
        //
        // Deterministic on purpose: the same mesh must always cluster identically, or a tree
        // would sway differently after every reload.
        const size_t vertexCount = positions.size();
        outBranchIds.assign(vertexCount, 0);

        if (clusterCount < 1)
        {
            clusterCount = 1;
        }
        if (0u == vertexCount)
        {
            return;
        }
        if (static_cast<size_t>(clusterCount) > vertexCount)
        {
            clusterCount = static_cast<int>(vertexCount);
        }

        std::vector<size_t> seedIndices;
        seedIndices.reserve(static_cast<size_t>(clusterCount));
        seedIndices.push_back(0u);

        std::vector<float> bestDistSq(vertexCount, std::numeric_limits<float>::max());

        while (seedIndices.size() < static_cast<size_t>(clusterCount))
        {
            const Ogre::Vector3& lastSeed = positions[seedIndices.back()];

            size_t farthestIdx = 0u;
            float farthestDist = -1.0f;

            for (size_t vi = 0u; vi < vertexCount; ++vi)
            {
                const float distSq = positions[vi].squaredDistance(lastSeed);
                if (distSq < bestDistSq[vi])
                {
                    bestDistSq[vi] = distSq;
                }
                if (bestDistSq[vi] > farthestDist)
                {
                    farthestDist = bestDistSq[vi];
                    farthestIdx = vi;
                }
            }

            seedIndices.push_back(farthestIdx);
        }

        for (size_t vi = 0u; vi < vertexCount; ++vi)
        {
            float nearestDist = std::numeric_limits<float>::max();
            int nearestSeed = 0;

            for (size_t si = 0u; si < seedIndices.size(); ++si)
            {
                const float distSq = positions[vi].squaredDistance(positions[seedIndices[si]]);
                if (distSq < nearestDist)
                {
                    nearestDist = distSq;
                    nearestSeed = static_cast<int>(si);
                }
            }

            outBranchIds[vi] = nearestSeed;
        }
    }

    Ogre::HlmsDatablock* ProceduralPlatformComponent::resolveSwayingLeavesDatablock(Ogre::HlmsDatablock* originalDatablock) const
    {
        // Same naming convention as ProceduralFoliageVolumeComponent: original name plus the
        // literal "Swaying" suffix, looked up in the Wind HLMS. Deliberately identical so a
        // Swaying datablock authored for the foliage component works for platform trees too,
        // with no second material to maintain.
        if (nullptr == originalDatablock || nullptr == originalDatablock->getNameStr())
        {
            return nullptr;
        }

        const Ogre::String swayingName = *originalDatablock->getNameStr() + "Swaying";

        Ogre::Hlms* hlmsWind = Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_USER0);
        if (nullptr == hlmsWind)
        {
            return nullptr;
        }

        Ogre::HlmsDatablock* swayingDatablock = hlmsWind->getDatablock(swayingName);
        if (nullptr == swayingDatablock)
        {
            // Not an error: per-branch sway is opt-in per leaf texture. Without the Swaying
            // variant the tree simply renders rigid.
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] No Swaying Wind datablock '" + swayingName + "' found for leaves datablock '" + *originalDatablock->getNameStr() +
                                                                                    "'. Leaves will not sway - create it in a .material script (see SwayingTreeLeavesMaterials.material).");
            return nullptr;
        }

        return swayingDatablock;
    }

    bool ProceduralPlatformComponent::prepareSwayingTreeMesh(const Ogre::String& sourceMeshName, const Ogre::String& targetMeshName)
    {
        //  RUNS ON RENDER THREAD!
        //
        // Builds ONE rewritten clone of the authored tree mesh, which every instance then shares.
        //
        // The rewrite is the entire reason this function exists: HlmsWind's per-branch sway reads
        // (branchId, branchPhase) from VES_BLEND_WEIGHTS, a semantic no authored tree mesh
        // carries. ProceduralFoliageVolumeComponent bakes that attribute in while it merges
        // thousands of instances into cell meshes; a platform carries tens of trees, so the merge
        // machinery would be pure overhead here. Rewriting once and instancing normally gives the
        // same sway, keeps every tree individually cullable, and is a fraction of the code.
        //
        // Only leaf submeshes are rewritten. Trunk and bark submeshes are copied through
        // unchanged and keep their original datablock, so they stay rigid - which is what a trunk
        // should do.
        //
        // Since 2026-12-21 called once per entry of the Tree Mesh list by prepareSwayingTreeMeshes.
        if (true == sourceMeshName.empty())
        {
            return false;
        }

        Ogre::MeshPtr sourceMesh;
        try
        {
            sourceMesh = Ogre::MeshManager::getSingleton().load(sourceMeshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
        }
        catch (const Ogre::Exception& e)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Could not load tree mesh '" + sourceMeshName + "': " + e.getDescription());
            return false;
        }

        if (sourceMesh.isNull())
        {
            return false;
        }

        Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

        {
            Ogre::ResourcePtr existing = Ogre::MeshManager::getSingleton().getByName(targetMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
            if (false == existing.isNull())
            {
                Ogre::MeshManager::getSingleton().remove(existing->getHandle());
            }
        }

        Ogre::MeshPtr targetMesh = Ogre::MeshManager::getSingleton().createManual(targetMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, &NOWA::gDummyMeshLoader);
        targetMesh->_setVaoManager(vaoManager);

        const int clusterCount = this->treeBranchClusterCount->getInt();
        size_t leafSubMeshCount = 0u;

        for (size_t smIdx = 0u; smIdx < sourceMesh->getNumSubMeshes(); ++smIdx)
        {
            Ogre::SubMesh* sourceSubMesh = sourceMesh->getSubMesh(smIdx);
            if (true == sourceSubMesh->mVao[Ogre::VpNormal].empty())
            {
                continue;
            }

            Ogre::VertexArrayObject* sourceVao = sourceSubMesh->mVao[Ogre::VpNormal][0];

            Ogre::HlmsDatablock* sourceDatablock = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(sourceSubMesh->mMaterialName);
            const bool isLeaves = this->isLeavesSubMesh(sourceDatablock);

            Ogre::SubMesh* targetSubMesh = targetMesh->createSubMesh();
            targetSubMesh->mMaterialName = sourceSubMesh->mMaterialName;

            if (false == isLeaves)
            {
                // Trunk and bark need no rewrite, but the VAO still has to be CLONED rather than
                // shared.
                //
                // BUGFIX: this used to push the source VAO straight into the target submesh. Ogre
                // meshes own their VAOs and their buffers: Mesh::destroyVaos walks its submeshes
                // and destroys everything it finds. So as soon as the prepared mesh was removed -
                // which destroyTreeItems does on every regenerate - it took the SOURCE mesh's
                // vertex and index buffers with it, leaving the authored tree mesh pointing at
                // freed GPU memory. That is the crash when Tree Z Start is changed after the
                // trees already exist: the first regenerate destroys the shared buffers, the
                // second one reads them.
                //
                // clone() with a null shared-buffer map gives the target mesh its own copies, so
                // each mesh owns exactly what it destroys.
                Ogre::VertexArrayObject* clonedVao = sourceVao->clone(vaoManager, nullptr);
                targetSubMesh->mVao[Ogre::VpNormal].push_back(clonedVao);
                targetSubMesh->mVao[Ogre::VpShadow].push_back(clonedVao);
                continue;
            }

            ++leafSubMeshCount;

            // Read the leaf vertices back so they can be clustered. A tree mesh is authored
            // content loaded from disk, so a shadow copy is normally present; the async ticket is
            // the fallback for meshes built at runtime.
            const Ogre::VertexElement2VecVec elementsVec = sourceVao->getVertexDeclaration();
            Ogre::VertexBufferPacked* sourceBuffer = sourceVao->getVertexBuffers()[0];
            const size_t vertexCount = sourceBuffer->getNumElements();
            const size_t sourceBytesPerVertex = sourceBuffer->getBytesPerElement();

            std::vector<unsigned char> sourceBytes(vertexCount * sourceBytesPerVertex);

            const void* shadowCopy = sourceBuffer->getShadowCopy();
            if (nullptr != shadowCopy)
            {
                memcpy(sourceBytes.data(), shadowCopy, sourceBytes.size());
            }
            else
            {
                Ogre::AsyncTicketPtr ticket = sourceBuffer->readRequest(0u, vertexCount);
                const void* raw = ticket->map();
                memcpy(sourceBytes.data(), raw, sourceBytes.size());
                ticket->unmap();
            }

            // Position is always the first element of the first buffer in Ogre's own exported
            // meshes, which is what the offset walk below relies on.
            size_t positionOffset = 0u;
            bool foundPosition = false;
            {
                size_t offset = 0u;
                for (const Ogre::VertexElement2& element : elementsVec[0])
                {
                    if (Ogre::VES_POSITION == element.mSemantic)
                    {
                        positionOffset = offset;
                        foundPosition = true;
                        break;
                    }
                    offset += Ogre::v1::VertexElement::getTypeSize(element.mType);
                }
            }

            if (false == foundPosition)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[ProceduralPlatformComponent] Leaf submesh " + Ogre::StringConverter::toString(static_cast<unsigned int>(smIdx)) + " of tree mesh '" + sourceMeshName + "' has no POSITION element. It will not sway.");
                Ogre::VertexArrayObject* clonedVao = sourceVao->clone(vaoManager, nullptr);
                targetSubMesh->mVao[Ogre::VpNormal].push_back(clonedVao);
                targetSubMesh->mVao[Ogre::VpShadow].push_back(clonedVao);
                continue;
            }

            std::vector<Ogre::Vector3> positions(vertexCount);
            for (size_t vi = 0u; vi < vertexCount; ++vi)
            {
                const float* p = reinterpret_cast<const float*>(&sourceBytes[vi * sourceBytesPerVertex + positionOffset]);
                positions[vi] = Ogre::Vector3(p[0], p[1], p[2]);
            }

            std::vector<int> branchIds;
            this->clusterLeafVerticesIntoBranches(positions, clusterCount, branchIds);

            // Rebuild the vertex buffer as "original bytes, then two extra floats". Appending
            // rather than rewriting means every existing element keeps its offset, so the source
            // declaration can be reused verbatim with one element added at the end.
            const size_t targetBytesPerVertex = sourceBytesPerVertex + 2u * sizeof(float);
            unsigned char* targetBytes = reinterpret_cast<unsigned char*>(OGRE_MALLOC_SIMD(vertexCount * targetBytesPerVertex, Ogre::MEMCATEGORY_GEOMETRY));

            for (size_t vi = 0u; vi < vertexCount; ++vi)
            {
                unsigned char* dst = targetBytes + vi * targetBytesPerVertex;
                memcpy(dst, &sourceBytes[vi * sourceBytesPerVertex], sourceBytesPerVertex);

                float* extra = reinterpret_cast<float*>(dst + sourceBytesPerVertex);
                extra[0] = static_cast<float>(branchIds[vi]);
                // Deterministic phase per branch. 2.39996 is the golden-angle constant in
                // radians, used here only because successive multiples of it never fall into an
                // obvious repeating pattern - neighbouring branches must not sway in lockstep.
                extra[1] = static_cast<float>(branchIds[vi]) * 2.39996f;
            }

            Ogre::VertexElement2Vec targetElements = elementsVec[0];
            // Repurposed semantic: this geometry is never skinned, so VES_BLEND_WEIGHTS carries
            // (branchId, branchPhase). Exactly the encoding ProceduralFoliageVolumeComponent
            // uses, so both feed the same HlmsWind shader path.
            targetElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_BLEND_WEIGHTS));

            Ogre::VertexBufferPacked* targetBuffer = nullptr;
            try
            {
                targetBuffer = vaoManager->createVertexBuffer(targetElements, vertexCount, Ogre::BT_IMMUTABLE, targetBytes, true);
            }
            catch (const Ogre::Exception& e)
            {
                OGRE_FREE_SIMD(targetBytes, Ogre::MEMCATEGORY_GEOMETRY);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Tree leaf createVertexBuffer failed: " + e.getDescription());
                Ogre::VertexArrayObject* clonedVao = sourceVao->clone(vaoManager, nullptr);
                targetSubMesh->mVao[Ogre::VpNormal].push_back(clonedVao);
                targetSubMesh->mVao[Ogre::VpShadow].push_back(clonedVao);
                continue;
            }

            Ogre::VertexBufferPackedVec targetBuffers;
            targetBuffers.push_back(targetBuffer);

            // The topology is untouched, but the index buffer must still be COPIED rather than
            // shared with the source mesh - same ownership rule as the cloned trunk VAOs above.
            // Handing the source's index buffer to a second mesh means whichever mesh is
            // destroyed first frees it out from under the other.
            Ogre::IndexBufferPacked* sourceIndexBuffer = sourceVao->getIndexBuffer();
            Ogre::IndexBufferPacked* targetIndexBuffer = nullptr;

            if (nullptr != sourceIndexBuffer)
            {
                const size_t indexCount = sourceIndexBuffer->getNumElements();
                const size_t indexBytes = indexCount * sourceIndexBuffer->getBytesPerElement();

                unsigned char* indexData = reinterpret_cast<unsigned char*>(OGRE_MALLOC_SIMD(indexBytes, Ogre::MEMCATEGORY_GEOMETRY));

                const void* indexShadowCopy = sourceIndexBuffer->getShadowCopy();
                if (nullptr != indexShadowCopy)
                {
                    memcpy(indexData, indexShadowCopy, indexBytes);
                }
                else
                {
                    Ogre::AsyncTicketPtr indexTicket = sourceIndexBuffer->readRequest(0u, indexCount);
                    const void* rawIndices = indexTicket->map();
                    memcpy(indexData, rawIndices, indexBytes);
                    indexTicket->unmap();
                }

                try
                {
                    targetIndexBuffer = vaoManager->createIndexBuffer(sourceIndexBuffer->getIndexType(), indexCount, Ogre::BT_IMMUTABLE, indexData, true);
                }
                catch (const Ogre::Exception& e)
                {
                    OGRE_FREE_SIMD(indexData, Ogre::MEMCATEGORY_GEOMETRY);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Tree leaf createIndexBuffer failed: " + e.getDescription());
                    targetIndexBuffer = nullptr;
                }
            }

            Ogre::VertexArrayObject* targetVao = vaoManager->createVertexArrayObject(targetBuffers, targetIndexBuffer, sourceVao->getOperationType());

            targetSubMesh->mVao[Ogre::VpNormal].push_back(targetVao);
            targetSubMesh->mVao[Ogre::VpShadow].push_back(targetVao);
        }

        targetMesh->_setBounds(sourceMesh->getAabb(), false);
        targetMesh->_setBoundingSphereRadius(sourceMesh->getBoundingSphereRadius());

        if (false == targetMesh->hasValidShadowMappingVaos())
        {
            targetMesh->prepareForShadowMapping(true);
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Prepared tree mesh '" + targetMeshName + "' from '" + sourceMeshName + "', " +
                                                                               Ogre::StringConverter::toString(static_cast<unsigned int>(leafSubMeshCount)) + " leaf submesh(es) clustered into " + Ogre::StringConverter::toString(clusterCount) +
                                                                               " branches.");
        return true;
    }

    std::vector<Ogre::String> ProceduralPlatformComponent::getTreeMeshNames(void) const
    {
        // Tree Mesh may name several meshes, e.g. "tree_jng1.mesh;tree_jng2.mesh;tree_jng2g.mesh". Each tree picks one of them at random
        // (deterministic per tree). A single name behaves exactly as before.
        std::vector<Ogre::String> meshNames;
        const Ogre::StringVector parts = Ogre::StringUtil::split(this->treeMeshName->getString(), ";,");
        for (Ogre::String part : parts)
        {
            Ogre::StringUtil::trim(part);
            if (false == part.empty())
            {
                meshNames.push_back(part);
            }
        }
        return meshNames;
    }

    bool ProceduralPlatformComponent::prepareSwayingTreeMeshes(void)
    {
        //  RUNS ON RENDER THREAD!
        //
        // One prepared mesh per entry of the Tree Mesh list. The vector keeps the list's indices, so TreePlacement::meshIndex addresses it
        // directly; a source that could not be prepared leaves an empty name and its trees are skipped.
        if (false == this->preparedTreeMeshNames.empty())
        {
            // Already prepared for the current settings.
            for (const Ogre::String& name : this->preparedTreeMeshNames)
            {
                if (false == name.empty())
                {
                    return true;
                }
            }
            return false;
        }

        const std::vector<Ogre::String> sourceMeshNames = this->getTreeMeshNames();
        if (true == sourceMeshNames.empty())
        {
            return false;
        }

        bool anyPrepared = false;
        for (size_t i = 0u; i < sourceMeshNames.size(); ++i)
        {
            const Ogre::String targetMeshName = "PlatformTree_GO" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_M" + Ogre::StringConverter::toString(static_cast<unsigned int>(i));
            if (true == this->prepareSwayingTreeMesh(sourceMeshNames[i], targetMeshName))
            {
                this->preparedTreeMeshNames.push_back(targetMeshName);
                anyPrepared = true;
            }
            else
            {
                this->preparedTreeMeshNames.push_back(Ogre::String());
            }
        }

        return anyPrepared;
    }

    void ProceduralPlatformComponent::createTreeCells(const std::map<int, std::vector<TreePlacement>>& cells)
    {
        //  RUNS ON RENDER THREAD!
        if (true == cells.empty())
        {
            return;
        }

        if (false == this->prepareSwayingTreeMeshes())
        {
            return;
        }

        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

        const bool parentIsStatic = this->gameObjectPtr->getSceneNode()->isStatic();
        Ogre::SceneMemoryMgrTypes memoryType = Ogre::SCENE_DYNAMIC;
        if (true == parentIsStatic)
        {
            memoryType = Ogre::SCENE_STATIC;
        }

        // Resolve every prepared mesh and its Swaying datablock per leaf submesh once, then apply them to every instance.
        std::vector<Ogre::MeshPtr> treeMeshes(this->preparedTreeMeshNames.size());
        std::vector<std::vector<Ogre::HlmsDatablock*>> subMeshDatablocks(this->preparedTreeMeshNames.size());

        for (size_t meshIdx = 0u; meshIdx < this->preparedTreeMeshNames.size(); ++meshIdx)
        {
            if (true == this->preparedTreeMeshNames[meshIdx].empty())
            {
                continue;
            }

            Ogre::MeshPtr treeMesh = Ogre::MeshManager::getSingleton().getByName(this->preparedTreeMeshNames[meshIdx], Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME).staticCast<Ogre::Mesh>();
            if (treeMesh.isNull())
            {
                continue;
            }

            treeMeshes[meshIdx] = treeMesh;
            subMeshDatablocks[meshIdx].resize(treeMesh->getNumSubMeshes(), nullptr);

            for (size_t smIdx = 0u; smIdx < treeMesh->getNumSubMeshes(); ++smIdx)
            {
                Ogre::HlmsDatablock* originalDatablock = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(treeMesh->getSubMesh(smIdx)->mMaterialName);
                if (nullptr == originalDatablock)
                {
                    continue;
                }

                if (true == this->isLeavesSubMesh(originalDatablock))
                {
                    Ogre::HlmsDatablock* swayingDatablock = this->resolveSwayingLeavesDatablock(originalDatablock);
                    if (nullptr != swayingDatablock)
                    {
                        subMeshDatablocks[meshIdx][smIdx] = swayingDatablock;
                    }
                }
            }
        }

        size_t createdCount = 0u;

        for (const auto& cellEntry : cells)
        {
            for (const TreePlacement& placement : cellEntry.second)
            {
                if (placement.meshIndex >= treeMeshes.size() || true == treeMeshes[placement.meshIndex].isNull())
                {
                    continue;
                }

                Ogre::Item* treeItem = sceneManager->createItem(treeMeshes[placement.meshIndex], memoryType);
                treeItem->setName("PlatformTreeItem_GO" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_T" + Ogre::StringConverter::toString(static_cast<unsigned int>(placement.treeIndex)));

                const std::vector<Ogre::HlmsDatablock*>& datablocks = subMeshDatablocks[placement.meshIndex];
                for (size_t smIdx = 0u; smIdx < treeItem->getNumSubItems() && smIdx < datablocks.size(); ++smIdx)
                {
                    if (nullptr != datablocks[smIdx])
                    {
                        treeItem->getSubItem(smIdx)->setDatablock(datablocks[smIdx]);
                    }
                }

                treeItem->setQueryFlags(this->gameObjectPtr->getCategoryId());

                Ogre::SceneNode* treeNode = this->gameObjectPtr->getSceneNode()->createChildSceneNode(memoryType);
                treeNode->setPosition(placement.position);
                // Upright in world space, per the design decision: a tree is not oriented to the
                // surface the way grass is. On a wall or the underside of a loop, a
                // surface-aligned tree would grow sideways or hang downwards, which reads as
                // broken rather than stylised. Only the spin about the trunk axis is randomised,
                // so repeated instances of one mesh do not look copy-pasted.
                treeNode->setOrientation(Ogre::Quaternion(Ogre::Radian(placement.yaw), Ogre::Vector3::UNIT_Y));
                treeNode->setScale(Ogre::Vector3(placement.scale, placement.scale, placement.scale));
                treeNode->attachObject(treeItem);
                treeItem->setCastShadows(false);

                if (Ogre::SCENE_STATIC == memoryType)
                {
                    sceneManager->notifyStaticAabbDirty(treeItem);
                }

                this->treeItems.push_back(treeItem);
                this->treeNodes.push_back(treeNode);
                this->treeCellKeys.push_back(cellEntry.first);
                ++createdCount;
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Trees: " + Ogre::StringConverter::toString(static_cast<unsigned int>(createdCount)) + " created in " +
                                                                               Ogre::StringConverter::toString(static_cast<unsigned int>(cells.size())) + " cells, " +
                                                                               Ogre::StringConverter::toString(static_cast<unsigned int>(this->treeItems.size())) + " total, meshes '" + this->treeMeshName->getString() + "'.");
    }

    void ProceduralPlatformComponent::destroyTreeCells(const std::vector<int>& cellKeys)
    {
        //  RUNS ON RENDER THREAD!
        if (true == cellKeys.empty() || true == this->treeItems.empty())
        {
            return;
        }

        const std::set<int> keySet(cellKeys.begin(), cellKeys.end());
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

        // Backwards, so erasing does not shift the entries still to be visited. The prepared meshes stay, other cells still use them.
        for (size_t n = this->treeItems.size(); n > 0u; --n)
        {
            const size_t i = n - 1u;
            if (keySet.end() == keySet.find(this->treeCellKeys[i]))
            {
                continue;
            }

            if (nullptr != this->treeNodes[i])
            {
                this->treeNodes[i]->detachAllObjects();
                NOWA::GraphicsModule::getInstance()->removeTrackedNode(this->treeNodes[i]);
                sceneManager->destroySceneNode(this->treeNodes[i]);
            }

            if (nullptr != this->treeItems[i])
            {
                sceneManager->destroyItem(this->treeItems[i]);
            }

            this->treeItems.erase(this->treeItems.begin() + i);
            this->treeNodes.erase(this->treeNodes.begin() + i);
            this->treeCellKeys.erase(this->treeCellKeys.begin() + i);
        }
    }

    void ProceduralPlatformComponent::destroyTreeItems(void)
    {
        //  RUNS ON RENDER THREAD!
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

        for (size_t i = 0; i < this->treeItems.size(); ++i)
        {
            if (nullptr != this->treeNodes[i])
            {
                this->treeNodes[i]->detachAllObjects();
                NOWA::GraphicsModule::getInstance()->removeTrackedNode(this->treeNodes[i]);
                sceneManager->destroySceneNode(this->treeNodes[i]);
                this->treeNodes[i] = nullptr;
            }

            if (nullptr != this->treeItems[i])
            {
                sceneManager->destroyItem(this->treeItems[i]);
                this->treeItems[i] = nullptr;
            }
        }

        this->treeItems.clear();
        this->treeNodes.clear();
        this->treeCellKeys.clear();

        // The prepared meshes are shared by every instance, so they can only go once they are all
        // destroyed. Dropping them here rather than keeping them cached means a changed Tree Mesh or
        // Branch Clusters value takes effect on the next regenerate.
        for (const Ogre::String& preparedName : this->preparedTreeMeshNames)
        {
            if (true == preparedName.empty())
            {
                continue;
            }

            Ogre::ResourcePtr preparedMesh = Ogre::MeshManager::getSingleton().getByName(preparedName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
            if (false == preparedMesh.isNull())
            {
                Ogre::MeshManager::getSingleton().remove(preparedMesh->getHandle());
            }
        }
        this->preparedTreeMeshNames.clear();
    }

    void ProceduralPlatformComponent::buildStreamCells(void)
    {
        // LOGIC THREAD. Splits the surface into 10 m cells along the path (the same cells the grass always used) and computes, per cell,
        // the grass frames, the tree placements and the x/y bounds used for the camera distance. Everything is deterministic, so a cell
        // that is unloaded and loaded again looks exactly the same.
        const Ogre::Real cellSize = 10.0f;
        // Bounds are grown by this much (mesh-local), so a tree crown or blade that sticks out of its cell does not pop in at the edge.
        const Ogre::Real boundsMargin = 5.0f;

        this->grassCellFrames.clear();
        this->treePlacements.clear();
        this->cellBounds.clear();

        auto growBounds = [this, boundsMargin](int cellKey, const Ogre::Vector3& position)
        {
            auto it = this->cellBounds.find(cellKey);
            if (this->cellBounds.end() == it)
            {
                CellBounds bounds;
                bounds.minimum = Ogre::Vector2(position.x - boundsMargin, position.y - boundsMargin);
                bounds.maximum = Ogre::Vector2(position.x + boundsMargin, position.y + boundsMargin);
                this->cellBounds.emplace(cellKey, bounds);
            }
            else
            {
                it->second.minimum.makeFloor(Ogre::Vector2(position.x - boundsMargin, position.y - boundsMargin));
                it->second.maximum.makeCeil(Ogre::Vector2(position.x + boundsMargin, position.y + boundsMargin));
            }
        };

        // Grass cells
        {
            Ogre::Real walked = 0.0f;
            for (const PlatformSurfaceFrame& frame : this->surfaceFrames)
            {
                const int cellKey = static_cast<int>(std::floor(walked / cellSize));
                this->grassCellFrames[cellKey].push_back(frame);
                growBounds(cellKey, frame.position);
                walked += frame.spanAlong;
            }
        }

        // Tree placements
        const std::vector<Ogre::String> meshNames = this->getTreeMeshNames();
        if (true == meshNames.empty())
        {
            return;
        }

        const Ogre::Real spacing = std::max(0.5f, this->treeSpacing->getReal());
        const Ogre::Real scale = this->treeScale->getReal();
        const Ogre::Real scaleVariation = Ogre::Math::Clamp(this->treeScaleVariation->getReal(), 0.0f, 0.95f);
        const Ogre::Real depth = this->platformDepth->getReal();
        const Ogre::Real zStart = this->treeZStart->getReal();

        // 'Tree Gaps X' are world x ranges, the placements are mesh-local: the transform of the GameObject (logic thread values).
        const Ogre::Vector3 objectPosition = this->gameObjectPtr->getPosition();
        const Ogre::Quaternion objectOrientation = this->gameObjectPtr->getOrientation();
        const Ogre::Vector3 objectScale = this->gameObjectPtr->getScale();

        // Walk the path and drop a tree every 'spacing' meters. Distance-based rather than
        // per-frame, so the tree count follows the platform's real length instead of its
        // Curve Subdivisions setting.
        Ogre::Real walked = 0.0f;
        Ogre::Real nextTreeAt = spacing * 0.5f;
        size_t treeIndex = 0u;

        for (const PlatformSurfaceFrame& frame : this->surfaceFrames)
        {
            const Ogre::Real frameStart = walked;
            walked += frame.spanAlong;

            while (nextTreeAt >= frameStart && nextTreeAt < walked)
            {
                const Ogre::Real t = (nextTreeAt - frameStart) / std::max(0.001f, frame.spanAlong);
                const int cellKey = static_cast<int>(std::floor(nextTreeAt / cellSize));
                nextTreeAt += spacing;

                // Deterministic per-tree jitter, same idea as the grass scatter: no per-instance
                // state is stored, yet a rebuild reproduces the identical layout.
                const Ogre::Real seed = frame.position.x * 71.3f + frame.position.y * 37.9f + static_cast<Ogre::Real>(treeIndex) * 91.7f;
                const Ogre::Real r0 = std::fmod(std::abs(std::sin(seed) * 43758.5453f), 1.0f);
                const Ogre::Real r1 = std::fmod(std::abs(std::sin(seed * 1.7f + 11.3f) * 24634.6345f), 1.0f);
                const Ogre::Real r2 = std::fmod(std::abs(std::sin(seed * 2.9f + 5.1f) * 31871.2719f), 1.0f);
                const Ogre::Real r3 = std::fmod(std::abs(std::sin(seed * 3.7f + 2.3f) * 17293.4471f), 1.0f);

                // ── The Z window ─────────────────────────────────────────────────
                // The camera looks along -Z, so +Z is the side FACING the player - exactly the running lane that has to stay clear.
                // The window runs from the Tree Z Start line towards -Z, i.e. away from the camera, and everything between that line
                // and the front edge is left free. The frame's own Z is the centre of the slab at that point (it carries the depth
                // ramp from the U / SHIFT+U nudge), so the window is expressed relative to it rather than in absolute local Z.
                const Ogre::Real zBackEdge = frame.position.z - depth * 0.5f;
                const Ogre::Real zStartLine = frame.position.z - zStart;
                if (zStartLine <= zBackEdge)
                {
                    // The window is empty - Tree Z Start reaches the back edge or beyond. Nothing
                    // to place, and nothing wrong with that; it is how the user switches trees off
                    // for a stretch without disabling them entirely.
                    ++treeIndex;
                    continue;
                }

                TreePlacement placement;
                placement.position = frame.position + frame.tangent * ((t - 0.5f) * frame.spanAlong);
                placement.position.z = zBackEdge + r0 * (zStartLine - zBackEdge);
                placement.yaw = r1 * Ogre::Math::TWO_PI;
                placement.scale = scale * (1.0f + (r2 * 2.0f - 1.0f) * scaleVariation);
                placement.meshIndex = std::min(static_cast<size_t>(r3 * static_cast<Ogre::Real>(meshNames.size())), meshNames.size() - 1u);
                placement.treeIndex = treeIndex;

                // No tree inside a gap (the trunk position; a wide crown may still reach a bit into it, so make the gap wide enough).
                bool inGap = false;
                if (false == this->treeGapRanges.empty())
                {
                    const Ogre::Real worldX = (objectPosition + objectOrientation * (placement.position * objectScale)).x;
                    for (const auto& gap : this->treeGapRanges)
                    {
                        if (worldX >= gap.first && worldX <= gap.second)
                        {
                            inGap = true;
                            break;
                        }
                    }
                }
                if (true == inGap)
                {
                    ++treeIndex;
                    continue;
                }

                this->treePlacements[cellKey].push_back(placement);
                growBounds(cellKey, placement.position);

                ++treeIndex;
            }
        }
    }

    bool ProceduralPlatformComponent::isStreaming(void) const
    {
        // In the editor everything stays visible while building; streaming only runs in the game and while the simulation runs.
        return this->streamDistance->getReal() > 0.0f && (true == this->streamingActive || true == Core::getSingletonPtr()->getIsGame());
    }

    void ProceduralPlatformComponent::collectWantedCells(std::set<int>& outWanted, Ogre::Real extraDistance) const
    {
        // LOGIC THREAD
        outWanted.clear();

        if (false == this->isStreaming())
        {
            for (const auto& entry : this->cellBounds)
            {
                outWanted.insert(entry.first);
            }
            return;
        }

        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        if (nullptr == camera)
        {
            // No camera yet (scene still loading): nothing is wanted, updateStreaming loads the cells as soon as there is one.
            return;
        }

        // Camera into mesh-local space. The GameObject's own transform is used (logic thread values), never the scene node's derived one.
        const Ogre::Vector3 objectScale = this->gameObjectPtr->getScale();
        const Ogre::Vector3 relative = this->gameObjectPtr->getOrientation().Inverse() * (camera->getPosition() - this->gameObjectPtr->getPosition());
        const Ogre::Vector2 cameraLocal(relative.x / std::max(0.0001f, objectScale.x), relative.y / std::max(0.0001f, objectScale.y));

        const Ogre::Real distance = (this->streamDistance->getReal() + extraDistance) / std::max(0.0001f, objectScale.x);
        const Ogre::Real squaredDistance = distance * distance;

        for (const auto& entry : this->cellBounds)
        {
            const CellBounds& bounds = entry.second;
            const Ogre::Real dx = std::max(std::max(bounds.minimum.x - cameraLocal.x, 0.0f), cameraLocal.x - bounds.maximum.x);
            const Ogre::Real dy = std::max(std::max(bounds.minimum.y - cameraLocal.y, 0.0f), cameraLocal.y - bounds.maximum.y);

            if (dx * dx + dy * dy <= squaredDistance)
            {
                outWanted.insert(entry.first);
            }
        }
    }

    void ProceduralPlatformComponent::updateStreaming(Ogre::Real dt)
    {
        // LOGIC THREAD. Every 0.2 s: cells closer than Stream Distance are loaded, cells further away than Stream Distance + 8 m are unloaded
        // (the gap stops a cell at the border from flickering in and out). The render work runs as ONE asynchronous command with copied data,
        // so the logic thread never waits for it. The render queue is FIFO, so it always runs before a later regenerate's enqueueAndWait.
        if (false == this->isStreaming())
        {
            return;
        }

        this->streamTimer -= dt;
        if (this->streamTimer > 0.0f)
        {
            return;
        }
        this->streamTimer = 0.2f;

        std::set<int> loadWanted;
        this->collectWantedCells(loadWanted, 0.0f);
        std::set<int> keepWanted;
        this->collectWantedCells(keepWanted, 8.0f);

        std::map<int, std::vector<PlatformSurfaceFrame>> grassToCreate;
        std::vector<int> grassToDestroy;
        std::map<int, std::vector<TreePlacement>> treesToCreate;
        std::vector<int> treesToDestroy;

        const bool grassEnabled = this->useGrass->getBool();
        const bool treesEnabled = this->useTrees->getBool();

        for (int cellKey : loadWanted)
        {
            if (true == grassEnabled && this->grassLoadedKeys.end() == this->grassLoadedKeys.find(cellKey))
            {
                auto it = this->grassCellFrames.find(cellKey);
                if (this->grassCellFrames.end() != it)
                {
                    grassToCreate.emplace(cellKey, it->second);
                    this->grassLoadedKeys.insert(cellKey);
                }
            }

            if (true == treesEnabled && this->treeLoadedKeys.end() == this->treeLoadedKeys.find(cellKey))
            {
                auto it = this->treePlacements.find(cellKey);
                if (this->treePlacements.end() != it)
                {
                    treesToCreate.emplace(cellKey, it->second);
                    this->treeLoadedKeys.insert(cellKey);
                }
            }
        }

        for (auto it = this->grassLoadedKeys.begin(); it != this->grassLoadedKeys.end();)
        {
            if (keepWanted.end() == keepWanted.find(*it))
            {
                grassToDestroy.push_back(*it);
                it = this->grassLoadedKeys.erase(it);
            }
            else
            {
                ++it;
            }
        }

        for (auto it = this->treeLoadedKeys.begin(); it != this->treeLoadedKeys.end();)
        {
            if (keepWanted.end() == keepWanted.find(*it))
            {
                treesToDestroy.push_back(*it);
                it = this->treeLoadedKeys.erase(it);
            }
            else
            {
                ++it;
            }
        }

        if (true == grassToCreate.empty() && true == grassToDestroy.empty() && true == treesToCreate.empty() && true == treesToDestroy.empty())
        {
            return;
        }

        GraphicsModule::RenderCommand renderCommand = [this, grassToCreate, grassToDestroy, treesToCreate, treesToDestroy]()
        {
            this->destroyGrassCells(grassToDestroy);
            this->destroyTreeCells(treesToDestroy);
            this->createGrassCells(grassToCreate);
            this->createTreeCells(treesToCreate);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ProceduralPlatformComponent::updateStreaming");
    }

    void ProceduralPlatformComponent::regenerateTrees(void)
    {
        // Same scheduling rule as regenerateGrass: deliberately NOT called from rebuildMesh,
        // which runs on every preview frame while dragging. Rebuilding every tree instance per
        // mouse-move would be far worse than for grass, since each one is its own Item and node.
        //
        // With Stream Distance only the cells near the camera are created here, the rest follows in updateStreaming.
        this->buildStreamCells();

        std::map<int, std::vector<TreePlacement>> cells;
        if (true == this->useTrees->getBool())
        {
            std::set<int> wanted;
            this->collectWantedCells(wanted, 0.0f);
            for (int cellKey : wanted)
            {
                auto it = this->treePlacements.find(cellKey);
                if (this->treePlacements.end() != it)
                {
                    cells.emplace(cellKey, it->second);
                }
            }
        }

        this->treeLoadedKeys.clear();
        for (const auto& entry : cells)
        {
            this->treeLoadedKeys.insert(entry.first);
        }

        GraphicsModule::RenderCommand renderCommand = [this, cells]()
        {
            this->destroyTreeItems();
            this->createTreeCells(cells);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformComponent::regenerateTrees");
    }

    void ProceduralPlatformComponent::regenerateGrass(void)
    {
        // The one entry point for "the grass is out of date". Deliberately NOT called from
        // rebuildMesh: that runs on every preview frame while dragging, and destroying and
        // rebuilding every VAO in the chain per mouse-move would stall the editor on a
        // loop-sized platform. rebuildMesh only refills surfaceFrames (via
        // generatePlatformBox -> collectSurfaceFrames); this turns them into Items, and is
        // called from the points where the platform has actually settled: a confirmed
        // segment, a delete, a depth nudge, an attribute change.
        //
        // With Stream Distance only the cells near the camera are created here, the rest follows in updateStreaming.
        this->buildStreamCells();

        std::map<int, std::vector<PlatformSurfaceFrame>> cells;
        if (true == this->useGrass->getBool())
        {
            std::set<int> wanted;
            this->collectWantedCells(wanted, 0.0f);
            for (int cellKey : wanted)
            {
                auto it = this->grassCellFrames.find(cellKey);
                if (this->grassCellFrames.end() != it)
                {
                    cells.emplace(cellKey, it->second);
                }
            }
        }

        this->grassLoadedKeys.clear();
        for (const auto& entry : cells)
        {
            this->grassLoadedKeys.insert(entry.first);
        }

        GraphicsModule::RenderCommand renderCommand = [this, cells]()
        {
            this->destroyGrassItems();
            this->createGrassCells(cells);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformComponent::regenerateGrass");
    }

    void ProceduralPlatformComponent::generatePlatformBox(const std::vector<PlatformControlPoint>& points, Ogre::Real topBevel, Ogre::Real rimHeight, bool skipFrontCap, bool skipBackCap)
    {
        if (points.size() < 2)
        {
            return;
        }

        // BUGFIX: reads g_platformRunDepthOverride first - see its declaration up in the
        // anonymous namespace near pathDistance2D for why. -1 (the sentinel) means "no
        // override", i.e. every normal call behaves exactly as before.
        const Ogre::Real depth = (g_platformRunDepthOverride > 0.0f) ? g_platformRunDepthOverride : this->platformDepth->getReal();
        const Ogre::Real height = this->platformHeight->getReal();
        // ── Per-point depth offset ───────────────────────────────────────────────────────
        // The slab's centre in Z is no longer one constant for the whole run: every control
        // point carries its own offset in position.z, and rebuildMesh ramps that value
        // smoothly along the chain. Sweeping it is what turns a self-crossing loop into a
        // gentle helix, so the two lanes pass each other without ever colliding and WITHOUT a
        // step anywhere.
        //
        // Everything downstream just needs the four Z constants evaluated per point instead
        // of once, hence these accessors. A quad spanning points i and i+1 takes each corner's
        // Z from that corner's own index.
        auto zFrontAt = [&points, depth](size_t i)
        {
            return points[i].position.z - depth * 0.5f;
        };
        auto zBackAt = [&points, depth](size_t i)
        {
            return points[i].position.z + depth * 0.5f;
        };

        const Ogre::Vector2 surfUV = this->surfaceUVTiling->getVector2();
        const Ogre::Vector2 groundUV = this->groundUVTiling->getVector2();

        const Ogre::Real bevel = Ogre::Math::Clamp(topBevel, 0.0f, std::min(depth, height) * 0.45f);
        const Ogre::Real rim = Ogre::Math::Clamp(rimHeight, 0.0f, height * 0.3f);
        const Ogre::Real rimBand = std::min(depth * 0.15f, 0.3f);

        auto topZFrontAt = [&zFrontAt, bevel](size_t i)
        {
            return zFrontAt(i) + bevel;
        };
        auto topZBackAt = [&zBackAt, bevel](size_t i)
        {
            return zBackAt(i) - bevel;
        };
        auto midZFrontAt = [&topZFrontAt, rimBand](size_t i)
        {
            return topZFrontAt(i) + rimBand;
        };
        auto midZBackAt = [&topZBackAt, rimBand](size_t i)
        {
            return topZBackAt(i) - rimBand;
        };

        // ── BUGFIX: mitered (perpendicular-to-path) extrusion instead of straight down ────
        // The slab used to be extruded straight down (-Y) by platformHeight: the bottom of a
        // point at (x, h) was simply (x, h - height). That is exact for a horizontal platform,
        // but the PERPENDICULAR thickness it produces is height * |upNormal.y| - so it shrinks
        // as the path steepens and collapses to ZERO for a vertical segment. Top and bottom
        // face then land on the same plane x = const and the whole segment renders as a
        // paper-thin blade with no thickness at all (the "completely flat" vertical pull the
        // user reported, and the same in the drag preview, which goes through this function
        // via generateStraightPlatform).
        //
        // The slab is now offset along the path NORMAL instead, so its thickness is
        // platformHeight measured perpendicular to the path at every angle - a vertical pull
        // becomes a proper wall of thickness platformHeight in X. For a horizontal platform
        // the normal IS -Y, so that case is bit-for-bit what it was before.
        //
        // NOTE on the older REVERTED note that used to sit here: a mitered extrusion was tried
        // once before and reverted, because generateJunctionPatch's bottom fan still assumed
        // straight-down extrusion and an arm's mitered bottom edge no longer lined up with the
        // junction's own bottom geometry. That reason is gone - junctions build no geometry at
        // all any more (see generateJunctionPatch), arms simply interpenetrate, so there is
        // nothing left for the bottom edge to line up WITH.
        //
        // Two passes: per-segment normals first (with the existing orientation-continuity
        // rules), then per-VERTEX normals as the average of the two adjacent segment normals.
        // Using a shared per-vertex normal is what keeps the bottom edges of two neighbouring
        // segments meeting exactly at their common point instead of tearing open at every
        // bend. The 1/cos(halfAngle) miter extension keeps the thickness uniform through a
        // bend; it is clamped so a sharp corner cannot blow the bottom edge out to infinity
        // (genuine reversals never reach here anyway - rebuildMesh already splits the chain
        // into monotonic runs before calling this).
        const size_t numPoints = points.size();
        const size_t numSegments = numPoints - 1;

        // ── BUGFIX: ONE side decision for the whole path, not one per segment ────────────
        // The previous rule decided each segment's orientation independently: flip the raw
        // normal so it points up whenever "up" was a meaningful tie-break (|n.y| > 0.3), fall
        // back to continuity with the previous segment otherwise. That is a road rule - a
        // road surface always faces up, so per-segment "prefer up" is not just safe there but
        // exactly right. A platform path is free in 2D, and the rule breaks in two ways the
        // user hit:
        //
        //   - Looping. Going all the way around, the raw normal rotates through a full 360
        //     degrees, so "always point up" forces a FLIP as the path passes through
        //     horizontal at the top of the loop. The slab turns inside out there (grass
        //     stubbornly staying up instead of following the surface round), and the
        //     discontinuity tears a hole at the flip point.
        //
        //   - A vertical leg meeting a horizontal one. The vertical segment's side was picked
        //     by the near-vertical fallback while the horizontal one's was forced up, and the
        //     two landed on OPPOSITE sides of the path. The corner miter then bridged the
        //     wrong pair of edges, chamfering the outer corner away instead of squaring it -
        //     the notch out of the L. Continuity alone cannot repair this: at a 90 degree turn
        //     the dot product between the two normals is exactly zero, so it carries no
        //     information about which side to stay on.
        //
        // What actually has to stay constant along a path is the SIDE - left or right of the
        // direction of travel - and that is a single decision, not a per-segment one. The raw
        // 90-degree rotation below is always the left side, so all that is needed is one
        // global flag. It is chosen from the most horizontal segment in the path, where "the
        // surface should face up" is most meaningful, and only falls back to an X-based
        // tie-break if the entire path is near-vertical.
        //
        // For an ordinary near-horizontal chain this reproduces the old behaviour exactly. For
        // a loop it means the walkable surface follows the curve all the way round and ends up
        // facing the loop's interior, which is what a loop-the-loop needs - and it comes out
        // right whether the loop was drawn clockwise or counter-clockwise, because reversing
        // the drawing direction also reverses which side the interior is on. A genuine hairpin
        // is unaffected: rebuildMesh has already cut the chain into separate runs there, and
        // each run makes its own side decision, so the material still stays below on both legs.
        std::vector<Ogre::Vector2> segmentNormals(numSegments, Ogre::Vector2(0.0f, 1.0f));
        {
            // Raw left-hand normal per segment - a plain 90 degree rotation of the tangent,
            // with no orientation decision applied yet.
            std::vector<Ogre::Vector2> rawNormals(numSegments, Ogre::Vector2(0.0f, 1.0f));
            for (size_t i = 0; i < numSegments; ++i)
            {
                const Ogre::Real dx = points[i + 1].position.x - points[i].position.x;
                const Ogre::Real dh = points[i + 1].smoothedHeight - points[i].smoothedHeight;

                Ogre::Vector2 n(-dh, dx);
                if (n.squaredLength() > 1e-8f)
                {
                    n.normalise();
                    rawNormals[i] = n;
                }
                else if (i > 0)
                {
                    // Degenerate zero-length segment - carry the previous one forward.
                    rawNormals[i] = rawNormals[i - 1];
                }
            }

            bool flipSide = false;
            bool sideDecided = false;
            for (size_t i = 0; i < numSegments; ++i)
            {
                if (std::abs(rawNormals[i].y) > 0.3f)
                {
                    flipSide = (rawNormals[i].y < 0.0f);
                    sideDecided = true;
                    break;
                }
            }

            if (false == sideDecided)
            {
                // Every segment is near-vertical, so "up" says nothing. Pick a stable side by
                // X instead, so a wall pulled straight up and one pulled straight down get
                // their body on the same side rather than flipping on float noise in a
                // near-zero .y.
                flipSide = (rawNormals.front().x < 0.0f);
            }

            for (size_t i = 0; i < numSegments; ++i)
            {
                if (true == flipSide)
                {
                    segmentNormals[i] = -rawNormals[i];
                }
                else
                {
                    segmentNormals[i] = rawNormals[i];
                }
            }
        }

        // Per-vertex geometry: the top point as authored, plus the down direction, the mitered
        // bottom point, the chamfer point and the raised-rim point derived from it. Everything
        // in the sweep below is expressed through these, so no piece of the cross-section can
        // disagree with another about where "down" is.
        std::vector<Ogre::Vector2> topPoints(numPoints);
        std::vector<Ogre::Vector2> downDirs(numPoints);
        std::vector<Ogre::Vector2> bottomPoints(numPoints);
        std::vector<Ogre::Vector2> bevelPoints(numPoints);
        std::vector<Ogre::Vector2> rimPoints(numPoints);
        for (size_t i = 0; i < numPoints; ++i)
        {
            Ogre::Vector2 vertexNormal;
            if (0 == i)
            {
                vertexNormal = segmentNormals.front();
            }
            else if (i + 1 == numPoints)
            {
                vertexNormal = segmentNormals.back();
            }
            else
            {
                vertexNormal = segmentNormals[i - 1] + segmentNormals[i];
                if (vertexNormal.squaredLength() > 1e-8f)
                {
                    vertexNormal.normalise();
                }
                else
                {
                    vertexNormal = segmentNormals[i];
                }
            }

            size_t adjacentSegment = i;
            if (i + 1 == numPoints)
            {
                adjacentSegment = numSegments - 1;
            }
            const Ogre::Real cosHalfAngle = std::max(0.35f, vertexNormal.dotProduct(segmentNormals[adjacentSegment]));
            const Ogre::Real miterFactor = 1.0f / cosHalfAngle;
            const Ogre::Real thickness = height * miterFactor;

            topPoints[i] = Ogre::Vector2(points[i].position.x, points[i].smoothedHeight);
            downDirs[i] = -vertexNormal;
            bottomPoints[i] = topPoints[i] + downDirs[i] * thickness;
            // The chamfer and the raised rim get the same miter extension as the slab itself.
            // They are widths measured PERPENDICULAR to the surface, so at a sharp corner an
            // unscaled offset along the (averaged) corner direction would cover less
            // perpendicular distance than it does mid-run - the grass strip visibly pinching
            // in exactly where the corner is. Both stay below thickness: bevel is clamped to
            // 0.45 * height and rim to 0.3 * height, and all three scale by the same factor.
            bevelPoints[i] = topPoints[i] + downDirs[i] * (bevel * miterFactor);
            rimPoints[i] = topPoints[i] - downDirs[i] * (rim * miterFactor);

            // Keep Ground: the body goes straight down to the level's bottom border. Platform Height stays the minimum thickness, so a
            // platform below the border (or just above it) still gets a body.
            if (true == g_platformKeepGround)
            {
                const Ogre::Real minimumBottom = std::min(topPoints[i].y, bevelPoints[i].y) - height;
                bottomPoints[i] = Ogre::Vector2(topPoints[i].x, std::min(g_platformGroundLocalY, minimumBottom));
            }
        }

        auto toWorld = [](const Ogre::Vector2& xy, Ogre::Real z)
        {
            return Ogre::Vector3(xy.x, xy.y, z);
        };

        // Grass rides on the walkable surface, so it is collected here rather than
        // recomputed elsewhere: topPoints and downDirs are exactly the surface position and
        // (negated) surface normal the sweep is about to extrude, already mitered, already
        // side-consistent. Anything that derived them independently would drift from the
        // geometry the blades are supposed to sit on.
        //
        // BUGFIX: this used to be gated on Use Grass. That made toggling the attribute a
        // no-op in one direction: with Use Grass off, rebuildMesh collected no frames, so
        // switching it on later gave regenerateGrass an empty list and nothing appeared -
        // which is why hardcoding the Variant's default to true "fixed" it (the very first
        // rebuild then happened to collect). Frames are cheap - a handful of structs per path
        // segment, against the thousands of vertices being written right next to them - so
        // they are always collected, and Use Grass decides only whether they become Items.
        if (true == g_platformCollectSurfaceFrames)
        {
            this->collectSurfaceFrames(points, topPoints, downDirs, depth);
        }

        for (size_t i = 0; i + 1 < numPoints; ++i)
        {
            const Ogre::Real u0s = points[i].distFromStart * surfUV.x;
            const Ogre::Real u1s = points[i + 1].distFromStart * surfUV.x;
            const Ogre::Real u0g = points[i].distFromStart * groundUV.x;
            const Ogre::Real u1g = points[i + 1].distFromStart * groundUV.x;

            const Ogre::Vector3 upNormal(segmentNormals[i].x, segmentNormals[i].y, 0.0f);

            if (rim > 0.0f && depth > rimBand * 2.5f)
            {
                // ── 3-band top: raised rim strip along each Z edge, flat middle (Metal) ──
                this->addPlatformQuad(toWorld(topPoints[i], midZFrontAt(i)), toWorld(topPoints[i + 1], midZFrontAt(i + 1)), toWorld(topPoints[i + 1], midZBackAt(i + 1)), toWorld(topPoints[i], midZBackAt(i)), upNormal, u0s, u1s, 0.0f, surfUV.y,
                    PlatformMeshBuffer::SURFACE);

                this->addPlatformQuad(toWorld(topPoints[i], topZFrontAt(i)), toWorld(topPoints[i + 1], topZFrontAt(i + 1)), toWorld(rimPoints[i + 1], topZFrontAt(i + 1)), toWorld(rimPoints[i], topZFrontAt(i)), Ogre::Vector3(0.0f, 0.0f, -1.0f), u0s,
                    u1s, 0.0f, 1.0f, PlatformMeshBuffer::SURFACE);
                this->addPlatformQuad(toWorld(rimPoints[i], topZFrontAt(i)), toWorld(rimPoints[i + 1], topZFrontAt(i + 1)), toWorld(rimPoints[i + 1], midZFrontAt(i + 1)), toWorld(rimPoints[i], midZFrontAt(i)), upNormal, u0s, u1s, 0.0f, 1.0f,
                    PlatformMeshBuffer::SURFACE);
                this->addPlatformQuad(toWorld(rimPoints[i + 1], midZFrontAt(i + 1)), toWorld(rimPoints[i], midZFrontAt(i)), toWorld(topPoints[i], midZFrontAt(i)), toWorld(topPoints[i + 1], midZFrontAt(i + 1)), Ogre::Vector3(0.0f, 0.0f, 1.0f), u0s,
                    u1s, 0.0f, 1.0f, PlatformMeshBuffer::SURFACE);

                this->addPlatformQuad(toWorld(topPoints[i + 1], topZBackAt(i + 1)), toWorld(topPoints[i], topZBackAt(i)), toWorld(rimPoints[i], topZBackAt(i)), toWorld(rimPoints[i + 1], topZBackAt(i + 1)), Ogre::Vector3(0.0f, 0.0f, 1.0f), u0s, u1s,
                    0.0f, 1.0f, PlatformMeshBuffer::SURFACE);
                this->addPlatformQuad(toWorld(rimPoints[i + 1], topZBackAt(i + 1)), toWorld(rimPoints[i], topZBackAt(i)), toWorld(rimPoints[i], midZBackAt(i)), toWorld(rimPoints[i + 1], midZBackAt(i + 1)), upNormal, u0s, u1s, 0.0f, 1.0f,
                    PlatformMeshBuffer::SURFACE);
                this->addPlatformQuad(toWorld(rimPoints[i], midZBackAt(i)), toWorld(rimPoints[i + 1], midZBackAt(i + 1)), toWorld(topPoints[i + 1], midZBackAt(i + 1)), toWorld(topPoints[i], midZBackAt(i)), Ogre::Vector3(0.0f, 0.0f, -1.0f), u0s, u1s,
                    0.0f, 1.0f, PlatformMeshBuffer::SURFACE);
            }
            else
            {
                // ── Plain flat top surface ───────────────────────────────────────────
                this->addPlatformQuad(toWorld(topPoints[i], topZFrontAt(i)), toWorld(topPoints[i + 1], topZFrontAt(i + 1)), toWorld(topPoints[i + 1], topZBackAt(i + 1)), toWorld(topPoints[i], topZBackAt(i)), upNormal, u0s, u1s, 0.0f, surfUV.y,
                    PlatformMeshBuffer::SURFACE);
            }

            // ── Bottom surface ───────────────────────────────────────────────────────
            // Keep Ground: the bottom lies flat on the border, so it faces straight down.
            const Ogre::Vector3 bottomNormal = (true == g_platformKeepGround) ? Ogre::Vector3::NEGATIVE_UNIT_Y : -upNormal;
            this->addPlatformQuad(toWorld(bottomPoints[i], zBackAt(i)), toWorld(bottomPoints[i + 1], zBackAt(i + 1)), toWorld(bottomPoints[i + 1], zFrontAt(i + 1)), toWorld(bottomPoints[i], zFrontAt(i)), bottomNormal, u0g, u1g, 0.0f, groundUV.y,
                PlatformMeshBuffer::GROUND);

            if (true == g_platformKeepGround)
            {
                // ── Keep Ground front and back walls ─────────────────────────────────
                // The wall can be many meters high. The normal walls stretch one texture over the whole wall, here u runs along the path and
                // v down from the top surface (both per meter, Ground UV Tiling), so the texture keeps its size however high the platform is.
                const Ogre::Vector2 uvBevelI(u0g, (topPoints[i].y - bevelPoints[i].y) * groundUV.y);
                const Ogre::Vector2 uvBottomI(u0g, (topPoints[i].y - bottomPoints[i].y) * groundUV.y);
                const Ogre::Vector2 uvBevelJ(u1g, (topPoints[i + 1].y - bevelPoints[i + 1].y) * groundUV.y);
                const Ogre::Vector2 uvBottomJ(u1g, (topPoints[i + 1].y - bottomPoints[i + 1].y) * groundUV.y);

                this->addPlatformQuadUV(toWorld(bevelPoints[i], zFrontAt(i)), toWorld(bottomPoints[i], zFrontAt(i)), toWorld(bottomPoints[i + 1], zFrontAt(i + 1)), toWorld(bevelPoints[i + 1], zFrontAt(i + 1)), Ogre::Vector3(0.0f, 0.0f, -1.0f),
                    uvBevelI, uvBottomI, uvBottomJ, uvBevelJ, PlatformMeshBuffer::GROUND);
                this->addPlatformQuadUV(toWorld(bevelPoints[i + 1], zBackAt(i + 1)), toWorld(bottomPoints[i + 1], zBackAt(i + 1)), toWorld(bottomPoints[i], zBackAt(i)), toWorld(bevelPoints[i], zBackAt(i)), Ogre::Vector3(0.0f, 0.0f, 1.0f), uvBevelJ,
                    uvBottomJ, uvBottomI, uvBevelI, PlatformMeshBuffer::GROUND);
            }
            else
            {
                // ── Front face ────────────────────────────────────────────────────────────
                // The shading normal stays (0,0,-1) rather than being tilted to follow the depth
                // ramp. The ramp spreads one platform depth over a whole chain, so its slope is a
                // couple of degrees at most - well under what any lighting difference would show,
                // and not worth recomputing a per-quad normal for.
                this->addPlatformQuad(toWorld(bevelPoints[i], zFrontAt(i)), toWorld(bottomPoints[i], zFrontAt(i)), toWorld(bottomPoints[i + 1], zFrontAt(i + 1)), toWorld(bevelPoints[i + 1], zFrontAt(i + 1)), Ogre::Vector3(0.0f, 0.0f, -1.0f), u0g,
                    u1g, 0.0f, groundUV.y, PlatformMeshBuffer::GROUND);

                // ── Back face ─────────────────────────────────────────────────────────────
                this->addPlatformQuad(toWorld(bevelPoints[i + 1], zBackAt(i + 1)), toWorld(bottomPoints[i + 1], zBackAt(i + 1)), toWorld(bottomPoints[i], zBackAt(i)), toWorld(bevelPoints[i], zBackAt(i)), Ogre::Vector3(0.0f, 0.0f, 1.0f), u0g, u1g,
                    0.0f, groundUV.y, PlatformMeshBuffer::GROUND);
            }

            // ── Chamfer bevel (Grass) ─────────────────────────────────────────────────
            if (bevel > 0.0f)
            {
                Ogre::Vector3 bevelFrontNormal = upNormal + Ogre::Vector3(0.0f, 0.0f, -1.0f);
                if (bevelFrontNormal.squaredLength() > 1e-8f)
                {
                    bevelFrontNormal.normalise();
                }
                else
                {
                    bevelFrontNormal = Ogre::Vector3(0.0f, 0.0f, -1.0f);
                }

                Ogre::Vector3 bevelBackNormal = upNormal + Ogre::Vector3(0.0f, 0.0f, 1.0f);
                if (bevelBackNormal.squaredLength() > 1e-8f)
                {
                    bevelBackNormal.normalise();
                }
                else
                {
                    bevelBackNormal = Ogre::Vector3(0.0f, 0.0f, 1.0f);
                }

                this->addPlatformQuad(toWorld(topPoints[i], topZFrontAt(i)), toWorld(topPoints[i + 1], topZFrontAt(i + 1)), toWorld(bevelPoints[i + 1], zFrontAt(i + 1)), toWorld(bevelPoints[i], zFrontAt(i)), bevelFrontNormal, u0s, u1s, 0.0f, 1.0f,
                    PlatformMeshBuffer::SURFACE);

                this->addPlatformQuad(toWorld(topPoints[i + 1], topZBackAt(i + 1)), toWorld(topPoints[i], topZBackAt(i)), toWorld(bevelPoints[i], zBackAt(i)), toWorld(bevelPoints[i + 1], zBackAt(i + 1)), bevelBackNormal, u0s, u1s, 0.0f, 1.0f,
                    PlatformMeshBuffer::SURFACE);
            }
        }

        // ── End caps ─────────────────────────────────────────────────────────
        // Drawn at every end that is not chained to a following run. Since the junction
        // architecture change (see generateJunctionPatch) this now also includes ends that
        // connect to a junction: nothing fills that opening any more, so the cap has to. The
        // overshoot applied in rebuildMesh buries such a cap inside the neighbouring arms'
        // solid volume, so it is never actually visible there.
        //
        // BUGFIX: this used to close the end with one flat rectangle spanning the full depth
        // at the un-beveled height (h), regardless of style. That is correct for the plain-box
        // styles (Wood/Stone/Ice), but for a beveled style (Grass) the real top surface chamfers
        // down to (h - bevel) at zFront/zBack - the flat rectangle stood taller than that
        // chamfer at both edges, so a thin ridge of the cap poked up past the real chamfered
        // corners right where the cap meets the top surface (and the analogous mismatch exists
        // for Metal's raised rim). Now the cap is built from the SAME cross-section outline the
        // sweep above uses at any x - plain rectangle / bevel hexagon / rim profile - just closed
        // off with a triangle fan instead of extruded, so it always sits flush with the real top
        // surface whichever style is active.
        //
        // BUGFIX (miter): the profile is no longer expressed in absolute Y. Each entry is now
        // (z, offsetAlongDown) - a distance measured from the top point along that end's own
        // down direction - so the cap follows the mitered cross-section instead of a flat slice
        // at constant X. For a horizontal platform down is -Y and this is identical to before;
        // for a vertical pull the cap correctly becomes a horizontal lid rather than collapsing
        // into the wall's own plane.
        // capZFront/capZBack are the cap's OWN depth range - the end point's per-point offset
        // widened by half the depth, exactly as the sweep does at any other index. They used
        // to be captured from the two run-wide constants, which no longer exist.
        auto addEndCap = [this, depth, bevel, rim, rimBand, groundUV](const Ogre::Vector2& capTop, const Ogre::Vector2& capDown, Ogre::Real capThickness, Ogre::Real zFront, Ogre::Real zBack, const Ogre::Vector3& outDir)
        {
            std::vector<Ogre::Vector2> profile;
            if (rim > 0.0f && depth > rimBand * 2.5f)
            {
                const Ogre::Real topZFront = zFront + bevel;
                const Ogre::Real topZBack = zBack - bevel;
                const Ogre::Real midZFront = topZFront + rimBand;
                const Ogre::Real midZBack = topZBack - rimBand;

                profile = {Ogre::Vector2(zFront, capThickness), Ogre::Vector2(zFront, bevel), Ogre::Vector2(topZFront, 0.0f), Ogre::Vector2(topZFront, -rim), Ogre::Vector2(midZFront, -rim), Ogre::Vector2(midZFront, 0.0f),
                    Ogre::Vector2(midZBack, 0.0f), Ogre::Vector2(midZBack, -rim), Ogre::Vector2(topZBack, -rim), Ogre::Vector2(topZBack, 0.0f), Ogre::Vector2(zBack, bevel), Ogre::Vector2(zBack, capThickness)};
            }
            else if (bevel > 0.0f)
            {
                const Ogre::Real topZFront = zFront + bevel;
                const Ogre::Real topZBack = zBack - bevel;

                profile = {Ogre::Vector2(zFront, capThickness), Ogre::Vector2(zFront, bevel), Ogre::Vector2(topZFront, 0.0f), Ogre::Vector2(topZBack, 0.0f), Ogre::Vector2(zBack, bevel), Ogre::Vector2(zBack, capThickness)};
            }
            else
            {
                profile = {Ogre::Vector2(zFront, capThickness), Ogre::Vector2(zFront, 0.0f), Ogre::Vector2(zBack, 0.0f), Ogre::Vector2(zBack, capThickness)};
            }

            // Fan-triangulate from the first perimeter point. addPlatformQuad recomputes each
            // triangle's own winding from the outDir normal passed in, so the perimeter walk
            // direction doesn't matter here - only that consecutive profile entries are
            // boundary neighbours.
            Ogre::Real perim = 0.0f;
            std::vector<Ogre::Real> param(profile.size(), 0.0f);
            for (size_t i = 1; i < profile.size(); ++i)
            {
                perim += (profile[i] - profile[i - 1]).length();
                param[i] = perim;
            }

            auto toVec3 = [capTop, capDown](const Ogre::Vector2& zd)
            {
                return Ogre::Vector3(capTop.x + capDown.x * zd.y, capTop.y + capDown.y * zd.y, zd.x);
            };

            for (size_t i = 1; i + 1 < profile.size(); ++i)
            {
                this->addPlatformQuad(toVec3(profile[0]), toVec3(profile[i]), toVec3(profile[i + 1]), toVec3(profile[i + 1]), outDir, param[0] * groundUV.x, param[i + 1] * groundUV.x, 0.0f, groundUV.y, PlatformMeshBuffer::GROUND);
            }
        };

        if (false == skipFrontCap)
        {
            const PlatformControlPoint& p0 = points.front();
            const PlatformControlPoint& p1 = points[1];
            Ogre::Vector3 outDir(p0.position.x - p1.position.x, p0.smoothedHeight - p1.smoothedHeight, 0.0f);
            if (outDir.squaredLength() > 1e-8f)
            {
                outDir.normalise();
            }
            else
            {
                outDir = Ogre::Vector3(-1.0f, 0.0f, 0.0f);
            }

            // Keep Ground: the cap closes the straight-down body, so it goes straight down too.
            const Ogre::Vector2 capDown = (true == g_platformKeepGround) ? Ogre::Vector2(0.0f, -1.0f) : downDirs.front();
            const Ogre::Real capThickness = (true == g_platformKeepGround) ? (topPoints.front().y - bottomPoints.front().y) : (bottomPoints.front() - topPoints.front()).length();
            addEndCap(topPoints.front(), capDown, capThickness, zFrontAt(0), zBackAt(0), outDir);
        }
        if (false == skipBackCap)
        {
            const size_t n = numPoints;
            const PlatformControlPoint& p0 = points[n - 1];
            const PlatformControlPoint& p1 = points[n - 2];
            Ogre::Vector3 outDir(p0.position.x - p1.position.x, p0.smoothedHeight - p1.smoothedHeight, 0.0f);
            if (outDir.squaredLength() > 1e-8f)
            {
                outDir.normalise();
            }
            else
            {
                outDir = Ogre::Vector3(1.0f, 0.0f, 0.0f);
            }

            const Ogre::Vector2 capDown = (true == g_platformKeepGround) ? Ogre::Vector2(0.0f, -1.0f) : downDirs.back();
            const Ogre::Real capThickness = (true == g_platformKeepGround) ? (topPoints.back().y - bottomPoints.back().y) : (bottomPoints.back() - topPoints.back()).length();
            addEndCap(topPoints.back(), capDown, capThickness, zFrontAt(numPoints - 1), zBackAt(numPoints - 1), outDir);
        }
    }

    void ProceduralPlatformComponent::generateGrassPlatform(const std::vector<PlatformControlPoint>& points, bool skipFrontCap, bool skipBackCap)
    {
        // Rounded grass-over-dirt look (see the reference moodboard) via a top chamfer.
        this->generatePlatformBox(points, std::min(0.15f, this->platformDepth->getReal() * 0.2f), 0.0f, skipFrontCap, skipBackCap);
    }

    void ProceduralPlatformComponent::generateWoodPlatform(const std::vector<PlatformControlPoint>& points, bool skipFrontCap, bool skipBackCap)
    {
        this->generatePlatformBox(points, 0.0f, 0.0f, skipFrontCap, skipBackCap);
    }

    void ProceduralPlatformComponent::generateStonePlatform(const std::vector<PlatformControlPoint>& points, bool skipFrontCap, bool skipBackCap)
    {
        this->generatePlatformBox(points, 0.0f, 0.0f, skipFrontCap, skipBackCap);
    }

    void ProceduralPlatformComponent::generateIcePlatform(const std::vector<PlatformControlPoint>& points, bool skipFrontCap, bool skipBackCap)
    {
        this->generatePlatformBox(points, 0.0f, 0.0f, skipFrontCap, skipBackCap);
    }

    void ProceduralPlatformComponent::generateMetalPlatform(const std::vector<PlatformControlPoint>& points, bool skipFrontCap, bool skipBackCap)
    {
        // Thin raised rim/frame around the top perimeter.
        this->generatePlatformBox(points, 0.0f, std::min(0.05f, this->platformHeight->getReal() * 0.15f), skipFrontCap, skipBackCap);
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Junctions
    //
    // ARCHITECTURE CHANGE: a junction generates NO geometry at all any more.
    //
    // Every previous attempt built something to fill the space between the arms: a fan through
    // a shared centre, ear-clipped arm corners, an ear-clipped combined top+bottom ring,
    // separate top/bottom caps plus a per-arm connector, N boundary-edge bands with no cap, and
    // most recently a simple hub box. All of them carried over the assumption that holds for
    // ProceduralRoadComponent - that arms are flat ribbons whose overlapping top surfaces are
    // directly visible and therefore have to be trimmed away and replaced by a patch.
    //
    // A platform arm is not a ribbon. It is a vertical slab in the XY plane, and every arm
    // occupies the exact same Z range [-depth/2, +depth/2]. Two slabs crossing in XY simply
    // share solid volume. Take a horizontal arm along y = 0 covering y in [-h, 0] and a 45
    // degree arm rising from the same point covering y in [x-h, x]: their union at x > 0 is
    // y in [-h, x] - continuous, no gap, and the wedge between the two arms correctly empty.
    // That union IS the shape the user asked for. There is nothing for a patch to fill, and
    // the trimming that made a patch seem necessary was itself what blew the hub box up: the
    // angle-driven armTrimDists (clamped up to platformHeight * 6) can cut a steep arm back
    // several metres, whose corner then sits metres above the horizontal arms, which forced
    // the hub to span that whole height range.
    //
    // The two artifacts that DO remain from letting the arms interpenetrate are both handled
    // in rebuildMesh, without any polygon math:
    //   - Coplanar front/back faces of two overlapping arms. Solved by per-junction depth
    //     nesting through g_platformRunDepthOverride (nestLevel), the same 1 cm trick that
    //     already separates consecutive monotonic runs at a reversal corner.
    //   - Coplanar end caps at the shared junction plane. Depth nesting cannot help there,
    //     since it offsets Z while the caps are X planes. Solved instead by pushing each arm's
    //     endpoint slightly PAST the junction centre (junctionOvershoot): the overshoot
    //     direction always points into the interior of the union, so each cap ends up buried
    //     inside the other arms' solid volume and on its own distinct plane.
    //
    // Known limitation: nestLevel takes the max over a chain's two junctions, so a chain that
    // is arm 0 of one junction and arm 2 of another takes level 2 and could in principle
    // collide with another level-2 arm at the first junction. The consequence is a small
    // z-fighting triangle at that one junction, not broken geometry. The proper fix would be a
    // pre-pass greedy colouring over the chain adjacency graph; deliberately not built until
    // the case is actually observed.
    //
    // The arm-list logging below is kept: it is still the fastest way to see what actually
    // converges at a junction when something looks wrong.
    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralPlatformComponent::generateJunctionPatch(const JunctionPoint& jp, const Ogre::Vector3& origin)
    {
        const size_t numArms = jp.patchCorners.size();
        if (numArms < 2)
        {
            return;
        }

        // [JUNCTION-DEBUG] arm list - positions are relative to the mesh origin, matching what
        // [VERTEXDUMP] prints, so a suspicious arm can be cross-referenced directly against the
        // vertices actually generated for it.
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[JUNCTION-DEBUG] junction at world(" + Ogre::StringConverter::toString(jp.worldPos.x) + "," + Ogre::StringConverter::toString(jp.worldPos.y) +
                                                                                ") numArms=" + Ogre::StringConverter::toString(static_cast<int>(numArms)) + " segIndices=" + Ogre::StringConverter::toString(static_cast<int>(jp.segIndices.size())));

        for (size_t ci = 0; ci < numArms; ++ci)
        {
            const Ogre::Real x = jp.patchCorners[ci].x - origin.x;
            const Ogre::Real h = jp.patchCorners[ci].y - origin.y;

            Ogre::Real armDepth = this->platformDepth->getReal();
            if (ci < jp.armDepths.size())
            {
                armDepth = jp.armDepths[ci];
            }

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[JUNCTION-DEBUG]   arm[" + Ogre::StringConverter::toString(static_cast<int>(ci)) + "] x=" + Ogre::StringConverter::toString(x) + " h=" + Ogre::StringConverter::toString(h) + " depth=" + Ogre::StringConverter::toString(armDepth));
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Mesh Creation
    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralPlatformComponent::createPlatformMesh(void)
    {
        this->destroyPlatformMesh();

        if (this->currentSurfaceVertexIndex == 0 && this->currentGroundVertexIndex == 0)
        {
            return;
        }

        const auto& physicsArtifactCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsArtifactComponent>());
        if (physicsArtifactCompPtr)
        {
            this->physicsArtifactComponent = physicsArtifactCompPtr.get();
        }

        this->cachedSurfaceVertices = this->surfaceVertices;
        this->cachedSurfaceIndices = this->surfaceIndices;
        this->cachedNumSurfaceVertices = this->currentSurfaceVertexIndex;

        this->cachedGroundVertices = this->groundVertices;
        this->cachedGroundIndices = this->groundIndices;
        this->cachedNumGroundVertices = this->currentGroundVertexIndex;

        this->cachedPlatformOrigin = this->platformOrigin;

        // this->logSuspectedZFightingPairs();
        // this->logSuspectedCoplanarOverlaps();
        // this->logAllVertexPositions();

        std::vector<float> surfaceVerticesCopy = this->surfaceVertices;
        std::vector<Ogre::uint32> surfaceIndicesCopy = this->surfaceIndices;
        size_t numSurfaceVertices = this->currentSurfaceVertexIndex;

        std::vector<float> groundVerticesCopy = this->groundVertices;
        std::vector<Ogre::uint32> groundIndicesCopy = this->groundIndices;
        size_t numGroundVertices = this->currentGroundVertexIndex;

        Ogre::Vector3 platformOriginCopy = this->platformOrigin;

        GraphicsModule::RenderCommand renderCommand = [this, surfaceVerticesCopy, surfaceIndicesCopy, numSurfaceVertices, groundVerticesCopy, groundIndicesCopy, numGroundVertices, platformOriginCopy]()
        {
            this->createPlatformMeshInternal(surfaceVerticesCopy, surfaceIndicesCopy, numSurfaceVertices, groundVerticesCopy, groundIndicesCopy, numGroundVertices, platformOriginCopy);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformComponent::createPlatformMesh");

        this->surfaceVertices.clear();
        this->surfaceIndices.clear();
        this->groundVertices.clear();
        this->groundIndices.clear();
    }

    void ProceduralPlatformComponent::logSuspectedZFightingPairs(void)
    {
        struct TriInfo
        {
            Ogre::Vector3 centroid;
            Ogre::Vector3 normal;
            Ogre::Vector3 v0, v1, v2;
            const char* buffer;
            size_t triIndex;
        };
        std::vector<TriInfo> tris;

        const size_t floatsPerVert = 8; // pos.xyz, normal.xyz, uv.xy - matches every addPlatformQuad push

        auto extract = [&](const std::vector<float>& verts, const std::vector<Ogre::uint32>& inds, const char* bufferName)
        {
            auto getPos = [&](Ogre::uint32 idx) -> Ogre::Vector3
            {
                const size_t base = static_cast<size_t>(idx) * floatsPerVert;
                if (base + 2 >= verts.size())
                {
                    return Ogre::Vector3::ZERO;
                }
                return Ogre::Vector3(verts[base + 0], verts[base + 1], verts[base + 2]);
            };
            for (size_t i = 0; i + 2 < inds.size(); i += 3)
            {
                const Ogre::Vector3 v0 = getPos(inds[i]);
                const Ogre::Vector3 v1 = getPos(inds[i + 1]);
                const Ogre::Vector3 v2 = getPos(inds[i + 2]);
                const Ogre::Vector3 centroid = (v0 + v1 + v2) / 3.0f;
                Ogre::Vector3 normal = (v1 - v0).crossProduct(v2 - v0);
                if (normal.squaredLength() > 1e-10f)
                {
                    normal.normalise();
                }
                tris.push_back({centroid, normal, v0, v1, v2, bufferName, i / 3});
            }
        };

        extract(this->surfaceVertices, this->surfaceIndices, "SURFACE");
        extract(this->groundVertices, this->groundIndices, "GROUND");

        // 2cm centroid tolerance (generous enough to catch near-but-not-exactly coincident
        // triangles - the kind that flickers depending on viewing angle/float rounding -
        // without also matching unrelated nearby geometry) and ~11 degrees of normal
        // parallelism (abs() so opposite-facing coincident pairs - e.g. a front face and a
        // back face sitting at the same spot - count too, since those z-fight just as badly).
        // Widened after an initial pass at 2cm/0.98 found nothing despite a clear visual
        // z-fighting pattern reported by the user - casting a wider net to catch pairs that
        // are close but not exactly coincident (which can still flicker depending on
        // viewing angle and depth-buffer precision at a distance).
        const Ogre::Real centroidEpsilon = 0.15f;
        const Ogre::Real normalDotThreshold = 0.85f;

        int foundCount = 0;
        for (size_t a = 0; a < tris.size(); ++a)
        {
            for (size_t b = a + 1; b < tris.size(); ++b)
            {
                if (tris[a].buffer == tris[b].buffer && tris[a].triIndex == tris[b].triIndex)
                {
                    continue;
                }
                const Ogre::Real centroidDist = tris[a].centroid.distance(tris[b].centroid);
                if (centroidDist > centroidEpsilon)
                {
                    continue;
                }
                const Ogre::Real normalDot = std::abs(tris[a].normal.dotProduct(tris[b].normal));
                if (normalDot < normalDotThreshold)
                {
                    continue;
                }

                ++foundCount;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, Ogre::String("[ZFIGHT-DEBUG] suspected pair: ") + tris[a].buffer + "#" + Ogre::StringConverter::toString((int)tris[a].triIndex) + " vs " + tris[b].buffer + "#" +
                                                                                        Ogre::StringConverter::toString((int)tris[b].triIndex) + " centroidDist=" + Ogre::StringConverter::toString(centroidDist) +
                                                                                        " normalDot=" + Ogre::StringConverter::toString(normalDot));
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    Ogre::String("[ZFIGHT-DEBUG]   A(") + tris[a].buffer + "): (" + Ogre::StringConverter::toString(tris[a].v0.x) + "," + Ogre::StringConverter::toString(tris[a].v0.y) + "," + Ogre::StringConverter::toString(tris[a].v0.z) + ") (" +
                        Ogre::StringConverter::toString(tris[a].v1.x) + "," + Ogre::StringConverter::toString(tris[a].v1.y) + "," + Ogre::StringConverter::toString(tris[a].v1.z) + ") (" + Ogre::StringConverter::toString(tris[a].v2.x) + "," +
                        Ogre::StringConverter::toString(tris[a].v2.y) + "," + Ogre::StringConverter::toString(tris[a].v2.z) + ") normal=(" + Ogre::StringConverter::toString(tris[a].normal.x) + "," + Ogre::StringConverter::toString(tris[a].normal.y) +
                        "," + Ogre::StringConverter::toString(tris[a].normal.z) + ")");
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    Ogre::String("[ZFIGHT-DEBUG]   B(") + tris[b].buffer + "): (" + Ogre::StringConverter::toString(tris[b].v0.x) + "," + Ogre::StringConverter::toString(tris[b].v0.y) + "," + Ogre::StringConverter::toString(tris[b].v0.z) + ") (" +
                        Ogre::StringConverter::toString(tris[b].v1.x) + "," + Ogre::StringConverter::toString(tris[b].v1.y) + "," + Ogre::StringConverter::toString(tris[b].v1.z) + ") (" + Ogre::StringConverter::toString(tris[b].v2.x) + "," +
                        Ogre::StringConverter::toString(tris[b].v2.y) + "," + Ogre::StringConverter::toString(tris[b].v2.z) + ") normal=(" + Ogre::StringConverter::toString(tris[b].normal.x) + "," + Ogre::StringConverter::toString(tris[b].normal.y) +
                        "," + Ogre::StringConverter::toString(tris[b].normal.z) + ")");
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[ZFIGHT-DEBUG] scan complete: " + Ogre::StringConverter::toString((int)tris.size()) + " triangles checked, " + Ogre::StringConverter::toString(foundCount) + " suspected z-fighting pairs found");
    }

    void ProceduralPlatformComponent::logSuspectedCoplanarOverlaps(void)
    {
        struct TriInfo
        {
            Ogre::Vector3 v0, v1, v2;
            Ogre::Vector3 normal;
            const char* buffer;
            size_t triIndex;
        };
        std::vector<TriInfo> tris;

        const size_t floatsPerVert = 8;

        auto extract = [&](const std::vector<float>& verts, const std::vector<Ogre::uint32>& inds, const char* bufferName)
        {
            auto getPos = [&](Ogre::uint32 idx) -> Ogre::Vector3
            {
                const size_t base = static_cast<size_t>(idx) * floatsPerVert;
                if (base + 2 >= verts.size())
                {
                    return Ogre::Vector3::ZERO;
                }
                return Ogre::Vector3(verts[base + 0], verts[base + 1], verts[base + 2]);
            };
            for (size_t i = 0; i + 2 < inds.size(); i += 3)
            {
                const Ogre::Vector3 v0 = getPos(inds[i]);
                const Ogre::Vector3 v1 = getPos(inds[i + 1]);
                const Ogre::Vector3 v2 = getPos(inds[i + 2]);
                Ogre::Vector3 normal = (v1 - v0).crossProduct(v2 - v0);
                if (normal.squaredLength() > 1e-10f)
                {
                    normal.normalise();
                }
                tris.push_back({v0, v1, v2, normal, bufferName, i / 3});
            }
        };

        extract(this->surfaceVertices, this->surfaceIndices, "SURFACE");
        extract(this->groundVertices, this->groundIndices, "GROUND");

        // Barycentric point-in-triangle test, done in the triangle's own plane.
        auto pointInTriangle2D = [](const Ogre::Vector3& p, const Ogre::Vector3& a, const Ogre::Vector3& b, const Ogre::Vector3& c) -> bool
        {
            const Ogre::Vector3 v0v = c - a;
            const Ogre::Vector3 v1v = b - a;
            const Ogre::Vector3 v2v = p - a;
            const Ogre::Real dot00 = v0v.dotProduct(v0v);
            const Ogre::Real dot01 = v0v.dotProduct(v1v);
            const Ogre::Real dot02 = v0v.dotProduct(v2v);
            const Ogre::Real dot11 = v1v.dotProduct(v1v);
            const Ogre::Real dot12 = v1v.dotProduct(v2v);
            const Ogre::Real denom = dot00 * dot11 - dot01 * dot01;
            if (std::abs(denom) < 1e-12f)
            {
                return false;
            }
            const Ogre::Real invDenom = 1.0f / denom;
            const Ogre::Real u = (dot11 * dot02 - dot01 * dot12) * invDenom;
            const Ogre::Real v = (dot00 * dot12 - dot01 * dot02) * invDenom;
            return (u >= 0.05f) && (v >= 0.05f) && (u + v <= 0.95f);
        };

        const Ogre::Real planeEpsilon = 0.01f; // 1cm - how far off-plane a vertex can be and still count as "coplanar"
        int foundCount = 0;

        auto sharedVertexCount = [](const TriInfo& t1, const TriInfo& t2) -> int
        {
            const Ogre::Vector3 aVerts[3] = {t1.v0, t1.v1, t1.v2};
            const Ogre::Vector3 bVerts[3] = {t2.v0, t2.v1, t2.v2};
            int shared = 0;
            for (int i = 0; i < 3; ++i)
            {
                for (int j = 0; j < 3; ++j)
                {
                    if (aVerts[i].squaredDistance(bVerts[j]) < 1e-6f)
                    {
                        ++shared;
                        break;
                    }
                }
            }
            return shared;
        };

        for (size_t a = 0; a < tris.size(); ++a)
        {
            for (size_t b = a + 1; b < tris.size(); ++b)
            {
                if (tris[a].buffer == tris[b].buffer && tris[a].triIndex == tris[b].triIndex)
                {
                    continue;
                }
                const Ogre::Real normalDot = std::abs(tris[a].normal.dotProduct(tris[b].normal));
                if (normalDot < 0.98f)
                {
                    continue; // not near-parallel, can't be a meaningful coplanar overlap
                }

                // Coplanarity: every vertex of B must sit close to A's plane, and vice versa.
                const Ogre::Real dB0 = std::abs((tris[b].v0 - tris[a].v0).dotProduct(tris[a].normal));
                const Ogre::Real dB1 = std::abs((tris[b].v1 - tris[a].v0).dotProduct(tris[a].normal));
                const Ogre::Real dB2 = std::abs((tris[b].v2 - tris[a].v0).dotProduct(tris[a].normal));
                if (dB0 > planeEpsilon || dB1 > planeEpsilon || dB2 > planeEpsilon)
                {
                    continue;
                }

                // BUGFIX: sharing 2+ vertices is completely normal for adjacent coplanar
                // quads (e.g. a flat run's bottom face is many quads in the same plane,
                // each pair of neighbors sharing an edge) - that is not an overlap, it's
                // ordinary mesh connectivity. Only triangles that DON'T already share most
                // of their boundary are worth checking for genuine area overlap.
                if (sharedVertexCount(tris[a], tris[b]) >= 2)
                {
                    continue;
                }

                // Coplanar, near-parallel, not just edge-adjacent - now check for GENUINE
                // area overlap using only the centroid test (vertex-in-triangle tests are
                // inherently boundary-prone for adjacent shapes and were the main source of
                // false positives at the previous, looser tolerance).
                const Ogre::Vector3 centroidA = (tris[a].v0 + tris[a].v1 + tris[a].v2) / 3.0f;
                const Ogre::Vector3 centroidB = (tris[b].v0 + tris[b].v1 + tris[b].v2) / 3.0f;

                bool overlaps = pointInTriangle2D(centroidB, tris[a].v0, tris[a].v1, tris[a].v2) || pointInTriangle2D(centroidA, tris[b].v0, tris[b].v1, tris[b].v2);

                if (false == overlaps)
                {
                    continue;
                }

                ++foundCount;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, Ogre::String("[COPLANAR-DEBUG] suspected area overlap: ") + tris[a].buffer + "#" + Ogre::StringConverter::toString((int)tris[a].triIndex) + " vs " + tris[b].buffer +
                                                                                        "#" + Ogre::StringConverter::toString((int)tris[b].triIndex) + " normalDot=" + Ogre::StringConverter::toString(normalDot));
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, Ogre::String("[COPLANAR-DEBUG]   A(") + tris[a].buffer + "): (" + Ogre::StringConverter::toString(tris[a].v0.x) + "," +
                                                                                        Ogre::StringConverter::toString(tris[a].v0.y) + "," + Ogre::StringConverter::toString(tris[a].v0.z) + ") (" + Ogre::StringConverter::toString(tris[a].v1.x) +
                                                                                        "," + Ogre::StringConverter::toString(tris[a].v1.y) + "," + Ogre::StringConverter::toString(tris[a].v1.z) + ") (" +
                                                                                        Ogre::StringConverter::toString(tris[a].v2.x) + "," + Ogre::StringConverter::toString(tris[a].v2.y) + "," + Ogre::StringConverter::toString(tris[a].v2.z) + ")");
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, Ogre::String("[COPLANAR-DEBUG]   B(") + tris[b].buffer + "): (" + Ogre::StringConverter::toString(tris[b].v0.x) + "," +
                                                                                        Ogre::StringConverter::toString(tris[b].v0.y) + "," + Ogre::StringConverter::toString(tris[b].v0.z) + ") (" + Ogre::StringConverter::toString(tris[b].v1.x) +
                                                                                        "," + Ogre::StringConverter::toString(tris[b].v1.y) + "," + Ogre::StringConverter::toString(tris[b].v1.z) + ") (" +
                                                                                        Ogre::StringConverter::toString(tris[b].v2.x) + "," + Ogre::StringConverter::toString(tris[b].v2.y) + "," + Ogre::StringConverter::toString(tris[b].v2.z) + ")");
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[COPLANAR-DEBUG] scan complete: " + Ogre::StringConverter::toString((int)tris.size()) + " triangles checked, " + Ogre::StringConverter::toString(foundCount) + " suspected coplanar area overlaps found");
    }

    void ProceduralPlatformComponent::logAllVertexPositions(void)
    {
        const size_t floatsPerVert = 8; // pos.xyz, normal.xyz, uv.xy

        auto dumpBuffer = [&](const std::vector<float>& verts, const std::vector<Ogre::uint32>& inds, const char* bufferName)
        {
            const size_t numVerts = verts.size() / floatsPerVert;
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                Ogre::String("[VERTEXDUMP] ") + bufferName + ": " + Ogre::StringConverter::toString((int)numVerts) + " vertices, " + Ogre::StringConverter::toString((int)(inds.size() / 3)) + " triangles");

            for (size_t v = 0; v < numVerts; ++v)
            {
                const size_t base = v * floatsPerVert;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    Ogre::String("[VERTEXDUMP]   ") + bufferName + "[" + Ogre::StringConverter::toString((int)v) + "] pos=(" + Ogre::StringConverter::toString(verts[base + 0]) + "," + Ogre::StringConverter::toString(verts[base + 1]) + "," +
                        Ogre::StringConverter::toString(verts[base + 2]) + ") normal=(" + Ogre::StringConverter::toString(verts[base + 3]) + "," + Ogre::StringConverter::toString(verts[base + 4]) + "," +
                        Ogre::StringConverter::toString(verts[base + 5]) + ") uv=(" + Ogre::StringConverter::toString(verts[base + 6]) + "," + Ogre::StringConverter::toString(verts[base + 7]) + ")");
            }

            for (size_t i = 0; i + 2 < inds.size(); i += 3)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, Ogre::String("[VERTEXDUMP]   ") + bufferName + " tri#" + Ogre::StringConverter::toString((int)(i / 3)) + " uses indices (" +
                                                                                        Ogre::StringConverter::toString((int)inds[i]) + "," + Ogre::StringConverter::toString((int)inds[i + 1]) + "," +
                                                                                        Ogre::StringConverter::toString((int)inds[i + 2]) + ")");
            }
        };

        dumpBuffer(this->surfaceVertices, this->surfaceIndices, "SURFACE");
        dumpBuffer(this->groundVertices, this->groundIndices, "GROUND");
    }

    void ProceduralPlatformComponent::createPlatformMeshInternal(const std::vector<float>& surfaceVerts, const std::vector<Ogre::uint32>& surfaceInds, size_t numSurfaceVerts, const std::vector<float>& groundVerts,
        const std::vector<Ogre::uint32>& groundInds, size_t numGroundVerts, const Ogre::Vector3& origin)
    {
        Ogre::Root* root = Ogre::Root::getSingletonPtr();
        Ogre::RenderSystem* renderSystem = root->getRenderSystem();
        Ogre::VaoManager* vaoManager = renderSystem->getVaoManager();

        Ogre::String meshName = this->gameObjectPtr->getName() + "_Platform_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        const Ogre::String groupName = Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME;

        {
            Ogre::MeshManager& meshMgr = Ogre::MeshManager::getSingleton();
            Ogre::MeshPtr existing = meshMgr.getByName(meshName, groupName);
            if (false == existing.isNull())
            {
                meshMgr.remove(existing->getHandle());
            }
        }

        this->platformMesh = Ogre::MeshManager::getSingleton().createManual(meshName, groupName, &NOWA::gDummyMeshLoader);

        Ogre::VertexElement2Vec vertexElements;
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

        const size_t srcFloatsPerVertex = 8;
        const size_t dstFloatsPerVertex = 12;

        Ogre::Vector3 minBounds(std::numeric_limits<float>::max());
        Ogre::Vector3 maxBounds(std::numeric_limits<float>::lowest());

        // Same VAO-building pattern as ProceduralRoadComponent::createRoadMeshInternal's
        // buildSubMesh lambda: 8->12 float expansion (adds tangent), empty-dummy-VAO
        // fallback, bounds tracking - written once, used for all three submeshes.
        auto buildSubMesh = [&](const std::vector<float>& verts, const std::vector<Ogre::uint32>& inds, size_t numVerts, const char* emptyLogLabel) -> Ogre::SubMesh*
        {
            Ogre::SubMesh* subMesh = this->platformMesh->createSubMesh();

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
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, Ogre::String("[ProceduralPlatformComponent] Creating empty ") + emptyLogLabel + " submesh");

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

        // ==================== SUBMESH 0: SURFACE ====================
        buildSubMesh(surfaceVerts, surfaceInds, numSurfaceVerts, "surface");

        // ==================== SUBMESH 1: GROUND =====================
        buildSubMesh(groundVerts, groundInds, numGroundVerts, "ground");

        // ==================== (no submesh 2) ====================
        // REMOVED: the JUNCTION submesh. Nothing has ever written to PlatformMeshBuffer::
        // JUNCTION - not one call to addPlatformQuad passes it, and never did. The three-buffer
        // split came over wholesale from ProceduralRoadComponent's CENTER/EDGE/JUNCTION, where
        // a junction fan really is separate geometry with its own datablock; on a platform a
        // junction was always just more arm surface, so generateJunctionPatch wrote into
        // SURFACE and GROUND instead and this third buffer stayed empty from the very first
        // port. The later junction rework only removed the last theoretical way it could fill.
        //
        // buildSubMesh calls createSubMesh() BEFORE it checks whether there is anything to put
        // in it, and a SubMesh with no VAO crashes Ogre when the Item is built - so the empty
        // case fell through to a dummy VAO of one vertex and ZERO indices, every single
        // rebuild, along with a "Creating empty junction submesh" log line.
        //
        // Ogre tolerates that (a zero-index submesh draws nothing and the render queue skips
        // it), but anything that walks the submeshes and REBUILDS them does not.
        // MeshModifyComponent was the first thing to try, and died on it:
        //
        //   [MeshModifyComponent] Extracted 1233 vertices, 1848 indices across 3 submesh(es)
        //   [MeshModifyComponent] SubMesh 0: 600 verts, 900 indices (tangents)
        //   [MeshModifyComponent] SubMesh 1: 632 verts, 948 indices (tangents)
        //   OGRE EXCEPTION(2:InvalidParametersException): StagingBuffer cannot map 0 bytes
        //
        // 600 + 632 = 1232 of 1233 - the missing vertex is the dummy, and its zero-length index
        // buffer is the zero-byte map. That exception aborted mesh creation partway, which is
        // what left MeshModifyComponent's editableItem null and made the NEXT attempt fail with
        // "mesh already exists".
        //
        // The junction BUFFERS are gone too, along with their cached copies, the
        // PlatformMeshBuffer::JUNCTION enum value and their two counts in the undo/redo blob
        // header - which is why PLATFORMDATA_VERSION is now 2. Junctions themselves are
        // unaffected: they were never a buffer, they are a property of the PATH (arms meeting
        // at a shared endpoint, then interpenetrating), and all of that still works.

        if (minBounds.x == std::numeric_limits<float>::max())
        {
            minBounds = Ogre::Vector3(-1, -1, -1);
            maxBounds = Ogre::Vector3(1, 1, 1);
        }

        Ogre::Aabb bounds;
        bounds.setExtents(minBounds, maxBounds);
        this->platformMesh->_setBounds(bounds, false);
        this->platformMesh->_setBoundingSphereRadius(bounds.getRadius());

        // Attention: the memory type must follow the scene NODE, not the Dynamic attribute: a selected static game object gets a movable node
        // (GameObject::setMovableForSelection), the attribute stays static -> attachObject threw "Object is static while Node isn't"
        // (e.g. when changing the Style in the editor).
        this->platformItem = this->gameObjectPtr->getSceneManager()->createItem(this->platformMesh, (true == this->gameObjectPtr->getSceneNode()->isStatic()) ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC);
        this->platformItem->setName(this->gameObjectPtr->getName());

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Created platform item with " + Ogre::StringConverter::toString(this->platformMesh->getNumSubMeshes()) + " submeshes");

        // Submesh 0: Surface datablock
        Ogre::String surfaceDbName = this->surfaceDatablock->getString();
        if (false == surfaceDbName.empty())
        {
            Ogre::HlmsDatablock* surfaceDb = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(surfaceDbName);
            if (nullptr != surfaceDb)
            {
                this->platformItem->getSubItem(0)->setDatablock(surfaceDb);
            }
        }

        // Submesh 1: Ground datablock, falls back to Surface if left empty
        Ogre::String groundDbName = this->groundDatablock->getString();
        if (false == groundDbName.empty())
        {
            Ogre::HlmsDatablock* groundDb = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(groundDbName);
            if (nullptr != groundDb)
            {
                this->platformItem->getSubItem(1)->setDatablock(groundDb);
            }
        }
        else if (false == surfaceDbName.empty())
        {
            Ogre::HlmsDatablock* surfaceDb = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(surfaceDbName);
            if (nullptr != surfaceDb)
            {
                this->platformItem->getSubItem(1)->setDatablock(surfaceDb);
            }
        }

        if (false == this->originPositionSet)
        {
            this->originPositionSet = true;
            this->gameObjectPtr->getSceneNode()->setPosition(this->platformFrame * origin);
            this->gameObjectPtr->getSceneNode()->setOrientation(this->platformFrame);
        }

        this->gameObjectPtr->getSceneNode()->attachObject(this->platformItem);
        this->platformItem->setCastShadows(this->gameObjectPtr->getCastShadows());
        this->gameObjectPtr->setDoNotDestroyMovableObject(true);
        this->gameObjectPtr->init(this->platformItem);

        if (nullptr != this->physicsArtifactComponent)
        {
            this->physicsArtifactComponent->reCreateCollision();
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[ProceduralPlatformComponent] Platform mesh created with " + Ogre::StringConverter::toString(numSurfaceVerts) + " surface vertices, " + Ogre::StringConverter::toString(numGroundVerts) + " ground vertices, attached to scene");
    }

    void ProceduralPlatformComponent::destroyPlatformMesh(void)
    {
        if (nullptr == this->platformItem && nullptr == this->platformMesh)
        {
            return;
        }

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (nullptr != this->platformItem)
            {
                if (this->platformItem->getParentSceneNode())
                {
                    this->platformItem->getParentSceneNode()->detachObject(this->platformItem);
                }
                this->gameObjectPtr->getSceneManager()->destroyItem(this->platformItem);
                this->platformItem = nullptr;
                this->gameObjectPtr->nullMovableObject();
            }

            if (this->platformMesh)
            {
                Ogre::MeshManager::getSingleton().remove(this->platformMesh->getHandle());
                this->platformMesh.reset();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformComponent::destroyPlatformMesh");
    }

    void ProceduralPlatformComponent::destroyPreviewMesh(void)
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
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformComponent::destroyPreviewMesh");
    }

    void ProceduralPlatformComponent::updatePreviewMesh(void)
    {
        if (this->currentSegment.controlPoints.size() < 2)
        {
            return;
        }

        if (nullptr == this->previewNode)
        {
            this->previewNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();
        }

        this->surfaceVertices.clear();
        this->surfaceIndices.clear();
        this->currentSurfaceVertexIndex = 0;

        this->groundVertices.clear();
        this->groundIndices.clear();
        this->currentGroundVertexIndex = 0;

        // Generate the current segment in LOCAL space, relative to its own start point -
        // mirrors ProceduralRoadComponent::updatePreviewMesh exactly, just with rawHeight
        // instead of a separate groundHeight, and no isCurved handling needed for a 2-point
        // preview segment.
        const Ogre::Real startX = this->currentSegment.controlPoints.front().position.x;
        const Ogre::Real startHeight = this->currentSegment.controlPoints.front().smoothedHeight;

        std::vector<PlatformControlPoint> localPoints;
        Ogre::Real accumDist = 0.0f;
        for (size_t i = 0; i < this->currentSegment.controlPoints.size(); ++i)
        {
            const PlatformControlPoint& cp = this->currentSegment.controlPoints[i];
            PlatformControlPoint localPoint;
            localPoint.position = Ogre::Vector3(cp.position.x - startX, 0.0f, 0.0f);
            localPoint.rawHeight = cp.smoothedHeight - startHeight;
            localPoint.smoothedHeight = localPoint.rawHeight;
            if (i > 0)
            {
                accumDist += pathDistance2D(localPoints.back().position.x, localPoints.back().smoothedHeight, localPoint.position.x, localPoint.smoothedHeight);
            }
            localPoint.distFromStart = accumDist;
            localPoints.push_back(localPoint);
        }

        // Keep Ground also in the preview, so the drag shows what the release builds. The preview points are relative to the start point.
        g_platformKeepGround = false;
        if (true == this->keepGround->getBool())
        {
            if (false == this->hasKeepGroundY)
            {
                this->updateKeepGroundY();
            }
            if (true == this->hasKeepGroundY)
            {
                g_platformKeepGround = true;
                g_platformGroundLocalY = (this->platformFrame.Inverse() * Ogre::Vector3(0.0f, this->keepGroundWorldY, 0.0f)).y - startHeight;
            }
        }

        this->generateStraightPlatform(localPoints);
        g_platformKeepGround = false;

        if (this->surfaceVertices.empty() && this->groundVertices.empty())
        {
            return;
        }

        std::vector<float> combinedVertices = this->surfaceVertices;
        std::vector<Ogre::uint32> combinedIndices = this->surfaceIndices;

        size_t vertexOffset = this->currentSurfaceVertexIndex;
        combinedVertices.insert(combinedVertices.end(), this->groundVertices.begin(), this->groundVertices.end());
        for (const auto& idx : this->groundIndices)
        {
            combinedIndices.push_back(idx + static_cast<Ogre::uint32>(vertexOffset));
        }

        size_t totalVertices = this->currentSurfaceVertexIndex + this->currentGroundVertexIndex;

        // BUGFIX: previewPosition.z must be the segment's ACTUAL local Z (the fixed
        // plane's constant - see raycastFixedPlane's comment: in local space the plane is
        // Z=constant, and that constant is generally NONZERO, whatever
        // platformPlaneAnchor projects to). Hardcoding 0 here put the live preview at the
        // wrong depth whenever that constant wasn't 0 - the confirmed mesh (positioned via
        // platformFrame * platformOrigin, which DOES carry the real constant) was correct,
        // so only the in-progress drag preview showed a visible Z-offset that "snapped"
        // into alignment the moment confirmPlatform() ran rebuildMesh().
        Ogre::Vector3 previewPosition(startX, startHeight, this->currentSegment.controlPoints.front().position.z);

        GraphicsModule::RenderCommand renderCommand = [this, combinedVertices, combinedIndices, totalVertices, previewPosition]()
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

            Ogre::Root* root = Ogre::Root::getSingletonPtr();
            Ogre::VaoManager* vaoManager = root->getRenderSystem()->getVaoManager();

            Ogre::String meshName = "PlatformPreview_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
            const Ogre::String groupName = Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME;

            this->previewMesh = Ogre::MeshManager::getSingleton().createManual(meshName, groupName, &NOWA::gDummyMeshLoader);
            Ogre::SubMesh* subMesh = this->previewMesh->createSubMesh();

            Ogre::VertexElement2Vec vertexElements;
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

            const size_t srcFloatsPerVertex = 8;
            const size_t dstFloatsPerVertex = 12;
            const size_t vertexDataSize = totalVertices * dstFloatsPerVertex * sizeof(float);
            float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertexDataSize, Ogre::MEMCATEGORY_GEOMETRY));

            for (size_t i = 0; i < totalVertices; ++i)
            {
                size_t srcOffset = i * srcFloatsPerVertex;
                size_t dstOffset = i * dstFloatsPerVertex;

                vertexData[dstOffset + 0] = combinedVertices[srcOffset + 0];
                vertexData[dstOffset + 1] = combinedVertices[srcOffset + 1];
                vertexData[dstOffset + 2] = combinedVertices[srcOffset + 2];

                Ogre::Vector3 normal(combinedVertices[srcOffset + 3], combinedVertices[srcOffset + 4], combinedVertices[srcOffset + 5]);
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

            this->previewNode->setPosition(this->platformFrame * previewPosition);
            this->previewNode->setOrientation(this->platformFrame);
            this->previewNode->attachObject(this->previewItem);

            Ogre::String dbName = this->surfaceDatablock->getString();
            if (false == dbName.empty())
            {
                Ogre::HlmsDatablock* db = Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(dbName);
                if (nullptr != db)
                {
                    this->previewItem->getSubItem(0)->setDatablock(db);
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformComponent::updatePreviewMesh");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Attribute Access
    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralPlatformComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        this->updateModificationState();
    }

    bool ProceduralPlatformComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void ProceduralPlatformComponent::setPlatformDepth(Ogre::Real depth)
    {
        this->platformDepth->setValue(std::max(0.05f, depth));
        this->snapRadius = this->platformDepth->getReal() * 0.4f;
        if (false == this->platformSegments.empty())
        {
            this->rebuildMesh();
        }
    }

    Ogre::Real ProceduralPlatformComponent::getPlatformDepth(void) const
    {
        return this->platformDepth->getReal();
    }

    void ProceduralPlatformComponent::setPlatformHeight(Ogre::Real height)
    {
        this->platformHeight->setValue(std::max(0.05f, height));
        if (false == this->platformSegments.empty())
        {
            this->rebuildMesh();
        }
    }

    Ogre::Real ProceduralPlatformComponent::getPlatformHeight(void) const
    {
        return this->platformHeight->getReal();
    }

    void ProceduralPlatformComponent::setKeepGround(bool keepGround)
    {
        this->keepGround->setValue(keepGround);
        // Looked up again on every switch on: the boundary may have moved or changed since.
        this->hasKeepGroundY = false;
        if (true == keepGround)
        {
            this->updateKeepGroundY();
        }
        if (false == this->platformSegments.empty())
        {
            this->rebuildMesh();
        }
    }

    bool ProceduralPlatformComponent::getKeepGround(void) const
    {
        return this->keepGround->getBool();
    }

    void ProceduralPlatformComponent::updateKeepGroundY(void)
    {
        this->hasKeepGroundY = false;

        // Where the platform is in x: its mesh origin, before the first segment the game object itself.
        const Ogre::Vector3 platformWorldPosition = (true == this->hasPlatformOrigin) ? (this->platformFrame * this->platformOrigin) : this->gameObjectPtr->getPosition();

        // The level's bottom border is the floor top of a ProceduralPlatformBoundaryComponent: local y 0 is the bottom of the boundary,
        // the floor is Wall Thickness high, x runs from 0 to Boundary Width (see ProceduralPlatformBoundaryComponent::rebuildMesh, also its
        // clamp of the thickness). Read via the attributes, so this plugin needs no link to the boundary plugin. With several boundaries
        // the one under the platform wins, else the nearest in x.
        Ogre::Real bestDistance = Ogre::Math::POS_INFINITY;
        auto* gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();
        for (auto it = gameObjects->cbegin(); it != gameObjects->cend(); ++it)
        {
            GameObject* gameObject = it->second.get();
            if (nullptr == gameObject || gameObject == this->gameObjectPtr.get())
            {
                continue;
            }

            const auto boundaryCompPtr = NOWA::makeStrongPtr(gameObject->getComponentFromName<GameObjectComponent>("ProceduralPlatformBoundaryComponent"));
            if (nullptr == boundaryCompPtr)
            {
                continue;
            }

            Variant* widthAttribute = boundaryCompPtr->getAttribute("Boundary Width");
            Variant* heightAttribute = boundaryCompPtr->getAttribute("Boundary Height");
            Variant* thicknessAttribute = boundaryCompPtr->getAttribute("Wall Thickness");
            if (nullptr == widthAttribute || nullptr == heightAttribute || nullptr == thicknessAttribute)
            {
                continue;
            }

            const Ogre::Real width = widthAttribute->getReal();
            const Ogre::Real thickness = std::min(thicknessAttribute->getReal(), std::min(width, heightAttribute->getReal()) * 0.4f);

            const Ogre::Vector3 position = gameObject->getPosition();
            const Ogre::Quaternion orientation = gameObject->getOrientation();
            const Ogre::Vector3 scale = gameObject->getScale();
            const Ogre::Vector3 floorLeft = position + orientation * (scale * Ogre::Vector3(0.0f, thickness, 0.0f));
            const Ogre::Vector3 floorRight = position + orientation * (scale * Ogre::Vector3(width, thickness, 0.0f));

            const Ogre::Real minX = std::min(floorLeft.x, floorRight.x);
            const Ogre::Real maxX = std::max(floorLeft.x, floorRight.x);
            Ogre::Real distance = 0.0f;
            if (platformWorldPosition.x < minX)
            {
                distance = minX - platformWorldPosition.x;
            }
            else if (platformWorldPosition.x > maxX)
            {
                distance = platformWorldPosition.x - maxX;
            }

            if (distance < bestDistance)
            {
                bestDistance = distance;
                this->keepGroundWorldY = std::min(floorLeft.y, floorRight.y);
                this->hasKeepGroundY = true;
            }
        }

        // No boundary in the scene: the lower scene bound (from the last save of the scene).
        if (false == this->hasKeepGroundY)
        {
            const Ogre::Vector3 sceneBoundLeftNear = Core::getSingletonPtr()->getCurrentSceneBoundLeftNear();
            if (std::isfinite(sceneBoundLeftNear.y) && std::abs(sceneBoundLeftNear.y) < 100000.0f)
            {
                this->keepGroundWorldY = sceneBoundLeftNear.y;
                this->hasKeepGroundY = true;
            }
        }

        if (true == this->hasKeepGroundY)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                "[ProceduralPlatformComponent] Keep Ground for game object: " + this->gameObjectPtr->getName() + " fills down to y " + Ogre::StringConverter::toString(this->keepGroundWorldY));
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
                "[ProceduralPlatformComponent] Keep Ground for game object: " + this->gameObjectPtr->getName() + " has no level bottom border (no ProceduralPlatformBoundaryComponent, no scene bounds), uses Platform Height.");
        }
    }

    void ProceduralPlatformComponent::setPlatformStyle(const Ogre::String& style)
    {
        this->platformStyle->setListSelectedValue(style);
        if (false == this->platformSegments.empty())
        {
            this->rebuildMesh();
        }
    }

    Ogre::String ProceduralPlatformComponent::getPlatformStyle(void) const
    {
        return this->platformStyle->getListSelectedValue();
    }

    void ProceduralPlatformComponent::setSnapToGrid(bool snap)
    {
        this->snapToGrid->setValue(snap);
    }

    bool ProceduralPlatformComponent::getSnapToGrid(void) const
    {
        return this->snapToGrid->getBool();
    }

    void ProceduralPlatformComponent::setGridSize(Ogre::Real size)
    {
        this->gridSize->setValue(std::max(0.01f, size));
    }

    Ogre::Real ProceduralPlatformComponent::getGridSize(void) const
    {
        return this->gridSize->getReal();
    }

    void ProceduralPlatformComponent::setSmoothingFactor(Ogre::Real factor)
    {
        this->smoothingFactor->setValue(Ogre::Math::Clamp(factor, 0.0f, 1.0f));
        if (false == this->platformSegments.empty())
        {
            this->rebuildMesh();
        }
    }

    Ogre::Real ProceduralPlatformComponent::getSmoothingFactor(void) const
    {
        return this->smoothingFactor->getReal();
    }

    void ProceduralPlatformComponent::setUseGrass(bool useGrass)
    {
        this->useGrass->setValue(useGrass);

        // Same reasoning as the load path in handleSceneParsed: grass frames only exist as a
        // by-product of the mesh sweep. If this platform was restored from its cached buffers
        // rather than swept - which is what happens on every scene load - there are no frames
        // yet, and switching Use Grass on would produce nothing. Sweeping once here is cheap
        // next to building the blade Items that follow, and it makes the toggle work from any
        // state rather than only after some other edit happened to trigger a rebuild.
        if (true == useGrass && true == this->surfaceFrames.empty() && false == this->platformSegments.empty())
        {
            this->rebuildMesh();
        }

        this->regenerateGrass();
    }

    bool ProceduralPlatformComponent::getUseGrass(void) const
    {
        return this->useGrass->getBool();
    }

    void ProceduralPlatformComponent::setGrassMaterialName(const Ogre::String& materialName)
    {
        this->grassMaterialName->setValue(materialName);
        this->regenerateGrass();
    }

    Ogre::String ProceduralPlatformComponent::getGrassMaterialName(void) const
    {
        return this->grassMaterialName->getString();
    }

    void ProceduralPlatformComponent::setGrassDensity(Ogre::Real density)
    {
        this->grassDensity->setValue(Ogre::Math::Clamp(density, 0.1f, 200.0f));
        this->regenerateGrass();
    }

    Ogre::Real ProceduralPlatformComponent::getGrassDensity(void) const
    {
        return this->grassDensity->getReal();
    }

    void ProceduralPlatformComponent::setGrassBladeWidth(Ogre::Real width)
    {
        this->grassBladeWidth->setValue(Ogre::Math::Clamp(width, 0.01f, 2.0f));
        this->regenerateGrass();
    }

    Ogre::Real ProceduralPlatformComponent::getGrassBladeWidth(void) const
    {
        return this->grassBladeWidth->getReal();
    }

    void ProceduralPlatformComponent::setGrassBladeHeight(Ogre::Real height)
    {
        this->grassBladeHeight->setValue(Ogre::Math::Clamp(height, 0.05f, 5.0f));
        this->regenerateGrass();
    }

    Ogre::Real ProceduralPlatformComponent::getGrassBladeHeight(void) const
    {
        return this->grassBladeHeight->getReal();
    }

    void ProceduralPlatformComponent::setUseTrees(bool useTrees)
    {
        this->useTrees->setValue(useTrees);

        // Same reasoning as setUseGrass: surface frames only exist as a by-product of the mesh
        // sweep, and a platform restored from its cached buffers on scene load has none yet.
        // Without this, switching trees on right after a load would silently produce nothing.
        if (true == useTrees && true == this->surfaceFrames.empty() && false == this->platformSegments.empty())
        {
            this->rebuildMesh();
        }

        this->regenerateTrees();
    }

    bool ProceduralPlatformComponent::getUseTrees(void) const
    {
        return this->useTrees->getBool();
    }

    void ProceduralPlatformComponent::setTreeMeshName(const Ogre::String& meshName)
    {
        this->treeMeshName->setValue(meshName);
        this->regenerateTrees();
    }

    Ogre::String ProceduralPlatformComponent::getTreeMeshName(void) const
    {
        return this->treeMeshName->getString();
    }

    void ProceduralPlatformComponent::setTreeSpacing(Ogre::Real spacing)
    {
        this->treeSpacing->setValue(Ogre::Math::Clamp(spacing, 0.5f, 200.0f));
        this->regenerateTrees();
    }

    Ogre::Real ProceduralPlatformComponent::getTreeSpacing(void) const
    {
        return this->treeSpacing->getReal();
    }

    void ProceduralPlatformComponent::setTreeZStart(Ogre::Real zStart)
    {
        this->treeZStart->setValue(Ogre::Math::Clamp(zStart, 0.0f, 50.0f));
        this->regenerateTrees();
    }

    Ogre::Real ProceduralPlatformComponent::getTreeZStart(void) const
    {
        return this->treeZStart->getReal();
    }

    void ProceduralPlatformComponent::setTreeScale(Ogre::Real scale)
    {
        this->treeScale->setValue(Ogre::Math::Clamp(scale, 0.01f, 20.0f));
        this->regenerateTrees();
    }

    Ogre::Real ProceduralPlatformComponent::getTreeScale(void) const
    {
        return this->treeScale->getReal();
    }

    void ProceduralPlatformComponent::setTreeBranchClusterCount(int clusterCount)
    {
        this->treeBranchClusterCount->setValue(Ogre::Math::Clamp(clusterCount, 1, 64));
        this->regenerateTrees();
    }

    int ProceduralPlatformComponent::getTreeBranchClusterCount(void) const
    {
        return this->treeBranchClusterCount->getInt();
    }

    void ProceduralPlatformComponent::setTreeScaleVariation(Ogre::Real scaleVariation)
    {
        this->treeScaleVariation->setValue(Ogre::Math::Clamp(scaleVariation, 0.0f, 0.95f));
        this->regenerateTrees();
    }

    Ogre::Real ProceduralPlatformComponent::getTreeScaleVariation(void) const
    {
        return this->treeScaleVariation->getReal();
    }

    void ProceduralPlatformComponent::setStreamDistance(Ogre::Real streamDistance)
    {
        this->streamDistance->setValue(Ogre::Math::Clamp(streamDistance, 0.0f, 1000.0f));
        this->streamTimer = 0.0f;
        this->regenerateGrass();
        this->regenerateTrees();
    }

    Ogre::Real ProceduralPlatformComponent::getStreamDistance(void) const
    {
        return this->streamDistance->getReal();
    }

    void ProceduralPlatformComponent::setTreeGapsX(const Ogre::String& treeGapsX)
    {
        this->treeGapsX->setValue(treeGapsX);
        this->parseTreeGapsX();
        this->regenerateTrees();
    }

    void ProceduralPlatformComponent::parseTreeGapsX(void)
    {
        this->treeGapRanges.clear();
        const Ogre::StringVector ranges = Ogre::StringUtil::split(this->treeGapsX->getString(), ";");
        for (const Ogre::String& range : ranges)
        {
            const Ogre::StringVector bounds = Ogre::StringUtil::split(range, ":");
            if (2 != bounds.size())
            {
                continue;
            }
            const Ogre::Real first = Ogre::StringConverter::parseReal(bounds[0]);
            const Ogre::Real second = Ogre::StringConverter::parseReal(bounds[1]);
            this->treeGapRanges.emplace_back(std::min(first, second), std::max(first, second));
        }
    }

    Ogre::String ProceduralPlatformComponent::getTreeGapsX(void) const
    {
        return this->treeGapsX->getString();
    }

    void ProceduralPlatformComponent::setCurveSubdivisions(int subdivisions)
    {
        this->curveSubdivisions->setValue(std::max(1, subdivisions));
        if (false == this->platformSegments.empty())
        {
            this->rebuildMesh();
        }
    }

    int ProceduralPlatformComponent::getCurveSubdivisions(void) const
    {
        return this->curveSubdivisions->getInt();
    }

    void ProceduralPlatformComponent::setSurfaceDatablock(const Ogre::String& datablock)
    {
        this->surfaceDatablock->setValue(datablock);

        if (nullptr != this->platformItem)
        {
            GraphicsModule::RenderCommand renderCommand = [this, datablock]()
            {
                if (false == datablock.empty() && this->platformItem->getNumSubItems() >= 1)
                {
                    Ogre::HlmsDatablock* db = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(datablock);
                    if (nullptr != db)
                    {
                        this->platformItem->getSubItem(0)->setDatablock(db);
                    }
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ProceduralPlatformComponent::setSurfaceDatablock");
        }
    }

    Ogre::String ProceduralPlatformComponent::getSurfaceDatablock(void) const
    {
        return this->surfaceDatablock->getString();
    }

    void ProceduralPlatformComponent::setGroundDatablock(const Ogre::String& datablock)
    {
        this->groundDatablock->setValue(datablock);

        // Submesh 1 (ground) AND submesh 2 (junction fill) both mirror this - there is no
        // separate Junction Datablock property, junction geometry always reuses Ground.
        if (nullptr != this->platformItem && this->platformItem->getNumSubItems() >= 2)
        {
            const Ogre::String dbToUse = datablock.empty() ? this->surfaceDatablock->getString() : datablock;
            GraphicsModule::RenderCommand renderCommand = [this, dbToUse]()
            {
                if (false == dbToUse.empty())
                {
                    Ogre::HlmsDatablock* db = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(dbToUse);
                    if (nullptr != db)
                    {
                        this->platformItem->getSubItem(1)->setDatablock(db);
                    }
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ProceduralPlatformComponent::setGroundDatablock");
        }
    }

    Ogre::String ProceduralPlatformComponent::getGroundDatablock(void) const
    {
        return this->groundDatablock->getString();
    }

    void ProceduralPlatformComponent::setSurfaceUVTiling(const Ogre::Vector2& tiling)
    {
        this->surfaceUVTiling->setValue(tiling);
        if (false == this->platformSegments.empty())
        {
            this->rebuildMesh();
        }
    }

    Ogre::Vector2 ProceduralPlatformComponent::getSurfaceUVTiling(void) const
    {
        return this->surfaceUVTiling->getVector2();
    }

    void ProceduralPlatformComponent::setGroundUVTiling(const Ogre::Vector2& tiling)
    {
        this->groundUVTiling->setValue(tiling);
        if (false == this->platformSegments.empty())
        {
            this->rebuildMesh();
        }
    }

    Ogre::Vector2 ProceduralPlatformComponent::getGroundUVTiling(void) const
    {
        return this->groundUVTiling->getVector2();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Convert To Mesh / Export
    ///////////////////////////////////////////////////////////////////////////////////////////////

    bool ProceduralPlatformComponent::convertToMeshApply(void)
    {
        if (this->platformSegments.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Cannot convert to mesh: No platform segments exist! Create a platform first before converting.");
            return false;
        }

        if (nullptr == this->platformMesh || nullptr == this->platformItem)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Cannot convert to mesh: Platform mesh not generated! The platform may be in an invalid state.");
            return false;
        }

        if (this->platformMesh->getNumSubMeshes() == 0)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Cannot convert to mesh: Mesh has no submeshes!");
            return false;
        }

        Ogre::String meshName = "Platform_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + ".mesh";

        if (!Ogre::StringUtil::endsWith(meshName, ".mesh", true))
        {
            meshName += ".mesh";
        }

        auto filePathNames = Core::getSingletonPtr()->getSectionPath("Procedural");

        if (true == filePathNames.empty())
        {
            return false;
        }
        Ogre::String fullPath = filePathNames[0] + "/" + meshName;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Converting procedural platform to static mesh: " + meshName);

        if (!this->exportMesh(fullPath))
        {
            return false;
        }

        Ogre::String capturedMeshName = meshName;
        GameObjectPtr capturedGameObjectPtr = this->gameObjectPtr;
        unsigned int capturedComponentIndex = this->getIndex();

        Ogre::String surfaceDbName = this->surfaceDatablock->getString();
        Ogre::String groundDbName = this->groundDatablock->getString();

        Ogre::Vector3 currentPosition = this->gameObjectPtr->getPosition();
        Ogre::Quaternion currentOrientation = this->gameObjectPtr->getOrientation();
        Ogre::Vector3 currentScale = this->gameObjectPtr->getScale();

        NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.5f));

        auto conversionFunction = [this, capturedMeshName, capturedGameObjectPtr, capturedComponentIndex, surfaceDbName, groundDbName, currentPosition, currentOrientation, currentScale]()
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Loading converted mesh: " + capturedMeshName);

            Ogre::MeshPtr loadedMesh;
            try
            {
                loadedMesh = Ogre::MeshManager::getSingleton().load(capturedMeshName, "Procedural");
            }
            catch (Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Failed to load exported mesh: " + e.getFullDescription());
                return;
            }

            if (loadedMesh.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Loaded mesh is null!");
                return;
            }

            Ogre::Item* newItem = nullptr;

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, capturedGameObjectPtr, loadedMesh, surfaceDbName, groundDbName, &newItem]()
            {
                newItem = capturedGameObjectPtr->getSceneManager()->createItem(loadedMesh, (true == capturedGameObjectPtr->getSceneNode()->isStatic()) ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC);

                if (newItem->getNumSubItems() >= 1 && !surfaceDbName.empty())
                {
                    Ogre::HlmsDatablock* surfaceDb = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(surfaceDbName);
                    if (nullptr != surfaceDb)
                    {
                        newItem->getSubItem(0)->setDatablock(surfaceDb);
                    }
                }

                // Submesh 1 (ground) and submesh 2 (junction fill, if present) both mirror
                // the same datablock - there is no separate junction property.
                Ogre::String groundOrFallback = groundDbName.empty() ? surfaceDbName : groundDbName;
                if (!groundOrFallback.empty())
                {
                    Ogre::HlmsDatablock* groundDb = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(groundOrFallback);
                    if (nullptr != groundDb)
                    {
                        if (newItem->getNumSubItems() >= 2)
                        {
                            newItem->getSubItem(1)->setDatablock(groundDb);
                        }
                    }
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformComponent::convertToMesh_createItem");

            if (nullptr == newItem)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Failed to create Item from mesh!");
                return;
            }

            this->destroyPreviewMesh();
            this->destroyPlatformMesh();

            if (false == capturedGameObjectPtr->assignMesh(newItem))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Failed to assign mesh to GameObject!");
                return;
            }

            capturedGameObjectPtr->getSceneNode()->setPosition(currentPosition);
            capturedGameObjectPtr->getSceneNode()->setOrientation(currentOrientation);
            capturedGameObjectPtr->getSceneNode()->setScale(currentScale);

            boost::shared_ptr<EventDataDeleteComponent> eventDataDeleteComponent(new EventDataDeleteComponent(capturedGameObjectPtr->getId(), "ProceduralPlatformComponent", capturedComponentIndex));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataDeleteComponent);

            capturedGameObjectPtr->deleteComponentByIndex(capturedComponentIndex);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Conversion complete: static mesh file " + capturedMeshName + ", SAVE YOUR SCENE to persist this change!");
        };

        NOWA::ProcessPtr closureProcess(new NOWA::ClosureProcess(conversionFunction));
        delayProcess->attachChild(closureProcess);
        NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);

        boost::shared_ptr<EventDataRefreshGui> eventDataRefreshGui(new EventDataRefreshGui());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshGui);

        return true;
    }

    bool ProceduralPlatformComponent::exportMesh(const Ogre::String& filename)
    {
        if (nullptr == this->platformMesh)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] No mesh to export!");
            return false;
        }

        try
        {
            Ogre::MeshSerializer serializer(Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager());
            serializer.exportMesh(this->platformMesh.get(), filename);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Exported mesh to: " + filename);
            return true;
        }
        catch (Ogre::Exception& e)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Export failed: " + e.getFullDescription());
            return false;
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Path persistence
    //
    // ARCHITECTURE CHANGE: the per-GameObject "Platform_<id>.platformdata" side car file is
    // gone, together with getPlatformDataFilePath/savePlatformDataToFile/
    // loadPlatformDataFromFile/deletePlatformDataFile. A level with 30 platforms used to drop
    // 30 binary files into the project folder, all of which had to be kept in sync with the
    // scene by hand (copy a scene, rename it, move it to another machine - the paths stayed
    // behind). The path now travels inside the scene XML itself, as a base64 "Path Data"
    // property written by writeXML and read by init().
    //
    // What is serialised shrank accordingly: ONLY the authored path (segments, control points,
    // platform origin). The vertex and index buffers the file also carried were a load-time
    // optimisation whose price was too high - see handleSceneParsed for why restoring geometry
    // from a cache is what made grass and trees disappear on reload. The mesh is swept from
    // the path instead, every time.
    //
    // The in-memory blob used by getPlatformData/setPlatformData further down is a DIFFERENT
    // format and keeps its mesh buffers: it never leaves the process, an undo step lands in a
    // component whose attributes cannot have changed underneath it, so the cached geometry is
    // guaranteed to match and restoring it is cheaper than a sweep.
    ///////////////////////////////////////////////////////////////////////////////////////////////

    namespace
    {
        // Plain RFC 4648 base64 with '=' padding, kept local on purpose. It is the only place
        // in this component that needs it, and an own copy means the scene file format cannot
        // change underneath the component if some shared helper ever switches to the URL-safe
        // alphabet or drops padding.
        const char* const platformBase64Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

        Ogre::String encodePlatformBase64(const std::vector<unsigned char>& data)
        {
            Ogre::String result;
            result.reserve(((data.size() + 2) / 3) * 4);

            size_t i = 0;
            while (i + 2 < data.size())
            {
                const uint32_t triple = (static_cast<uint32_t>(data[i]) << 16) | (static_cast<uint32_t>(data[i + 1]) << 8) | static_cast<uint32_t>(data[i + 2]);

                result += platformBase64Alphabet[(triple >> 18) & 0x3F];
                result += platformBase64Alphabet[(triple >> 12) & 0x3F];
                result += platformBase64Alphabet[(triple >> 6) & 0x3F];
                result += platformBase64Alphabet[triple & 0x3F];

                i += 3;
            }

            const size_t remaining = data.size() - i;

            if (1 == remaining)
            {
                const uint32_t triple = static_cast<uint32_t>(data[i]) << 16;

                result += platformBase64Alphabet[(triple >> 18) & 0x3F];
                result += platformBase64Alphabet[(triple >> 12) & 0x3F];
                result += "==";
            }
            else if (2 == remaining)
            {
                const uint32_t triple = (static_cast<uint32_t>(data[i]) << 16) | (static_cast<uint32_t>(data[i + 1]) << 8);

                result += platformBase64Alphabet[(triple >> 18) & 0x3F];
                result += platformBase64Alphabet[(triple >> 12) & 0x3F];
                result += platformBase64Alphabet[(triple >> 6) & 0x3F];
                result += '=';
            }

            return result;
        }

        // Returns false only on a character that cannot appear in base64 at all. Whitespace is
        // tolerated because an XML editor may have wrapped the attribute across lines, and '='
        // simply ends the payload. A truncated (but otherwise valid) string decodes to fewer
        // bytes - that case is caught by the bounds-checked reader in deserializePathData,
        // which is where a meaningful error message can be produced.
        bool decodePlatformBase64(const Ogre::String& encoded, std::vector<unsigned char>& outData)
        {
            outData.clear();
            outData.reserve((encoded.size() / 4) * 3);

            uint32_t accumulator = 0;
            int bitsCollected = 0;

            for (size_t i = 0; i < encoded.size(); ++i)
            {
                const char c = encoded[i];

                if (' ' == c || '\t' == c || '\r' == c || '\n' == c)
                {
                    continue;
                }
                if ('=' == c)
                {
                    break;
                }

                int value = -1;

                if (c >= 'A' && c <= 'Z')
                {
                    value = c - 'A';
                }
                else if (c >= 'a' && c <= 'z')
                {
                    value = c - 'a' + 26;
                }
                else if (c >= '0' && c <= '9')
                {
                    value = c - '0' + 52;
                }
                else if ('+' == c)
                {
                    value = 62;
                }
                else if ('/' == c)
                {
                    value = 63;
                }
                else
                {
                    return false;
                }

                accumulator = (accumulator << 6) | static_cast<uint32_t>(value);
                bitsCollected += 6;

                if (bitsCollected >= 8)
                {
                    bitsCollected -= 8;
                    outData.push_back(static_cast<unsigned char>((accumulator >> bitsCollected) & 0xFF));
                }
            }

            return true;
        }
    } // namespace

    Ogre::String ProceduralPlatformComponent::serializePathData(void) const
    {
        if (true == this->platformSegments.empty())
        {
            return "";
        }

        // Layout, little endian throughout. The per-control-point part is byte for byte what
        // the old .platformdata file wrote, so the numbers themselves did not change - only
        // the header in front of them and where the whole thing ends up:
        //
        //   uint32 version                 (PATHDATA_VERSION)
        //   uint32 numSegments
        //   float  platformOrigin.x, .y, .z
        //   per segment:
        //     uint8  isCurved
        //     float  curvature
        //     uint32 numControlPoints
        //     per control point:
        //       float position.x, position.y, position.z, rawHeight, smoothedHeight
        //
        // renderZ, distFromStart, skipFrontCap and skipBackCap are deliberately NOT written.
        // All four are derived values that rebuildMesh recomputes from scratch on every sweep
        // (renderZ is the ramped depth, distFromStart a UV running total, the two cap flags a
        // reversal-cut bookkeeping detail), so storing them could only ever create a way for
        // the scene file to disagree with the geometry it describes.
        size_t totalSize = 4 + 4 + 12;

        for (const auto& seg : this->platformSegments)
        {
            totalSize += 1;
            totalSize += 4;
            totalSize += 4;
            totalSize += seg.controlPoints.size() * 20;
        }

        std::vector<unsigned char> buffer(totalSize);
        size_t off = 0;

        uint32_t version = PATHDATA_VERSION;
        uint32_t numSegments = static_cast<uint32_t>(this->platformSegments.size());

        memcpy(&buffer[off], &version, 4);
        off += 4;
        memcpy(&buffer[off], &numSegments, 4);
        off += 4;

        // platformOrigin is the live value while the path is being edited, cachedPlatformOrigin
        // the copy createPlatformMesh takes on every rebuild. They agree everywhere except
        // before the very first mesh exists, which is what the fallback covers.
        const Ogre::Vector3 origin = (true == this->hasPlatformOrigin) ? this->platformOrigin : this->cachedPlatformOrigin;

        memcpy(&buffer[off], &origin.x, 4);
        off += 4;
        memcpy(&buffer[off], &origin.y, 4);
        off += 4;
        memcpy(&buffer[off], &origin.z, 4);
        off += 4;

        for (const auto& seg : this->platformSegments)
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
                memcpy(&buffer[off], &cp.rawHeight, 4);
                off += 4;
                memcpy(&buffer[off], &cp.smoothedHeight, 4);
                off += 4;
            }
        }

        return encodePlatformBase64(buffer);
    }

    bool ProceduralPlatformComponent::deserializePathData(const Ogre::String& encodedData)
    {
        std::vector<unsigned char> buffer;

        if (false == decodePlatformBase64(encodedData, buffer))
        {
            return false;
        }

        if (buffer.size() < 8)
        {
            return false;
        }

        size_t off = 0;
        bool ok = true;

        // Every read goes through this, so a truncated or hand-edited property cannot walk off
        // the end of the buffer. The first read that does not fit poisons the flag and all
        // following ones become no-ops, which keeps the parse loop below free of an error check
        // after every single field.
        auto readBytes = [&buffer, &off, &ok](void* destination, size_t byteCount)
        {
            if (false == ok || off + byteCount > buffer.size())
            {
                ok = false;
                return;
            }

            memcpy(destination, &buffer[off], byteCount);
            off += byteCount;
        };

        uint32_t version = 0;
        uint32_t numSegments = 0;

        readBytes(&version, 4);
        readBytes(&numSegments, 4);

        if (false == ok || (version != PATHDATA_VERSION && version != 1u))
        {
            return false;
        }

        const bool hasStoredOrigin = (version >= 2);

        Ogre::Vector3 origin = Ogre::Vector3::ZERO;
        if (true == hasStoredOrigin)
        {
            readBytes(&origin.x, 4);
            readBytes(&origin.y, 4);
            readBytes(&origin.z, 4);
        }

        // Parsed into a local list first and only committed once the whole blob turned out to
        // be readable. A half-restored path is worse than no path at all: it would look like a
        // shortened platform, and the next scene save would happily write that truncation back
        // over the intact data.
        std::vector<PlatformSegment> parsedSegments;
        parsedSegments.reserve(numSegments);

        for (uint32_t i = 0; i < numSegments; ++i)
        {
            PlatformSegment seg;

            uint8_t curved = 0;
            readBytes(&curved, 1);
            seg.isCurved = (0 != curved);

            readBytes(&seg.curvature, 4);

            uint32_t numCPs = 0;
            readBytes(&numCPs, 4);

            if (false == ok)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Unexpected end of Path Data at segment " + Ogre::StringConverter::toString(i));
                return false;
            }

            // Checked BEFORE reserving: 20 bytes per control point is the minimum that still
            // has to be present, so a garbage count cannot make this allocate wildly before the
            // per-field bounds check would have caught it.
            if (off + static_cast<size_t>(numCPs) * 20 > buffer.size())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[ProceduralPlatformComponent] Path Data claims " + Ogre::StringConverter::toString(numCPs) + " control points in segment " + Ogre::StringConverter::toString(i) + ", which does not fit into the remaining buffer");
                return false;
            }

            seg.controlPoints.reserve(numCPs);

            for (uint32_t j = 0; j < numCPs; ++j)
            {
                PlatformControlPoint cp;

                readBytes(&cp.position.x, 4);
                readBytes(&cp.position.y, 4);
                readBytes(&cp.position.z, 4);
                readBytes(&cp.rawHeight, 4);
                readBytes(&cp.smoothedHeight, 4);

                // Seed the derived draw depth from the authored one, so anything that reads
                // renderZ before the first rebuildMesh (the segment overlay in particular)
                // sees the stored plane rather than 0.
                cp.renderZ = cp.position.z;
                cp.distFromStart = 0.0f;

                seg.controlPoints.push_back(cp);
            }

            parsedSegments.push_back(seg);
        }

        if (false == ok)
        {
            return false;
        }

        this->platformSegments = parsedSegments;

        if (false == hasStoredOrigin)
        {
            // Version 1 blobs have no origin. Reconstruct it the same way startPlatformPlacement
            // establishes it for a fresh path - from the first control point - so such a scene
            // loads in the right place instead of collapsing onto the world origin.
            if (false == this->platformSegments.empty() && false == this->platformSegments.front().controlPoints.empty())
            {
                const PlatformControlPoint& firstControlPoint = this->platformSegments.front().controlPoints.front();
                origin = Ogre::Vector3(firstControlPoint.position.x, firstControlPoint.rawHeight, firstControlPoint.position.z);
            }
        }

        this->platformOrigin = origin;
        this->cachedPlatformOrigin = origin;
        this->hasPlatformOrigin = (false == this->platformSegments.empty());

        // The old file format carried an explicit posSet byte at this point. Its only job is to
        // stop createPlatformMeshInternal from snapping the GameObject's scene node back onto
        // the stored origin, and deriving it is equivalent to storing it: a path that has
        // segments has been meshed at least once, so its node transform was already written to
        // the scene XML by the GameObject itself - and THAT transform is the authoritative one,
        // because the object may well have been dragged around with the gizmo since.
        this->originPositionSet = (false == this->platformSegments.empty());

        return true;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Legacy import (read-only, one way)
    //
    // Everything below exists purely so scenes saved before "Path Data" existed keep their
    // platforms. It reads the old "Platform_<id>.platformdata" file and takes NOTHING but the
    // path out of it. The file is never written and never deleted - the migration is finished
    // the moment the user saves the scene, because writeXML then emits the path as a property
    // and init() will find it on the next load, which switches this whole code path off for
    // that platform. Once every scene in the project has been re-saved, this section and the
    // legacyPathDataMigrationPending flag can be deleted outright.
    ///////////////////////////////////////////////////////////////////////////////////////////////

    Ogre::String ProceduralPlatformComponent::getLegacyPlatformDataFilePath(void) const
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

        Ogre::String filename = "Platform_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + ".platformdata";

        return projectFilePath + "/" + filename;
    }

    bool ProceduralPlatformComponent::loadLegacyPlatformDataFile(void)
    {
        const Ogre::String filePath = this->getLegacyPlatformDataFilePath();

        std::ifstream inFile(filePath.c_str(), std::ios::binary);
        if (false == inFile.is_open())
        {
            // Not an error: a platform that was created and saved before this build but never
            // actually drawn has no file either.
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] No legacy platform data file to migrate: " + filePath);
            return false;
        }

        try
        {
            inFile.seekg(0, std::ios::end);
            const size_t fileSize = static_cast<size_t>(inFile.tellg());
            inFile.seekg(0, std::ios::beg);

            std::vector<unsigned char> buffer(fileSize);
            if (fileSize > 0)
            {
                inFile.read(reinterpret_cast<char*>(buffer.data()), fileSize);
            }
            inFile.close();

            if (true == inFile.fail())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Legacy read failed: " + filePath);
                return false;
            }

            size_t off = 0;
            bool ok = true;

            // Same bounds-checked reader deserializePathData uses, for the same reason: this
            // parses a file nobody validates any more.
            auto readBytes = [&buffer, &off, &ok](void* destination, size_t byteCount)
            {
                if (false == ok || off + byteCount > buffer.size())
                {
                    ok = false;
                    return;
                }

                memcpy(destination, &buffer[off], byteCount);
                off += byteCount;
            };

            uint32_t magic = 0;
            uint32_t version = 0;

            readBytes(&magic, 4);
            readBytes(&version, 4);

            if (false == ok || magic != PLATFORMDATA_MAGIC)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Bad magic in legacy file: " + filePath);
                return false;
            }

            // BOTH historical layouts are accepted here, unlike the old loader which rejected
            // version 1 outright. This is a one-shot rescue of data that cannot be recreated by
            // hand, so it is worth reading the older shape too - and the difference is a pure
            // header matter: version 1 carried two extra counts for the junction buffers that
            // were later removed (49-byte header), version 2 does not (41 bytes). The segment
            // block that follows is identical in both, which is all this function wants.
            if (version != 1u && version != 2u)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Unsupported legacy version " + Ogre::StringConverter::toString(version) + " in: " + filePath);
                return false;
            }

            Ogre::Vector3 origin = Ogre::Vector3::ZERO;
            readBytes(&origin.x, 4);
            readBytes(&origin.y, 4);
            readBytes(&origin.z, 4);

            uint32_t numSegments = 0;
            readBytes(&numSegments, 4);

            // The four (version 2) or six (version 1) mesh counts are read past and thrown
            // away, along with the vertex and index blocks they describe at the end of the
            // file. The mesh is swept from the path, so caching it was the part of this format
            // that is deliberately not coming back.
            uint32_t discardedCount = 0;
            const int numDiscardedCounts = (1u == version) ? 6 : 4;

            for (int i = 0; i < numDiscardedCounts; ++i)
            {
                readBytes(&discardedCount, 4);
            }

            uint8_t posSet = 0;
            readBytes(&posSet, 1);

            if (false == ok)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Legacy file header truncated: " + filePath);
                return false;
            }

            std::vector<PlatformSegment> parsedSegments;
            parsedSegments.reserve(numSegments);

            for (uint32_t i = 0; i < numSegments; ++i)
            {
                PlatformSegment seg;

                uint8_t curved = 0;
                readBytes(&curved, 1);
                seg.isCurved = (0 != curved);

                readBytes(&seg.curvature, 4);

                uint32_t numCPs = 0;
                readBytes(&numCPs, 4);

                if (false == ok || off + static_cast<size_t>(numCPs) * 20 > buffer.size())
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Legacy file truncated at segment " + Ogre::StringConverter::toString(i));
                    return false;
                }

                seg.controlPoints.reserve(numCPs);

                for (uint32_t j = 0; j < numCPs; ++j)
                {
                    PlatformControlPoint cp;

                    readBytes(&cp.position.x, 4);
                    readBytes(&cp.position.y, 4);
                    readBytes(&cp.position.z, 4);
                    readBytes(&cp.rawHeight, 4);
                    readBytes(&cp.smoothedHeight, 4);

                    cp.renderZ = cp.position.z;
                    cp.distFromStart = 0.0f;

                    seg.controlPoints.push_back(cp);
                }

                parsedSegments.push_back(seg);
            }

            if (false == ok)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Legacy file truncated in segment block: " + filePath);
                return false;
            }

            this->platformSegments = parsedSegments;

            this->platformOrigin = origin;
            this->cachedPlatformOrigin = origin;
            this->hasPlatformOrigin = (false == this->platformSegments.empty());
            this->originPositionSet = (0 != posSet);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] MIGRATED " + Ogre::StringConverter::toString(this->platformSegments.size()) + " segments from legacy file " + filePath +
                                                                                    " - SAVE THE SCENE to store the path as Path Data in the scene file; after that the file is no longer read and can be deleted.");

            return true;
        }
        catch (const std::exception& e)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Exception migrating legacy file: " + Ogre::String(e.what()));
            return false;
        }
    }

    std::vector<unsigned char> ProceduralPlatformComponent::getPlatformData(void) const
    {
        std::vector<unsigned char> result;

        if (this->platformSegments.empty() && this->cachedSurfaceVertices.empty())
        {
            return result;
        }

        uint32_t numSegments = static_cast<uint32_t>(this->platformSegments.size());
        uint32_t numSurfaceVerts = static_cast<uint32_t>(this->cachedNumSurfaceVertices);
        uint32_t numSurfaceIdx = static_cast<uint32_t>(this->cachedSurfaceIndices.size());
        uint32_t numGroundVerts = static_cast<uint32_t>(this->cachedNumGroundVertices);
        uint32_t numGroundIdx = static_cast<uint32_t>(this->cachedGroundIndices.size());

        const size_t floatsPerVertex = 8;

        size_t segmentDataSize = 0;
        for (const auto& seg : this->platformSegments)
        {
            segmentDataSize += 1;
            segmentDataSize += 4;
            segmentDataSize += 4;
            segmentDataSize += seg.controlPoints.size() * 20;
        }

        // 41 bytes: magic(4) version(4) origin(12) numSegments(4) surfaceVerts(4)
        // surfaceIdx(4) groundVerts(4) groundIdx(4) posSet(1). This is the UNDO/REDO blob,
        // not the scene property - see serializePathData for the much smaller path-only
        // format that goes into the XML.
        size_t headerSize = 41;
        size_t surfaceVertBytes = numSurfaceVerts * floatsPerVertex * sizeof(float);
        size_t surfaceIdxBytes = numSurfaceIdx * sizeof(uint32_t);
        size_t groundVertBytes = numGroundVerts * floatsPerVertex * sizeof(float);
        size_t groundIdxBytes = numGroundIdx * sizeof(uint32_t);
        size_t totalSize = headerSize + segmentDataSize + surfaceVertBytes + surfaceIdxBytes + groundVertBytes + groundIdxBytes;

        result.resize(totalSize);
        size_t off = 0;

        uint32_t magic = PLATFORMDATA_MAGIC;
        uint32_t version = PLATFORMDATA_VERSION;
        memcpy(&result[off], &magic, 4);
        off += 4;
        memcpy(&result[off], &version, 4);
        off += 4;
        memcpy(&result[off], &this->cachedPlatformOrigin.x, 4);
        off += 4;
        memcpy(&result[off], &this->cachedPlatformOrigin.y, 4);
        off += 4;
        memcpy(&result[off], &this->cachedPlatformOrigin.z, 4);
        off += 4;
        memcpy(&result[off], &numSegments, 4);
        off += 4;
        memcpy(&result[off], &numSurfaceVerts, 4);
        off += 4;
        memcpy(&result[off], &numSurfaceIdx, 4);
        off += 4;
        memcpy(&result[off], &numGroundVerts, 4);
        off += 4;
        memcpy(&result[off], &numGroundIdx, 4);
        off += 4;

        uint8_t posSet = this->originPositionSet ? 1 : 0;
        result[off++] = posSet;

        for (const auto& seg : this->platformSegments)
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
                memcpy(&result[off], &cp.rawHeight, 4);
                off += 4;
                memcpy(&result[off], &cp.smoothedHeight, 4);
                off += 4;
            }
        }

        if (surfaceVertBytes > 0)
        {
            memcpy(&result[off], this->cachedSurfaceVertices.data(), surfaceVertBytes);
        }
        off += surfaceVertBytes;

        if (surfaceIdxBytes > 0)
        {
            memcpy(&result[off], this->cachedSurfaceIndices.data(), surfaceIdxBytes);
        }
        off += surfaceIdxBytes;

        if (groundVertBytes > 0)
        {
            memcpy(&result[off], this->cachedGroundVertices.data(), groundVertBytes);
        }
        off += groundVertBytes;

        if (groundIdxBytes > 0)
        {
            memcpy(&result[off], this->cachedGroundIndices.data(), groundIdxBytes);
        }
        off += groundIdxBytes;

        return result;
    }

    void ProceduralPlatformComponent::setPlatformData(const std::vector<unsigned char>& data)
    {
        this->destroyPlatformMesh();

        if (data.empty())
        {
            this->platformSegments.clear();
            this->cachedSurfaceVertices.clear();
            this->cachedSurfaceIndices.clear();
            this->cachedGroundVertices.clear();
            this->cachedGroundIndices.clear();
            this->cachedNumSurfaceVertices = 0;
            this->cachedNumGroundVertices = 0;
            this->hasPlatformOrigin = false;
            this->updateContinuationPoint();
            return;
        }

        if (data.size() < 49)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] setPlatformData: buffer too small");
            return;
        }

        size_t off = 0;

        uint32_t magic, version;
        memcpy(&magic, &data[off], 4);
        off += 4;
        memcpy(&version, &data[off], 4);
        off += 4;

        if (magic != PLATFORMDATA_MAGIC || version != PLATFORMDATA_VERSION)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] setPlatformData: invalid magic/version");
            return;
        }

        Ogre::Vector3 origin;
        memcpy(&origin.x, &data[off], 4);
        off += 4;
        memcpy(&origin.y, &data[off], 4);
        off += 4;
        memcpy(&origin.z, &data[off], 4);
        off += 4;

        uint32_t numSegments, numSurfaceVerts, numSurfaceIdx, numGroundVerts, numGroundIdx;
        memcpy(&numSegments, &data[off], 4);
        off += 4;
        memcpy(&numSurfaceVerts, &data[off], 4);
        off += 4;
        memcpy(&numSurfaceIdx, &data[off], 4);
        off += 4;
        memcpy(&numGroundVerts, &data[off], 4);
        off += 4;
        memcpy(&numGroundIdx, &data[off], 4);
        off += 4;

        uint8_t posSet = data[off++];
        this->originPositionSet = (posSet != 0);

        this->platformSegments.clear();
        for (uint32_t i = 0; i < numSegments; ++i)
        {
            if (off >= data.size())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] setPlatformData: unexpected end of buffer at segment " + Ogre::StringConverter::toString(i));
                return;
            }

            PlatformSegment seg;
            seg.isCurved = (data[off++] != 0);

            memcpy(&seg.curvature, &data[off], 4);
            off += 4;

            uint32_t numCPs;
            memcpy(&numCPs, &data[off], 4);
            off += 4;

            for (uint32_t j = 0; j < numCPs; ++j)
            {
                PlatformControlPoint cp;
                memcpy(&cp.position.x, &data[off], 4);
                off += 4;
                memcpy(&cp.position.y, &data[off], 4);
                off += 4;
                memcpy(&cp.position.z, &data[off], 4);
                // Seed the derived draw depth from the authored one, so anything that reads
                // renderZ before the first rebuildMesh (the segment overlay in particular)
                // sees the stored plane rather than 0.
                cp.renderZ = cp.position.z;
                off += 4;
                memcpy(&cp.rawHeight, &data[off], 4);
                off += 4;
                memcpy(&cp.smoothedHeight, &data[off], 4);
                off += 4;
                cp.distFromStart = 0.0f;
                seg.controlPoints.push_back(cp);
            }

            this->platformSegments.push_back(seg);
        }

        this->cachedPlatformOrigin = origin;
        this->platformOrigin = origin;
        this->hasPlatformOrigin = (numSegments > 0);

        const size_t floatsPerVertex = 8;
        size_t surfaceVertBytes = numSurfaceVerts * floatsPerVertex * sizeof(float);
        size_t surfaceIdxBytes = numSurfaceIdx * sizeof(uint32_t);
        size_t groundVertBytes = numGroundVerts * floatsPerVertex * sizeof(float);
        size_t groundIdxBytes = numGroundIdx * sizeof(uint32_t);
        if (off + surfaceVertBytes + surfaceIdxBytes + groundVertBytes + groundIdxBytes > data.size())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] setPlatformData: buffer too small for vertex data");
            return;
        }

        this->cachedSurfaceVertices.resize(numSurfaceVerts * floatsPerVertex);
        this->cachedSurfaceIndices.resize(numSurfaceIdx);
        this->cachedGroundVertices.resize(numGroundVerts * floatsPerVertex);
        this->cachedGroundIndices.resize(numGroundIdx);

        if (surfaceVertBytes > 0)
        {
            memcpy(this->cachedSurfaceVertices.data(), &data[off], surfaceVertBytes);
        }
        off += surfaceVertBytes;

        if (surfaceIdxBytes > 0)
        {
            memcpy(this->cachedSurfaceIndices.data(), &data[off], surfaceIdxBytes);
        }
        off += surfaceIdxBytes;

        if (groundVertBytes > 0)
        {
            memcpy(this->cachedGroundVertices.data(), &data[off], groundVertBytes);
        }
        off += groundVertBytes;

        if (groundIdxBytes > 0)
        {
            memcpy(this->cachedGroundIndices.data(), &data[off], groundIdxBytes);
        }
        off += groundIdxBytes;

        this->cachedNumSurfaceVertices = numSurfaceVerts;
        this->cachedNumGroundVertices = numGroundVerts;

        if (numSurfaceVerts > 0 || numGroundVerts > 0)
        {
            std::vector<float> sv = this->cachedSurfaceVertices;
            std::vector<Ogre::uint32> si = this->cachedSurfaceIndices;
            std::vector<float> gv = this->cachedGroundVertices;
            std::vector<Ogre::uint32> gi = this->cachedGroundIndices;
            size_t nsv = this->cachedNumSurfaceVertices;
            size_t ngv = this->cachedNumGroundVertices;

            GraphicsModule::RenderCommand renderCommand = [this, sv, si, nsv, gv, gi, ngv, origin]()
            {
                this->createPlatformMeshInternal(sv, si, nsv, gv, gi, ngv, origin);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformComponent::setPlatformData");
        }

        this->updateContinuationPoint();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] setPlatformData: restored " + Ogre::StringConverter::toString(numSegments) + " segments, " + Ogre::StringConverter::toString(numSurfaceVerts) +
                                                                               " surface verts, " + Ogre::StringConverter::toString(numGroundVerts) + " ground verts");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Segment Mode
    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralPlatformComponent::setEditMode(const Ogre::String& editModeStr)
    {
        this->editMode->setListSelectedValue(editModeStr);
        this->selectedSegmentIndex = -1;

        if (this->getEditModeEnum() == EditMode::SEGMENT && this->buildState == BuildState::DRAGGING)
        {
            this->cancelPlatform();
        }

        if (this->getEditModeEnum() == EditMode::SEGMENT)
        {
            // One-shot resync against the GameObject's actual current transform, exactly
            // once per Segment-mode entry - mirrors ProceduralRoadComponent's identical
            // resync (covers the case where the user moved/rotated the GameObject node
            // externally after building the platform, e.g. via the normal move/rotate
            // gizmo). No ground-height cache to invalidate afterward - platform has no
            // terrain dependency at all (see the class doc comment).
            if (true == this->hasPlatformOrigin && nullptr != this->gameObjectPtr)
            {
                Ogre::SceneNode* node = this->gameObjectPtr->getSceneNode();
                if (nullptr != node)
                {
                    const Ogre::Vector3 liveWorldPos = node->_getDerivedPositionUpdated();
                    const Ogre::Quaternion liveOrientation = node->_getDerivedOrientationUpdated();

                    const Ogre::Vector3 expectedWorldPos = this->platformFrame * this->platformOrigin;
                    const bool positionChanged = false == MathHelper::getInstance()->vector3Equals(liveWorldPos, expectedWorldPos, 0.01f);
                    const bool orientationChanged = false == liveOrientation.equals(this->platformFrame, Ogre::Radian(0.001f));

                    if (true == positionChanged || true == orientationChanged)
                    {
                        const Ogre::Quaternion newFrame = liveOrientation;
                        const Ogre::Vector3 newPlatformOrigin = newFrame.Inverse() * liveWorldPos;
                        const Ogre::Vector3 delta = newPlatformOrigin - this->platformOrigin;

                        for (PlatformSegment& seg : this->platformSegments)
                        {
                            for (PlatformControlPoint& cp : seg.controlPoints)
                            {
                                cp.position.x += delta.x;
                                cp.rawHeight += delta.y;
                                cp.smoothedHeight += delta.y;
                            }
                        }
                        this->platformOrigin = newPlatformOrigin;
                        this->platformFrame = newFrame;
                        this->platformPlaneAnchor = liveWorldPos;

                        if (true == this->hasLoadedPlatformEndpoint)
                        {
                            this->loadedPlatformEndpoint.x += delta.x;
                            this->loadedPlatformEndpointHeight += delta.y;
                        }

                        this->rebuildMesh();
                    }
                }
            }

            // Claiming form. This is the component's own modify-setter, so it is where it
            // takes editing back from whichever sibling had it - symmetric with
            // MeshModifyComponent::setBrushName. The last modify-setter the user touches wins,
            // which is what "switch tool by picking its setting" should feel like.
            this->claimEditFocus();
        }
        else
        {
            this->claimEditFocus();
        }
    }

    ProceduralPlatformComponent::EditMode ProceduralPlatformComponent::getEditModeEnum(void) const
    {
        return (this->editMode->getListSelectedValue() == "Segment") ? EditMode::SEGMENT : EditMode::OBJECT;
    }

    void ProceduralPlatformComponent::deleteSelectedSegment(void)
    {
        if (this->selectedSegmentIndex < 0 || this->selectedSegmentIndex >= static_cast<int>(this->platformSegments.size()))
        {
            return;
        }

        std::vector<unsigned char> oldData = this->getPlatformData();

        this->platformSegments.erase(this->platformSegments.begin() + this->selectedSegmentIndex);
        this->selectedSegmentIndex = -1;

        if (this->platformSegments.empty())
        {
            this->destroyPlatformMesh();
            this->hasPlatformOrigin = false;
            this->hasLoadedPlatformEndpoint = false;
        }
        else
        {
            this->rebuildMesh();
            this->updateContinuationPoint();
        }
        this->regenerateGrass();
        this->regenerateTrees();

        this->scheduleSegmentOverlayUpdate();

        std::vector<unsigned char> newData = this->getPlatformData();

        boost::shared_ptr<EventDataCommandTransactionBegin> evtBegin(new EventDataCommandTransactionBegin("Delete Platform Segment"));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtBegin);

        boost::shared_ptr<EventDataPlatformModifyEnd> evtMod(new EventDataPlatformModifyEnd(oldData, newData, this->gameObjectPtr->getId()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtMod);

        boost::shared_ptr<EventDataCommandTransactionEnd> evtEnd(new EventDataCommandTransactionEnd());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtEnd);
    }

    int ProceduralPlatformComponent::findNearestSegmentOnScreen(Ogre::Real screenX, Ogre::Real screenY, Ogre::Real radius)
    {
        if (this->platformSegments.empty())
        {
            return -1;
        }

        int bestSeg = -1;
        Ogre::Real bestDist = radius; // only accept hits within radius

        // BUGFIX: renderZ (like position.z) is an ABSOLUTE local Z - it already contains the
        // working plane's own constant, because that is what raycastFixedPlane handed back
        // when the point was first placed. raycastFixedPlane's localZOffset, by contrast, is
        // a DELTA applied on top of that same plane. Passing renderZ in directly therefore
        // added the plane constant a second time and threw every pick plane far off into the
        // scene, so no segment was ever within radius and nothing could be selected at all.
        //
        // The delta is renderZ measured against the base plane's own local Z, which is zero
        // for any segment that has never been nudged - so an un-nudged platform picks exactly
        // as it did before any of this existed.
        const Ogre::Real baseLocalZ = (this->platformFrame.Inverse() * this->platformPlaneAnchor).z;

        for (size_t si = 0; si < this->platformSegments.size(); ++si)
        {
            const PlatformSegment& seg = this->platformSegments[si];
            if (seg.controlPoints.size() < 2)
            {
                continue;
            }

            // One plane per segment, at the depth this segment is drawn at. Averaging the
            // control points' renderZ rather than taking one of them keeps a segment that
            // spans part of a ramp centred on itself; the ramp only moves by a fraction of a
            // platform depth across a single segment, so the residual parallax within a
            // segment is far below the pick radius.
            Ogre::Real segZ = 0.0f;
            for (const PlatformControlPoint& cp : seg.controlPoints)
            {
                segZ += cp.renderZ;
            }
            segZ /= static_cast<Ogre::Real>(seg.controlPoints.size());

            Ogre::Vector3 hitPos = Ogre::Vector3::ZERO;
            if (false == this->raycastFixedPlane(screenX, screenY, hitPos, segZ - baseLocalZ))
            {
                continue;
            }
            hitPos = this->platformFrame.Inverse() * hitPos;

            for (size_t pi = 1; pi < seg.controlPoints.size(); ++pi)
            {
                Ogre::Vector2 a(seg.controlPoints[pi - 1].position.x, seg.controlPoints[pi - 1].smoothedHeight);
                Ogre::Vector2 b(seg.controlPoints[pi].position.x, seg.controlPoints[pi].smoothedHeight);
                Ogre::Vector2 p(hitPos.x, hitPos.y);

                Ogre::Vector2 ab = b - a;
                Ogre::Real abLen2 = ab.dotProduct(ab);
                Ogre::Real t = 0.0f;
                if (abLen2 > 1e-6f)
                {
                    t = Ogre::Math::Clamp((p - a).dotProduct(ab) / abLen2, 0.0f, 1.0f);
                }
                const Ogre::Real dist = (a + ab * t - p).length();

                if (dist < bestDist)
                {
                    bestDist = dist;
                    bestSeg = static_cast<int>(si);
                }
            }
        }
        return bestSeg;
    }

    void ProceduralPlatformComponent::createSegmentOverlay(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->segOverlayNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();

            this->segOverlayObject = this->gameObjectPtr->getSceneManager()->createManualObject();
            this->segOverlayObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
            this->segOverlayObject->setName("PlatformSegOverlay_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()));
            this->segOverlayObject->setQueryFlags(0u);
            this->segOverlayObject->setCastShadows(false);
            this->segOverlayNode->attachObject(this->segOverlayObject);
            this->segOverlayNode->setVisible(false);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "ProceduralPlatformComponent::createSegmentOverlay");
    }

    void ProceduralPlatformComponent::destroySegmentOverlay(void)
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
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "ProceduralPlatformComponent::destroySegmentOverlay");
    }

    void ProceduralPlatformComponent::scheduleSegmentOverlayUpdate(void)
    {
        if (true == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            return;
        }

        if (nullptr == this->segOverlayObject || nullptr == this->gameObjectPtr)
        {
            return;
        }

        const bool segmentMode = (this->getEditModeEnum() == EditMode::SEGMENT);

        if (false == segmentMode || true == this->platformSegments.empty())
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
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(hideCmd), "ProceduralPlatformComponent::segOverlay_hide");
            return;
        }

        // ── Build line geometry entirely on the main thread ─────────────────────
        // Heights come from stored smoothedHeight - exactly what the platform mesh was
        // built at, so the overlay always tracks the platform surface, no raycasting
        // needed. NOTE: unlike ProceduralRoadComponent's overlay, there are no left/right
        // "edge strip" lines - platform's path has no in-plane width to draw strips at (see
        // the class doc comment) - only the centerline and endpoint crosses are drawn.
        struct LV
        {
            Ogre::Vector3 pos;
            Ogre::ColourValue col;
        };
        std::vector<LV> lines;
        lines.reserve(this->platformSegments.size() * 16);

        const Ogre::Real pushZ = 0.05f; // slightly toward camera to avoid z-fighting with the platform surface
        const Ogre::Real crossR = std::max(0.15f, this->platformDepth->getReal() * 0.2f);

        const Ogre::ColourValue cGrey(0.35f, 0.35f, 0.35f, 1.0f);
        const Ogre::ColourValue cSelected(1.00f, 0.75f, 0.00f, 1.0f);
        const Ogre::ColourValue cEndpt(1.00f, 0.75f, 0.00f, 1.0f);

        auto addLine = [&](const Ogre::Vector3& a, const Ogre::Vector3& b, const Ogre::ColourValue& c)
        {
            lines.push_back({a, c});
            lines.push_back({b, c});
        };

        for (int si = 0; si < static_cast<int>(this->platformSegments.size()); ++si)
        {
            const PlatformSegment& seg = this->platformSegments[si];
            if (seg.controlPoints.size() < 2)
            {
                continue;
            }

            const PlatformControlPoint& cp0 = seg.controlPoints.front();
            const PlatformControlPoint& cp1 = seg.controlPoints.back();
            const bool selected = (si == this->selectedSegmentIndex);
            const Ogre::ColourValue& lineCol = selected ? cSelected : cGrey;

            const float segLen = std::abs(cp1.position.x - cp0.position.x);
            const int N = std::max(4, static_cast<int>(segLen / 2.0f) + 1);

            const float h0 = cp0.smoothedHeight;
            const float h1 = cp1.smoothedHeight;

            std::vector<Ogre::Vector3> path;
            path.reserve(N + 1);
            for (int k = 0; k <= N; ++k)
            {
                const float t = static_cast<float>(k) / static_cast<float>(N);
                // BUGFIX: renderZ + pushZ, not pushZ alone and not position.z - the overlay
                // node carries only orientation (no position offset, same as
                // ProceduralRoadComponent's), so these vertices must be full frame-local
                // coordinates including the real Z, or the line floats at the wrong depth.
                // renderZ specifically, because that is the depth the MESH is drawn at; using
                // the authored position.z left the overlay behind wherever the chain's depth
                // ramp had carried the surface away from it. It is interpolated between the
                // two control points for the same reason the x/height are.
                const float z0 = cp0.renderZ;
                const float z1 = cp1.renderZ;
                path.push_back(Ogre::Vector3(cp0.position.x + (cp1.position.x - cp0.position.x) * t, h0 + (h1 - h0) * t, z0 + (z1 - z0) * t + pushZ));
            }

            for (int k = 0; k < static_cast<int>(path.size()) - 1; ++k)
            {
                addLine(path[k], path[k + 1], lineCol);
            }

            if (selected)
            {
                for (const Ogre::Vector3& ep : {path.front(), path.back()})
                {
                    addLine(ep + Ogre::Vector3(-crossR, 0, 0), ep + Ogre::Vector3(crossR, 0, 0), cEndpt);
                    addLine(ep + Ogre::Vector3(0, -crossR, 0), ep + Ogre::Vector3(0, crossR, 0), cEndpt);
                }
            }
        }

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
            }
            catch (Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformComponent] Overlay begin() FAILED: " + e.getDescription());
            }

            if (this->segOverlayNode)
            {
                this->segOverlayNode->setOrientation(this->platformFrame);
                this->segOverlayNode->setVisible(true);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(drawCmd), "ProceduralPlatformComponent::segOverlay_draw");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Snapping
    ///////////////////////////////////////////////////////////////////////////////////////////////

    bool ProceduralPlatformComponent::detectSnapToOwnPlatform(const Ogre::Vector3& worldPos, Ogre::Real radius)
    {
        if (this->platformSegments.empty())
        {
            return false;
        }

        float bestDist = radius;
        int bestSeg = -1;
        Ogre::Vector3 bestPt;

        for (int si = 0; si < static_cast<int>(this->platformSegments.size()); ++si)
        {
            const PlatformSegment& seg = this->platformSegments[si];
            if (seg.controlPoints.size() < 2)
            {
                continue;
            }

            {
                const Ogre::Vector2 ep(seg.controlPoints.front().position.x, seg.controlPoints.front().smoothedHeight);
                const Ogre::Vector2 p(worldPos.x, worldPos.y);
                float dist = ep.distance(p);
                if (dist < bestDist)
                {
                    bestDist = dist;
                    bestSeg = si;
                    // BUGFIX: keep the stored point's real z (the fixed plane's constant),
                    // not a hardcoded 0 - this feeds updatePlatformPreview/confirmPlatform,
                    // and ultimately the snap-indicator circle, which need the true depth.
                    bestPt = Ogre::Vector3(seg.controlPoints.front().position.x, seg.controlPoints.front().smoothedHeight, seg.controlPoints.front().position.z);
                }
            }

            {
                const Ogre::Vector2 ep(seg.controlPoints.back().position.x, seg.controlPoints.back().smoothedHeight);
                const Ogre::Vector2 p(worldPos.x, worldPos.y);
                float dist = ep.distance(p);
                if (dist < bestDist)
                {
                    bestDist = dist;
                    bestSeg = si;
                    bestPt = Ogre::Vector3(seg.controlPoints.back().position.x, seg.controlPoints.back().smoothedHeight, seg.controlPoints.back().position.z);
                }
            }
        }

        this->isSnapToOwnPlatform = (bestSeg >= 0);
        this->snapToPlatformSegmentIdx = bestSeg;
        this->snapToPlatformPoint = bestPt;
        return this->isSnapToOwnPlatform;
    }

    void ProceduralPlatformComponent::scheduleSnapIndicatorUpdate(void)
    {
        if (nullptr == this->segOverlayObject)
        {
            return;
        }

        if (!this->isSnapToOwnPlatform)
        {
            // Only clear if we're not already drawing the segment-mode overlay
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

        // Circle drawn in the (x, height) plane at a small Z push toward the camera -
        // unlike ProceduralRoadComponent's ground-plane circle (pushed up in Y), platform's
        // "plane" already IS x/height, so the push is along Z instead.
        const Ogre::Vector3 centre = this->snapToPlatformPoint;
        const Ogre::Real r = 1.0f;
        const int segs = 16;
        const Ogre::Real pushZ = 0.1f;

        struct LV
        {
            Ogre::Vector3 pos;
            Ogre::ColourValue col;
        };
        std::vector<LV> lines;
        lines.reserve(segs * 2);

        const Ogre::ColourValue snapCol(0.0f, 1.0f, 0.5f, 1.0f);

        for (int k = 0; k < segs; ++k)
        {
            const float a0 = Ogre::Math::TWO_PI * k / segs;
            const float a1 = Ogre::Math::TWO_PI * (k + 1) / segs;
            // BUGFIX: centre.z + pushZ, not pushZ alone - centre.z is now correct since
            // detectSnapToOwnPlatform preserves the real z (see its own bugfix comment).
            lines.push_back({Ogre::Vector3(centre.x + r * std::cos(a0), centre.y + r * std::sin(a0), centre.z + pushZ), snapCol});
            lines.push_back({Ogre::Vector3(centre.x + r * std::cos(a1), centre.y + r * std::sin(a1), centre.z + pushZ), snapCol});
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
                this->segOverlayNode->setOrientation(this->platformFrame);
                this->segOverlayNode->setVisible(true);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "snapIndicator_draw");
    }

    void ProceduralPlatformComponent::splitSegmentAtPoint(int segIdx, float t, const Ogre::Vector3& splitWorldPos)
    {
        if (segIdx < 0 || segIdx >= static_cast<int>(this->platformSegments.size()))
        {
            return;
        }

        const PlatformSegment& original = this->platformSegments[segIdx];
        if (original.controlPoints.size() < 2)
        {
            return;
        }

        const Ogre::Vector3 localSplit = this->platformFrame.Inverse() * splitWorldPos;

        const size_t n = original.controlPoints.size();
        const float totalSegs = static_cast<float>(n - 1);
        const float scaledT = t * totalSegs;
        const size_t segPart = static_cast<size_t>(std::min(static_cast<float>(n - 2), std::floor(scaledT)));
        const float localT = scaledT - static_cast<float>(segPart);

        const PlatformControlPoint& cpA = original.controlPoints[segPart];
        const PlatformControlPoint& cpB = original.controlPoints[segPart + 1];

        PlatformControlPoint splitCP;
        // BUGFIX: keep localSplit.z (the fixed plane's real, generally-nonzero local Z),
        // not a hardcoded 0 - this control point is stored long-term in platformSegments,
        // unlike rebuildMesh's temporary local buffers where z is genuinely unused.
        splitCP.position = Ogre::Vector3(localSplit.x, 0.0f, localSplit.z);
        splitCP.rawHeight = cpA.rawHeight + (cpB.rawHeight - cpA.rawHeight) * localT;
        splitCP.smoothedHeight = cpA.smoothedHeight + (cpB.smoothedHeight - cpA.smoothedHeight) * localT;
        splitCP.distFromStart = 0.0f;

        PlatformSegment seg1;
        seg1.isCurved = original.isCurved;
        seg1.curvature = original.curvature;
        for (size_t i = 0; i <= segPart; ++i)
        {
            seg1.controlPoints.push_back(original.controlPoints[i]);
        }
        seg1.controlPoints.push_back(splitCP);

        PlatformSegment seg2;
        seg2.isCurved = original.isCurved;
        seg2.curvature = original.curvature;
        seg2.controlPoints.push_back(splitCP);
        for (size_t i = segPart + 1; i < n; ++i)
        {
            seg2.controlPoints.push_back(original.controlPoints[i]);
        }

        this->platformSegments.erase(this->platformSegments.begin() + segIdx);
        this->platformSegments.insert(this->platformSegments.begin() + segIdx, seg2);
        this->platformSegments.insert(this->platformSegments.begin() + segIdx, seg1);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Split segment " + Ogre::StringConverter::toString(segIdx) + " at t=" + Ogre::StringConverter::toString(t));
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Cross-Network Merging
    ///////////////////////////////////////////////////////////////////////////////////////////////

    PlatformComponentBase* ProceduralPlatformComponent::findOtherPlatformNearby(const Ogre::Vector3& worldPos, Ogre::Real maxRadius, Ogre::Vector3& outSnapPoint) const
    {
        if (nullptr == this->otherPlatformQuery)
        {
            return nullptr;
        }

        // Search ALONG the depth axis (platformFrame * UNIT_Z), not vertically - unlike
        // ProceduralRoadComponent, whose other-road candidates are found via a vertical
        // probe (roads sit on/near the ground, so straight down always makes sense). A
        // platform's neighbors can be positioned anywhere in 3D, but they always share the
        // same (x, height) plane concept this component uses - probing along Z from far in
        // front finds whatever box occupies that (x, height) column at any depth.
        const Ogre::Vector3 probeAxis = this->platformFrame * Ogre::Vector3::UNIT_Z;
        const Ogre::Vector3 rayOrigin = worldPos + probeAxis * 1000.0f;
        Ogre::Ray ray(rayOrigin, -probeAxis);

        this->otherPlatformQuery->setRay(ray);
        this->otherPlatformQuery->setSortByDistance(true);
        Ogre::RaySceneQueryResult& result = this->otherPlatformQuery->execute();

        for (const auto& entry : result)
        {
            if (nullptr == entry.movable)
            {
                continue;
            }
            if (entry.movable == this->platformItem || entry.movable == this->previewItem)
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

            const auto& otherPlatformCompPtr = NOWA::makeStrongPtr(otherGameObject->getComponent<PlatformComponentBase>());
            if (!otherPlatformCompPtr)
            {
                continue;
            }

            Ogre::Vector3 candidate;
            if (true == otherPlatformCompPtr->getNearestPointOnPlatform(worldPos, maxRadius, candidate))
            {
                outSnapPoint = candidate;
                return otherPlatformCompPtr.get();
            }
        }

        return nullptr;
    }

    void ProceduralPlatformComponent::mergeOtherPlatformIntoThis(ProceduralPlatformComponent* otherPlatform)
    {
        if (nullptr == otherPlatform || otherPlatform == this || nullptr == otherPlatform->gameObjectPtr)
        {
            return;
        }

        std::vector<std::pair<Ogre::Vector3, Ogre::Vector3>> worldPairs;
        for (const PlatformSegment& seg : otherPlatform->platformSegments)
        {
            for (size_t i = 0; i + 1 < seg.controlPoints.size(); ++i)
            {
                const PlatformControlPoint& cpA = seg.controlPoints[i];
                const PlatformControlPoint& cpB = seg.controlPoints[i + 1];

                // cpA/cpB.position are LOCAL to otherPlatform's OWN frame (height stored
                // separately in smoothedHeight, mirroring ProceduralRoadComponent's
                // position.y=0-placeholder convention) - reconstruct the full local point
                // and transform through otherPlatform's own platformFrame to get world
                // space, exactly like getPlatformConnectionPoint does for a single endpoint.
                // BUGFIX: keep cpA/cpB.position.z (otherPlatform's OWN plane constant) - it
                // can be entirely different from this component's own constant, since they
                // are different GameObjects/planes. Hardcoding 0 here silently teleported
                // the merged geometry to the wrong depth.
                const Ogre::Vector3 worldA = otherPlatform->platformFrame * Ogre::Vector3(cpA.position.x, cpA.smoothedHeight, cpA.position.z);
                const Ogre::Vector3 worldB = otherPlatform->platformFrame * Ogre::Vector3(cpB.position.x, cpB.smoothedHeight, cpB.position.z);
                worldPairs.push_back({worldA, worldB});
            }
        }

        if (true == worldPairs.empty())
        {
            return;
        }

        const unsigned long otherGameObjectId = otherPlatform->gameObjectPtr->getId();

        // Batch all transferred segments into ONE rebuildMesh() at the end, instead of one
        // rebuild per addPlatformSegment() call.
        this->beginBatch();
        for (const auto& pr : worldPairs)
        {
            this->addPlatformSegment(pr.first, pr.second);
        }
        this->endBatch();

        // otherPlatform and everything it owns is gone after this call - nothing above may
        // reference it again.
        AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObject(otherGameObjectId);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[ProceduralPlatformComponent] Merged " + Ogre::StringConverter::toString(worldPairs.size()) + " segment(s) from GameObject id=" + Ogre::StringConverter::toString(otherGameObjectId) + " into this platform and removed it.");
    }

    bool ProceduralPlatformComponent::getNearestPointOnPlatform(const Ogre::Vector3& worldPos, Ogre::Real maxRadius, Ogre::Vector3& outPoint) const
    {
        if (true == this->platformSegments.empty())
        {
            return false;
        }

        const Ogre::Vector3 localPos = this->platformFrame.Inverse() * worldPos;
        const Ogre::Vector2 p(localPos.x, localPos.y);

        Ogre::Real bestDist = maxRadius;
        int bestSeg = -1;
        bool bestIsFront = true;

        for (int si = 0; si < static_cast<int>(this->platformSegments.size()); ++si)
        {
            const PlatformSegment& seg = this->platformSegments[si];
            if (seg.controlPoints.size() < 2)
            {
                continue;
            }

            {
                const Ogre::Vector2 ep(seg.controlPoints.front().position.x, seg.controlPoints.front().rawHeight);
                const Ogre::Real dist = ep.distance(p);
                if (dist < bestDist)
                {
                    bestDist = dist;
                    bestSeg = si;
                    bestIsFront = true;
                }
            }

            {
                const Ogre::Vector2 ep(seg.controlPoints.back().position.x, seg.controlPoints.back().rawHeight);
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

        const PlatformSegment& matchedSeg = this->platformSegments[static_cast<size_t>(bestSeg)];
        Ogre::Vector3 bestLocal;

        // BUGFIX: keep the matched point's real position.z instead of hardcoding 0 - this
        // return value is transformed straight through platformFrame into a world point and
        // used both as the cross-network snap target and as mergeOtherPlatformIntoThis's
        // source geometry, so the wrong z here silently misplaces both.
        if (true == bestIsFront)
        {
            bestLocal = Ogre::Vector3(matchedSeg.controlPoints.front().position.x, matchedSeg.controlPoints.front().smoothedHeight, matchedSeg.controlPoints.front().position.z);
        }
        else
        {
            bestLocal = Ogre::Vector3(matchedSeg.controlPoints.back().position.x, matchedSeg.controlPoints.back().smoothedHeight, matchedSeg.controlPoints.back().position.z);
        }

        outPoint = this->platformFrame * bestLocal;
        return true;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Segment / Connection API
    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralPlatformComponent::addPlatformSegment(const Ogre::Vector3& start, const Ogre::Vector3& end)
    {
        // NOTE: unlike ProceduralRoadComponent::addRoadSegment, there is no frame-
        // bootstrapping block here - platformFrame is already captured in postInit() (see
        // the header comment there), so a scripted/Lua caller never needs the first-call
        // fallback a frame-less Road requires.
        const Ogre::Quaternion invFrame = this->platformFrame.Inverse();
        const Ogre::Vector3 localStart = invFrame * start;
        const Ogre::Vector3 localEnd = invFrame * end;

        PlatformSegment seg;
        seg.isCurved = false;
        seg.curvature = 0.0f;

        // BUGFIX: keep localStart.z/localEnd.z (the caller-provided world point's real local
        // depth) instead of hardcoding 0 - this point is stored long-term and later read
        // back out for world reconstruction (getPlatformConnectionPoint, cross-network
        // merge), so discarding it here silently moved the platform to Z=0 regardless of
        // where the caller actually meant it to sit.
        PlatformControlPoint cpStart;
        cpStart.position = Ogre::Vector3(localStart.x, 0.0f, localStart.z);
        cpStart.rawHeight = localStart.y;
        cpStart.smoothedHeight = cpStart.rawHeight;
        cpStart.distFromStart = 0.0f;

        PlatformControlPoint cpEnd;
        cpEnd.position = Ogre::Vector3(localEnd.x, 0.0f, localEnd.z);
        cpEnd.rawHeight = localEnd.y;
        cpEnd.smoothedHeight = cpEnd.rawHeight;
        cpEnd.distFromStart = pathDistance2D(localStart.x, localStart.y, localEnd.x, localEnd.y);

        if (false == this->hasPlatformOrigin)
        {
            this->platformOrigin = Ogre::Vector3(localStart.x, cpStart.rawHeight, localStart.z);
            this->hasPlatformOrigin = true;
        }

        seg.controlPoints.push_back(cpStart);
        seg.controlPoints.push_back(cpEnd);
        this->platformSegments.push_back(seg);
        if (false == this->bBatchMode)
        {
            this->rebuildMesh();
            this->regenerateGrass();
            this->regenerateTrees();
        }
        this->updateContinuationPoint();
    }

    int ProceduralPlatformComponent::getSegmentCount(void) const
    {
        return static_cast<int>(this->platformSegments.size());
    }

    Ogre::Vector3 ProceduralPlatformComponent::getPlatformConnectionPoint(bool atStart) const
    {
        if (this->platformSegments.empty())
        {
            return this->gameObjectPtr->getSceneNode()->_getDerivedPositionUpdated();
        }

        if (atStart)
        {
            const PlatformControlPoint& cp = this->platformSegments.front().controlPoints.front();
            // BUGFIX: the real Z, not a hardcoded 0 - this is an external API (e.g. for
            // connecting another procedural component to this platform's end), so it must
            // return the true world point. renderZ rather than position.z, so it reports
            // where the surface actually IS once the chain's depth ramp is applied.
            return this->platformFrame * Ogre::Vector3(cp.position.x, cp.smoothedHeight, cp.renderZ);
        }
        else
        {
            // loadedPlatformEndpoint already carries the real z (copied straight from a
            // stored control point in updateContinuationPoint), so just use it directly.
            return this->platformFrame * Ogre::Vector3(this->loadedPlatformEndpoint.x, this->loadedPlatformEndpointHeight, this->loadedPlatformEndpoint.z);
        }
    }

    Ogre::Vector3 ProceduralPlatformComponent::getPlatformApproachDirection(bool atStart) const
    {
        if (this->platformSegments.empty())
        {
            return Ogre::Vector3::UNIT_X;
        }

        Ogre::Vector3 dir;
        if (atStart)
        {
            const auto& cps = this->platformSegments.front().controlPoints;
            if (cps.size() >= 2)
            {
                dir = Ogre::Vector3(cps[0].position.x - cps[1].position.x, cps[0].smoothedHeight - cps[1].smoothedHeight, 0.0f);
            }
            else
            {
                dir = -Ogre::Vector3::UNIT_X;
            }
        }
        else
        {
            const auto& cps = this->platformSegments.back().controlPoints;
            const size_t n = cps.size();
            if (n >= 2)
            {
                dir = Ogre::Vector3(cps[n - 1].position.x - cps[n - 2].position.x, cps[n - 1].smoothedHeight - cps[n - 2].smoothedHeight, 0.0f);
            }
            else
            {
                dir = Ogre::Vector3::UNIT_X;
            }
        }

        if (dir.isZeroLength())
        {
            return Ogre::Vector3::UNIT_X;
        }

        dir.normalise();
        return this->platformFrame * dir;
    }

    void ProceduralPlatformComponent::addPlatformSegmentBatch(const Ogre::Vector3& start, const Ogre::Vector3& end)
    {
        // Identical to addPlatformSegment() but WITHOUT the rebuildMesh() call. After adding
        // all segments, call finalizeBatch() once to build the mesh.
        const Ogre::Quaternion invFrame = this->platformFrame.Inverse();
        const Ogre::Vector3 localStart = invFrame * start;
        const Ogre::Vector3 localEnd = invFrame * end;

        if (!this->originPositionSet)
        {
            this->platformOrigin = Ogre::Vector3(localStart.x, 0.0f, localStart.z);
            this->originPositionSet = true;
        }

        PlatformSegment seg;
        seg.isCurved = false;
        seg.curvature = 0.0f;

        // BUGFIX: same as addPlatformSegment - keep localStart.z/localEnd.z instead of
        // hardcoding 0.
        PlatformControlPoint cp0;
        cp0.position = Ogre::Vector3(localStart.x, 0.0f, localStart.z);
        cp0.rawHeight = localStart.y;
        cp0.smoothedHeight = cp0.rawHeight;
        seg.controlPoints.push_back(cp0);

        PlatformControlPoint cp1;
        cp1.position = Ogre::Vector3(localEnd.x, 0.0f, localEnd.z);
        cp1.rawHeight = localEnd.y;
        cp1.smoothedHeight = cp1.rawHeight;
        seg.controlPoints.push_back(cp1);

        this->platformSegments.push_back(std::move(seg));
        this->updateContinuationPoint();
        // NOTE: rebuildMesh() intentionally NOT called here
    }

    void ProceduralPlatformComponent::finalizeBatch(void)
    {
        this->rebuildMesh();
        this->regenerateGrass();
        this->regenerateTrees();
    }

    void ProceduralPlatformComponent::beginBatch(void)
    {
        this->bBatchMode = true;
    }

    void ProceduralPlatformComponent::endBatch(void)
    {
        this->bBatchMode = false;
        this->rebuildMesh();
        this->regenerateGrass();
        this->regenerateTrees();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Event Handlers
    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralPlatformComponent::claimEditFocus(void)
    {
        // Announce that THIS component is now the one editing this GameObject, using the
        // editor-mode event that every editing component ALREADY listens to. Deliberately not
        // a second event type: with seven procedural components each listening for editor
        // mode, adding a parallel focus event would mean two listeners per component firing in
        // an order nobody controls, and two pieces of state that can disagree about who is
        // editing. One event, one handler, one truth.
        //
        // The mode carried is whatever this component currently needs - a claim is not a mode
        // switch, it rides along with one.
        unsigned short manipulationMode = NOWA::EditorManager::EDITOR_SELECT_MODE;
        if (this->getEditModeEnum() == EditMode::SEGMENT)
        {
            manipulationMode = NOWA::EditorManager::EDITOR_MESH_MODIFY_MODE;
        }

        boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(manipulationMode, this->gameObjectPtr->getId(), ProceduralPlatformComponent::getStaticClassName()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
    }

    bool ProceduralPlatformComponent::isEditFocusOwner(void) const
    {
        // Empty means nobody has claimed editing on this GameObject, which is the normal case
        // for an object carrying a single editing component. Defaulting to "yes" there is what
        // keeps a lone ProceduralPlatformComponent working exactly as it did before any of
        // this existed - the rule only bites once someone actually claims.
        if (true == this->editFocusOwner.empty())
        {
            return true;
        }
        return this->editFocusOwner == ProceduralPlatformComponent::getStaticClassName();
    }

    void ProceduralPlatformComponent::handleMeshModifyMode(NOWA::EventDataPtr eventData)
    {
        auto castEventData = boost::static_pointer_cast<EventDataEditorMode>(eventData);

        this->isEditorMeshModifyMode = (castEventData->getManipulationMode() == EditorManager::EDITOR_MESH_MODIFY_MODE);

        // Only a CLAIMING event carries an owner. Events built with the old single-argument
        // constructor - which is most of them, EditorManager's own mode switches included -
        // leave the owner alone, so an ordinary mode change never reassigns editing.
        //
        // Scoped to this GameObject on purpose: the conflict being solved is several editing
        // components sharing ONE object and fighting over its clicks. A claim made on a
        // different object says nothing about this one, and handleGameObjectSelected already
        // stops an unselected component from listening at all.
        if (true == castEventData->hasEditFocusClaim() && castEventData->getGameObjectId() == this->gameObjectPtr->getId())
        {
            this->editFocusOwner = castEventData->getComponentClassName();
        }

        this->updateModificationState();
    }

    void ProceduralPlatformComponent::handleGameObjectSelected(NOWA::EventDataPtr eventData)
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
                boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(NOWA::EditorManager::EDITOR_MESH_MODIFY_MODE));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
            }
        }

        this->updateModificationState();
    }

    void ProceduralPlatformComponent::handleComponentManuallyDeleted(NOWA::EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataDeleteComponent> castEventData = boost::static_pointer_cast<EventDataDeleteComponent>(eventData);
        if (this->gameObjectPtr->getId() == castEventData->getGameObjectId())
        {
            if (this->getClassName() == castEventData->getComponentName())
            {
                // Nothing to clean up on disk any more. Deleting the component removes its
                // whole property block from the scene XML, and the path went with it - which
                // is precisely the orphaned-file class of bug the side car file kept
                // producing (delete the component, keep the .platformdata, re-add the
                // component, get a zombie platform back).
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] Component manually deleted for game object: " + this->gameObjectPtr->getName());
            }
        }
    }

    void ProceduralPlatformComponent::addInputListener(void)
    {
        const Ogre::String listenerName = ProceduralPlatformComponent::getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        if (auto* core = InputDeviceCore::getSingletonPtr())
        {
            core->addKeyListener(this, listenerName);
            core->addMouseListener(this, listenerName);
        }
    }

    void ProceduralPlatformComponent::removeInputListener(void)
    {
        const Ogre::String listenerName = ProceduralPlatformComponent::getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        if (auto* core = InputDeviceCore::getSingletonPtr())
        {
            core->removeKeyListener(listenerName);
            core->removeMouseListener(listenerName);
        }
    }

    void ProceduralPlatformComponent::updateModificationState(void)
    {
        /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformComponent] updateModificationState: activated=" + Ogre::StringConverter::toString(this->activated->getBool()) +
                                                                               " meshModifyMode=" + Ogre::StringConverter::toString(this->isEditorMeshModifyMode) + " selected=" + Ogre::StringConverter::toString(this->isSelected) +
                                                                               " editMode=" + this->editMode->getListSelectedValue());*/

        // isEditFocusOwner is the fourth condition, and it is what lets a SIBLING component on
        // the same GameObject take over editing - see claimEditFocus. Not owning editing means
        // the input listener comes off entirely, so the click reaches whoever does own it;
        // routing through here rather than just dropping the listener also cancels an
        // in-progress drag, clears the segment selection and hides the overlay, so nothing is
        // left on screen over geometry another component is now editing.
        const bool shouldBeActive = this->activated->getBool() && this->isEditorMeshModifyMode && this->isSelected && this->isEditFocusOwner();

        if (shouldBeActive)
        {
            this->addInputListener();

            if (false == this->platformSegments.empty())
            {
                this->updateContinuationPoint();
            }

            // Refresh overlay whenever we become active - covers the case where the user
            // set Segment mode first, THEN clicked into mesh-modify mode.
            this->scheduleSegmentOverlayUpdate();
        }
        else
        {
            this->removeInputListener();

            if (this->buildState == BuildState::DRAGGING)
            {
                this->cancelPlatform();
            }

            this->selectedSegmentIndex = -1;
            this->scheduleSegmentOverlayUpdate();
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    //  Lua API
    ///////////////////////////////////////////////////////////////////////////////////////////////

    ProceduralPlatformComponent* getProceduralPlatformComponent(GameObject* go)
    {
        return NOWA::makeStrongPtr(go->getComponent<ProceduralPlatformComponent>()).get();
    }

    ProceduralPlatformComponent* getProceduralPlatformComponentFromName(GameObject* go, const Ogre::String& name)
    {
        return NOWA::makeStrongPtr(go->getComponentFromName<ProceduralPlatformComponent>(name)).get();
    }

    void ProceduralPlatformComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<ProceduralPlatformComponent, GameObjectComponent>("ProceduralPlatformComponent")

                // ── Activation ────────────────────────────────────────────────
                .def("setActivated", &ProceduralPlatformComponent::setActivated)
                .def("isActivated", &ProceduralPlatformComponent::isActivated)

                // ── Platform dimensions ──────────────────────────────────────
                .def("setPlatformDepth", &ProceduralPlatformComponent::setPlatformDepth)
                .def("getPlatformDepth", &ProceduralPlatformComponent::getPlatformDepth)
                .def("setPlatformHeight", &ProceduralPlatformComponent::setPlatformHeight)
                .def("getPlatformHeight", &ProceduralPlatformComponent::getPlatformHeight)
                .def("setKeepGround", &ProceduralPlatformComponent::setKeepGround)
                .def("getKeepGround", &ProceduralPlatformComponent::getKeepGround)

                // ── Platform style ────────────────────────────────────────────
                .def("setPlatformStyle", &ProceduralPlatformComponent::setPlatformStyle)
                .def("getPlatformStyle", &ProceduralPlatformComponent::getPlatformStyle)

                // ── Height smoothing ──────────────────────────────────────────
                .def("setSmoothingFactor", &ProceduralPlatformComponent::setSmoothingFactor)
                .def("getSmoothingFactor", &ProceduralPlatformComponent::getSmoothingFactor)

                // ── Grid / snap ───────────────────────────────────────────────
                .def("setSnapToGrid", &ProceduralPlatformComponent::setSnapToGrid)
                .def("getSnapToGrid", &ProceduralPlatformComponent::getSnapToGrid)
                .def("setGridSize", &ProceduralPlatformComponent::setGridSize)
                .def("getGridSize", &ProceduralPlatformComponent::getGridSize)

                // ── Datablocks ────────────────────────────────────────────────
                .def("setSurfaceDatablock", &ProceduralPlatformComponent::setSurfaceDatablock)
                .def("getSurfaceDatablock", &ProceduralPlatformComponent::getSurfaceDatablock)
                .def("setGroundDatablock", &ProceduralPlatformComponent::setGroundDatablock)
                .def("getGroundDatablock", &ProceduralPlatformComponent::getGroundDatablock)

                // ── UV tiling ─────────────────────────────────────────────────
                .def("setSurfaceUVTiling", &ProceduralPlatformComponent::setSurfaceUVTiling)
                .def("getSurfaceUVTiling", &ProceduralPlatformComponent::getSurfaceUVTiling)
                .def("setGroundUVTiling", &ProceduralPlatformComponent::setGroundUVTiling)
                .def("getGroundUVTiling", &ProceduralPlatformComponent::getGroundUVTiling)

                // ── Curve quality ─────────────────────────────────────────────
                .def("setCurveSubdivisions", &ProceduralPlatformComponent::setCurveSubdivisions)
                .def("getCurveSubdivisions", &ProceduralPlatformComponent::getCurveSubdivisions)

                // ── Segment management ────────────────────────────────────────
                .def("getSegmentCount", &ProceduralPlatformComponent::getSegmentCount)
                .def("addPlatformSegment", &ProceduralPlatformComponent::addPlatformSegment)];

        // ── LuaScriptApi documentation ─────────────────────────────────────────
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformComponent", "class inherits GameObjectComponent", ProceduralPlatformComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformComponent", "void setActivated(bool activated)", "Activates or deactivates the platform component.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformComponent", "void setPlatformDepth(float depth)", "Sets the platform's Z-thickness (fixed depth axis) in world units.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformComponent", "void setPlatformHeight(float height)", "Sets how far the platform body extends downward from its top surface.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformComponent", "void setKeepGround(bool keepGround)", "If true, the body is filled straight down to the level's bottom border (boundary floor top).");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformComponent", "bool getKeepGround()", "Gets whether the body is filled down to the level's bottom border.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformComponent", "void setPlatformStyle(string style)", "Sets platform style. Values: 'Grass', 'Wood', 'Stone', 'Ice', 'Metal'.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformComponent", "void setSurfaceDatablock(string name)", "Sets the PBS datablock for the platform's top walkable surface.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformComponent", "void setGroundDatablock(string name)", "Sets the PBS datablock for the platform body (sides/bottom); junction fan patches always reuse it too.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformComponent", "int getSegmentCount()", "Returns the number of platform segments currently placed.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformComponent", "void addPlatformSegment(Vector3 start, Vector3 end)", "Adds a single platform segment from start to end world position and rebuilds.");

        // ── Register on GameObject and GameObjectController ────────────────────
        gameObjectClass.def("getProceduralPlatformComponent", (ProceduralPlatformComponent * (*)(GameObject*)) & getProceduralPlatformComponent);
        gameObjectClass.def("getProceduralPlatformComponentFromName", &getProceduralPlatformComponentFromName);
        gameObjectControllerClass.def("castProceduralPlatformComponent", &GameObjectController::cast<ProceduralPlatformComponent>);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralPlatformComponent getProceduralPlatformComponent()", "Gets the ProceduralPlatformComponent from this GameObject.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralPlatformComponent getProceduralPlatformComponentFromName(string name)", "Gets a named ProceduralPlatformComponent from this GameObject.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "ProceduralPlatformComponent castProceduralPlatformComponent(ProceduralPlatformComponent other)", "Casts for Lua auto-completion support.");
    }

} // namespace NOWA