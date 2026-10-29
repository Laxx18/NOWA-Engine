/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#include "NOWAPrecompiled.h"
#include "ProceduralPlatformBoundaryComponent.h"
#include "editor/EditorManager.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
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
#include "OgreMeshManager2.h"
#include "OgreSubMesh2.h"
#include "Vao/OgreAsyncTicket.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

#include "OgreAbiUtils.h"

#include <map>
#include <sstream>

// =============================================================================
// ProceduralPlatformBoundaryComponent
//
// The simplified, non-interactive sibling of ProceduralPlatformComponent. See the class comment
// in the header for why it is a separate component rather than a mode of that one.
//
// Design decisions worth stating up front, because they explain most of what follows:
//
//   - The boundary is regenerated WHOLE on every change. There is no incremental update path and
//     no cached vertex buffer in a data file. The geometry is a pure function of five numbers and
//     a set of removed cell indices, and regenerating a 100 x 20 boundary is a few thousand
//     vertices - far below the point where caching would pay for the ways it could go stale.
//     This is the opposite choice from ProceduralPlatformComponent, which caches its mesh in a
//     .platformdata file, and deliberately so: there, the geometry depends on a hand-drawn path
//     that cannot be recomputed from a handful of properties.
//
//   - Removed cells are stored as a plain string attribute in the scene XML, not in a binary
//     side-car file. A level has a handful of doorways, so the whole state is a short list of
//     integers - readable in the scene file, diffable, and with nothing to keep in sync.
//
//   - A run of consecutive kept cells is emitted as ONE box, not as one box per cell. Besides
//     the obvious triangle saving, this is what makes a three-meter doorway read as a single
//     opening: without merging, every cell boundary would leave two coincident interior faces
//     z-fighting against each other along the whole boundary.
// =============================================================================

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    ProceduralPlatformBoundaryComponent::ProceduralPlatformBoundaryComponent() :
        PlatformComponentBase(),
        name("ProceduralPlatformBoundaryComponent"),
        activated(new Variant(ProceduralPlatformBoundaryComponent::AttrActivated(), true, this->attributes)),
        boundaryWidth(new Variant(ProceduralPlatformBoundaryComponent::AttrBoundaryWidth(), 100.0f, this->attributes)),
        boundaryHeight(new Variant(ProceduralPlatformBoundaryComponent::AttrBoundaryHeight(), 20.0f, this->attributes)),
        boundaryDepth(new Variant(ProceduralPlatformBoundaryComponent::AttrBoundaryDepth(), 10.0f, this->attributes)),
        wallThickness(new Variant(ProceduralPlatformBoundaryComponent::AttrWallThickness(), 1.0f, this->attributes)),
        surfaceDatablock(new Variant(ProceduralPlatformBoundaryComponent::AttrSurfaceDatablock(), Ogre::String("grass_clean"), this->attributes)),
        groundDatablock(new Variant(ProceduralPlatformBoundaryComponent::AttrGroundDatablock(), Ogre::String("rockClif_D"), this->attributes)),
        surfaceUVTiling(new Variant(ProceduralPlatformBoundaryComponent::AttrSurfaceUVTiling(), Ogre::Vector2(1.0f, 5.0f), this->attributes)),
        groundUVTiling(new Variant(ProceduralPlatformBoundaryComponent::AttrGroundUVTiling(), Ogre::Vector2(1.0f, 1.0f), this->attributes)),
        editMode(new Variant(ProceduralPlatformBoundaryComponent::AttrEditMode(), std::vector<Ogre::String>{"Object", "Segment"}, this->attributes)),
        floorBevelSize(new Variant(ProceduralPlatformBoundaryComponent::AttrFloorBevelSize(), 0.0f, this->attributes)),
        floorDatablock(new Variant(ProceduralPlatformBoundaryComponent::AttrFloorDatablock(), Ogre::String(""), this->attributes)),
        floorCapDatablock(new Variant(ProceduralPlatformBoundaryComponent::AttrFloorCapDatablock(), Ogre::String(""), this->attributes)),
        floorCapHeight(new Variant(ProceduralPlatformBoundaryComponent::AttrFloorCapHeight(), 0.3f, this->attributes)),
        useGrass(new Variant(ProceduralPlatformBoundaryComponent::AttrUseGrass(), false, this->attributes)),
        grassMaterialName(new Variant(ProceduralPlatformBoundaryComponent::AttrGrassMaterialName(), Ogre::String("SwayingGrass16Material"), this->attributes)),
        grassDensity(new Variant(ProceduralPlatformBoundaryComponent::AttrGrassDensity(), 20.0f, this->attributes)),
        grassBladeWidth(new Variant(ProceduralPlatformBoundaryComponent::AttrGrassBladeWidth(), 0.15f, this->attributes)),
        grassBladeHeight(new Variant(ProceduralPlatformBoundaryComponent::AttrGrassBladeHeight(), 0.5f, this->attributes)),
        useTrees(new Variant(ProceduralPlatformBoundaryComponent::AttrUseTrees(), false, this->attributes)),
        treeMeshName(new Variant(ProceduralPlatformBoundaryComponent::AttrTreeMeshName(), Ogre::String("treeAOG-17birTall.mesh"), this->attributes)),
        treeSpacing(new Variant(ProceduralPlatformBoundaryComponent::AttrTreeSpacing(), 8.0f, this->attributes)),
        treeZStart(new Variant(ProceduralPlatformBoundaryComponent::AttrTreeZStart(), 0.5f, this->attributes)),
        treeScale(new Variant(ProceduralPlatformBoundaryComponent::AttrTreeScale(), 1.0f, this->attributes)),
        treeBranchClusterCount(new Variant(ProceduralPlatformBoundaryComponent::AttrTreeBranchClusterCount(), 8, this->attributes)),
        currentSurfaceVertexIndex(0),
        currentGroundVertexIndex(0),
        currentCapVertexIndex(0),
        currentFloorVertexIndex(0),
        emittingFloor(false),
        boundaryItem(nullptr),
        hasSelectedCell(false),
        segOverlayNode(nullptr),
        segOverlayObject(nullptr),
        isEditorMeshModifyMode(false),
        isSelected(false),
        isShiftKeyDown(false),
        physicsArtifactComponent(nullptr)
    {
        this->activated->setDescription("Activates the boundary. When deactivated the mesh is removed.");

        this->boundaryWidth->setDescription("Level length in meters, along the direction the player runs. This is an exact outer "
                                            "dimension - a value of 100 means the level really is 100 meters wide, which is what "
                                            "chaining levels and drawing a minimap depend on.");
        this->boundaryWidth->setConstraints(1.0f, 10000.0f);

        this->boundaryHeight->setDescription("Level height in meters, from the outside of the floor to the outside of the ceiling.");
        this->boundaryHeight->setConstraints(1.0f, 10000.0f);

        this->boundaryDepth->setDescription("Level depth in meters, along the Z axis. The play plane sits in the middle, so the "
                                            "boundary spans -Depth/2 .. +Depth/2 in local Z.");
        this->boundaryDepth->setConstraints(0.1f, 1000.0f);

        this->wallThickness->setDescription("How solid the floor, ceiling and walls are, in meters. This eats INTO the level from "
                                            "the outside, so it never changes the outer dimensions above.");
        this->wallThickness->setConstraints(0.05f, 100.0f);

        this->surfaceDatablock->setDescription("Datablock for the faces pointing into the level - what the player sees and walks on.");
        this->groundDatablock->setDescription("Datablock for the outer shell and for the cut faces of a doorway.");

        this->surfaceUVTiling->setDescription("Texture tiling of the inner faces, in meters per texture repeat.");
        this->groundUVTiling->setDescription("Texture tiling of the outer shell, in meters per texture repeat.");

        this->editMode->setDescription("'Object' leaves the boundary alone. 'Segment' lets you click one-meter cells and cut "
                                       "doorways with X (SHIFT+X restores).");
        this->editMode->addUserData(GameObject::AttrActionNoUndo());

        this->floorBevelSize->setDescription("Chamfers the floor's top front and top back edges by this many meters, like the bevel of "
                                             "ProceduralBlockComponent. Where floor segments are removed, the edges at the pit are "
                                             "chamfered too; under a standing side wall the floor stays sharp. 0 = no bevel.");
        this->floorBevelSize->setConstraints(0.0f, 100.0f);

        this->floorDatablock->setDescription("Optional datablock of the floor's walkable top and its chamfers, e.g. grass. The walls and the "
                                             "ceiling keep the surface datablock. Empty = the floor uses the surface datablock.");

        this->floorCapDatablock->setDescription("Optional datablock of a strip at the top of the floor's walls, e.g. a grass edge. The floor's "
                                                "walls then measure V down from their top edge, so a cap texture that is the ground texture with "
                                                "grass over its upper rows runs on seamlessly into the ground. Empty = no strip.");

        this->floorCapHeight->setDescription("Height in meters of the floor's cap strip. Ignored while 'Floor Cap Datablock' is empty.");
        this->floorCapHeight->setConstraints(0.0f, 100.0f);

        this->useGrass->setDescription("If true, scatters swaying cross-quad grass blades over the floor's walkable top (not under a standing "
                                       "side wall). Blades use the Wind HLMS datablock below and sway when a WindComponent exists in the scene. "
                                       "Blades are regenerated from the floor, never saved.");
        this->grassMaterialName->setDescription("Wind HLMS datablock name for grass blades (must be registered as HLMS_USER0). "
                                                "Falls back to a PBS datablock of the same name if the Wind HLMS does not have it.");
        this->grassDensity->setDescription("Grass blades per square meter of walkable floor.");
        this->grassDensity->setConstraints(0.1f, 200.0f);
        this->grassBladeWidth->setDescription("Half-width of one grass blade in meters. Wider = lush, narrower = fine grass.");
        this->grassBladeWidth->setConstraints(0.01f, 2.0f);
        this->grassBladeHeight->setDescription("Height of one grass blade in meters.");
        this->grassBladeHeight->setConstraints(0.05f, 5.0f);
        this->useTrees->setDescription("If true, places instances of the tree mesh below along the floor, standing upright in world "
                                       "space. Leaves sway when a WindComponent exists and a matching Swaying datablock is authored.");
        this->treeMeshName->setDescription("Mesh file used for the trees, e.g. 'Tree.mesh'. Any authored mesh works; submeshes whose "
                                           "datablock name contains leaf/leaves/twig are treated as foliage and made to sway, while "
                                           "bark/trunk/branch/wood submeshes stay rigid.");
        this->treeSpacing->setDescription("Distance in meters along the floor between two trees. Larger = fewer trees.");
        this->treeSpacing->setConstraints(0.5f, 200.0f);
        this->treeZStart->setDescription("Trees are only placed BEHIND this line, away from the camera. The value is the distance from "
                                         "the middle of the floor towards the back: 0 fills the whole back half, larger values push "
                                         "the trees further back and leave more of the running lane clear. At Depth / 2 no trees are placed.");
        this->treeZStart->setConstraints(0.0f, 50.0f);
        this->treeScale->setDescription("Uniform scale applied to each tree instance.");
        this->treeScale->setConstraints(0.01f, 20.0f);
        this->treeBranchClusterCount->setDescription("Number of pseudo-branches the leaf vertices are clustered into. Each cluster sways "
                                                     "with its own phase offset, so the canopy does not move as one rigid block.");
        this->treeBranchClusterCount->setConstraints(1, 64);

        this->boundaryMeshName = "";
    }

    ProceduralPlatformBoundaryComponent::~ProceduralPlatformBoundaryComponent()
    {
    }

    const Ogre::String& ProceduralPlatformBoundaryComponent::getName() const
    {
        return this->name;
    }

    void ProceduralPlatformBoundaryComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<ProceduralPlatformBoundaryComponent>(ProceduralPlatformBoundaryComponent::getStaticClassId(), ProceduralPlatformBoundaryComponent::getStaticClassName());
    }

    void ProceduralPlatformBoundaryComponent::shutdown()
    {
    }

    void ProceduralPlatformBoundaryComponent::uninstall()
    {
    }

    void ProceduralPlatformBoundaryComponent::initialise()
    {
    }

    void ProceduralPlatformBoundaryComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool ProceduralPlatformBoundaryComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrBoundaryWidth())
        {
            this->boundaryWidth->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 100.0f), 1.0f, 10000.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrBoundaryHeight())
        {
            this->boundaryHeight->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 20.0f), 1.0f, 10000.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrBoundaryDepth())
        {
            this->boundaryDepth->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 10.0f), 0.1f, 1000.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrWallThickness())
        {
            this->wallThickness->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.0f), 0.05f, 100.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrSurfaceDatablock())
        {
            this->surfaceDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data", "grass_clean"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrGroundDatablock())
        {
            this->groundDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data", "rockClif_D"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrSurfaceUVTiling())
        {
            this->surfaceUVTiling->setValue(XMLConverter::getAttribVector2(propertyElement, "data", Ogre::Vector2(1.0f, 1.0f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrGroundUVTiling())
        {
            this->groundUVTiling->setValue(XMLConverter::getAttribVector2(propertyElement, "data", Ogre::Vector2(1.0f, 1.0f)));
            propertyElement = propertyElement->next_sibling("property");
        }

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrRemovedCells())
        {
            // Stored as plain text rather than in a binary side-car file: a level has a handful of
            // doorways, so the entire state is a short list of integers. Keeping it in the scene
            // XML means it is readable, diffable, and there is no second file to keep in sync.
            this->deserializeRemovedCells(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrFloorBevelSize())
        {
            this->floorBevelSize->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.0f), 0.0f, 100.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrFloorDatablock())
        {
            this->floorDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrFloorCapDatablock())
        {
            this->floorCapDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrFloorCapHeight())
        {
            this->floorCapHeight->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.3f), 0.0f, 100.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrUseGrass())
        {
            this->useGrass->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrGrassMaterialName())
        {
            this->grassMaterialName->setValue(XMLConverter::getAttrib(propertyElement, "data", "SwayingGrass16Material"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrGrassDensity())
        {
            this->grassDensity->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 20.0f), 0.1f, 200.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrGrassBladeWidth())
        {
            this->grassBladeWidth->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.15f), 0.01f, 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrGrassBladeHeight())
        {
            this->grassBladeHeight->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.5f), 0.05f, 5.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrUseTrees())
        {
            this->useTrees->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrTreeMeshName())
        {
            this->treeMeshName->setValue(XMLConverter::getAttrib(propertyElement, "data", "treeAOG-17birTall.mesh"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrTreeSpacing())
        {
            this->treeSpacing->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 8.0f), 0.5f, 200.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrTreeZStart())
        {
            this->treeZStart->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.5f), 0.0f, 50.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrTreeScale())
        {
            this->treeScale->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.0f), 0.01f, 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralPlatformBoundaryComponent::AttrTreeBranchClusterCount())
        {
            this->treeBranchClusterCount->setValue(Ogre::Math::Clamp(XMLConverter::getAttribInt(propertyElement, "data", 8), 1, 64));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr ProceduralPlatformBoundaryComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        ProceduralPlatformBoundaryCompPtr clonedCompPtr(boost::make_shared<ProceduralPlatformBoundaryComponent>());

        clonedCompPtr->setBoundaryWidth(this->boundaryWidth->getReal());
        clonedCompPtr->setBoundaryHeight(this->boundaryHeight->getReal());
        clonedCompPtr->setBoundaryDepth(this->boundaryDepth->getReal());
        clonedCompPtr->setWallThickness(this->wallThickness->getReal());
        clonedCompPtr->setSurfaceDatablock(this->surfaceDatablock->getString());
        clonedCompPtr->setGroundDatablock(this->groundDatablock->getString());
        clonedCompPtr->setSurfaceUVTiling(this->surfaceUVTiling->getVector2());
        clonedCompPtr->setGroundUVTiling(this->groundUVTiling->getVector2());
        clonedCompPtr->setFloorBevelSize(this->floorBevelSize->getReal());
        clonedCompPtr->setFloorDatablock(this->floorDatablock->getString());
        clonedCompPtr->setFloorCapDatablock(this->floorCapDatablock->getString());
        clonedCompPtr->setFloorCapHeight(this->floorCapHeight->getReal());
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
        clonedCompPtr->deserializeRemovedCells(this->serializeRemovedCells());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setActivated(this->activated->getBool());

        return clonedCompPtr;
    }

    bool ProceduralPlatformBoundaryComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformBoundaryComponent] Init boundary component for game object: " + this->gameObjectPtr->getName());

        this->boundaryMeshName = "ProceduralBoundaryMesh_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());

        this->gameObjectPtr->changeCategory("Platform");

        this->createSegmentOverlay();

        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformBoundaryComponent::handleMeshModifyMode), EventDataEditorMode::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformBoundaryComponent::handleGameObjectSelected), EventDataGameObjectSelected::getStaticEventType());

        if (true == this->activated->getBool())
        {
            this->rebuildMesh();
        }

        return true;
    }

    bool ProceduralPlatformBoundaryComponent::connect(void)
    {
        GameObjectComponent::connect();

        // Leaving segment mode on simulation start: doorways are a design-time concept, and a
        // selection outline hanging in the running game would be a bug, not a feature.
        this->removeInputListener();
        this->hasSelectedCell = false;
        this->scheduleSegmentOverlayUpdate();

        return true;
    }

    bool ProceduralPlatformBoundaryComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();
        this->updateModificationState();
        return true;
    }

    void ProceduralPlatformBoundaryComponent::onAddComponent(void)
    {
        // BUGFIX: this override did not exist. Without it a freshly added boundary is not selected
        // and nobody has claimed edit focus, so isSelected stays false, updateModificationState
        // never attaches the input listener, and Segment mode does nothing at all until the object
        // happens to be selected some other way.
        //
        // Both events mirror ProceduralPlatformComponent::onAddComponent: the claiming form of
        // EventDataEditorMode takes editing on this game object, and EventDataGameObjectSelected
        // puts the editor's selection on it so the designer can start cutting doorways right away.
        boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(EditorManager::EDITOR_MESH_MODIFY_MODE, this->gameObjectPtr->getId(), ProceduralPlatformBoundaryComponent::getStaticClassName()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);

        boost::shared_ptr<NOWA::EventDataGameObjectSelected> eventDataGameObjectSelected(new NOWA::EventDataGameObjectSelected(this->gameObjectPtr->getId(), true, false));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGameObjectSelected);

        this->isSelected = true;
        this->updateModificationState();
    }

    void ProceduralPlatformBoundaryComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->physicsArtifactComponent = nullptr;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformBoundaryComponent] Remove boundary component for game object: " + this->gameObjectPtr->getName());

        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformBoundaryComponent::handleMeshModifyMode), EventDataEditorMode::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ProceduralPlatformBoundaryComponent::handleGameObjectSelected), EventDataGameObjectSelected::getStaticEventType());

        this->removeInputListener();
        this->destroySegmentOverlay();

        // Grass and trees first: their nodes are CHILDREN of the GameObject's own scene node.
        {
            GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->destroyGrassItems();
                this->destroyTreeItems();
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformBoundaryComponent::onRemoveComponent::destroyGrassAndTrees");
        }
        this->surfaceFrames.clear();

        this->destroyBoundaryMesh();
    }

    void ProceduralPlatformBoundaryComponent::onOtherComponentRemoved(unsigned int index)
    {
        if (nullptr != this->physicsArtifactComponent && index == this->physicsArtifactComponent->getIndex())
        {
            this->physicsArtifactComponent = nullptr;
        }
    }

    void ProceduralPlatformBoundaryComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // Nothing to do per frame: the boundary is static geometry and every change is
        // event-driven. Kept as an explicit empty override so it is clear this is intentional
        // rather than forgotten.
    }

    void ProceduralPlatformBoundaryComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (ProceduralPlatformBoundaryComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrBoundaryWidth() == attribute->getName())
        {
            this->setBoundaryWidth(attribute->getReal());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrBoundaryHeight() == attribute->getName())
        {
            this->setBoundaryHeight(attribute->getReal());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrBoundaryDepth() == attribute->getName())
        {
            this->setBoundaryDepth(attribute->getReal());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrWallThickness() == attribute->getName())
        {
            this->setWallThickness(attribute->getReal());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrSurfaceDatablock() == attribute->getName())
        {
            this->setSurfaceDatablock(attribute->getString());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrGroundDatablock() == attribute->getName())
        {
            this->setGroundDatablock(attribute->getString());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrSurfaceUVTiling() == attribute->getName())
        {
            this->setSurfaceUVTiling(attribute->getVector2());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrGroundUVTiling() == attribute->getName())
        {
            this->setGroundUVTiling(attribute->getVector2());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrEditMode() == attribute->getName())
        {
            this->setEditMode(attribute->getListSelectedValue());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrFloorBevelSize() == attribute->getName())
        {
            this->setFloorBevelSize(attribute->getReal());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrFloorDatablock() == attribute->getName())
        {
            this->setFloorDatablock(attribute->getString());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrFloorCapDatablock() == attribute->getName())
        {
            this->setFloorCapDatablock(attribute->getString());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrFloorCapHeight() == attribute->getName())
        {
            this->setFloorCapHeight(attribute->getReal());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrUseGrass() == attribute->getName())
        {
            this->setUseGrass(attribute->getBool());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrGrassMaterialName() == attribute->getName())
        {
            this->setGrassMaterialName(attribute->getString());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrGrassDensity() == attribute->getName())
        {
            this->setGrassDensity(attribute->getReal());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrGrassBladeWidth() == attribute->getName())
        {
            this->setGrassBladeWidth(attribute->getReal());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrGrassBladeHeight() == attribute->getName())
        {
            this->setGrassBladeHeight(attribute->getReal());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrUseTrees() == attribute->getName())
        {
            this->setUseTrees(attribute->getBool());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrTreeMeshName() == attribute->getName())
        {
            this->setTreeMeshName(attribute->getString());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrTreeSpacing() == attribute->getName())
        {
            this->setTreeSpacing(attribute->getReal());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrTreeZStart() == attribute->getName())
        {
            this->setTreeZStart(attribute->getReal());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrTreeScale() == attribute->getName())
        {
            this->setTreeScale(attribute->getReal());
        }
        else if (ProceduralPlatformBoundaryComponent::AttrTreeBranchClusterCount() == attribute->getName())
        {
            this->setTreeBranchClusterCount(attribute->getInt());
        }
    }

    void ProceduralPlatformBoundaryComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int, 6 = real, 7 = string, 8 = vector2, 9 = vector3, 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrActivated().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrBoundaryWidth().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->boundaryWidth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrBoundaryHeight().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->boundaryHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrBoundaryDepth().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->boundaryDepth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrWallThickness().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wallThickness->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrSurfaceDatablock().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfaceDatablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrGroundDatablock().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->groundDatablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrSurfaceUVTiling().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfaceUVTiling->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrGroundUVTiling().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->groundUVTiling->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrRemovedCells().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->serializeRemovedCells())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrFloorBevelSize().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->floorBevelSize->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrFloorDatablock().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->floorDatablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrFloorCapDatablock().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->floorCapDatablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrFloorCapHeight().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->floorCapHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrUseGrass().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useGrass->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrGrassMaterialName().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->grassMaterialName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrGrassDensity().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->grassDensity->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrGrassBladeWidth().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->grassBladeWidth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrGrassBladeHeight().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->grassBladeHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrUseTrees().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useTrees->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrTreeMeshName().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeMeshName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrTreeSpacing().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeSpacing->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrTreeZStart().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeZStart->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrTreeScale().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeScale->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralPlatformBoundaryComponent::AttrTreeBranchClusterCount().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeBranchClusterCount->getInt())));
        propertiesXML->append_node(propertyXML);
    }

    // =========================================================================================
    // Removed-cell bookkeeping
    // =========================================================================================

    Ogre::String ProceduralPlatformBoundaryComponent::serializeRemovedCells(void) const
    {
        // Format: "side:index side:index ...". Space separated so it survives an XML attribute
        // without escaping, and readable enough that a doorway can be checked or hand-edited in
        // the scene file.
        Ogre::StringStream stream;
        bool first = true;

        for (const BoundaryCell& cell : this->removedCells)
        {
            if (false == first)
            {
                stream << " ";
            }
            stream << static_cast<int>(cell.side) << ":" << cell.index;
            first = false;
        }

        return stream.str();
    }

    void ProceduralPlatformBoundaryComponent::deserializeRemovedCells(const Ogre::String& data)
    {
        this->removedCells.clear();

        if (true == data.empty())
        {
            return;
        }

        std::istringstream stream(data);
        Ogre::String token;

        while (stream >> token)
        {
            const size_t colonPos = token.find(':');
            if (Ogre::String::npos == colonPos)
            {
                continue;
            }

            const int sideValue = Ogre::StringConverter::parseInt(token.substr(0, colonPos), 0);
            const int index = Ogre::StringConverter::parseInt(token.substr(colonPos + 1), -1);

            if (sideValue < 0 || sideValue > 3 || index < 0)
            {
                continue;
            }

            BoundaryCell cell;
            cell.side = static_cast<BoundarySide>(sideValue);
            cell.index = index;
            this->removedCells.insert(cell);
        }
    }

    // =========================================================================================
    // PlatformComponentBase data interface (undo/redo)
    // =========================================================================================

    std::vector<unsigned char> ProceduralPlatformBoundaryComponent::getPlatformData(void) const
    {
        // Captures every value rebuildMesh() reads, plus the removed-cell set - nothing more.
        // See the header comment on this function for why no mesh data is included: the geometry
        // is cheap to regenerate, so there is nothing worth caching.
        const Ogre::String surfaceDb = this->surfaceDatablock->getString();
        const Ogre::String groundDb = this->groundDatablock->getString();
        const bool isSegmentMode = (EditMode::SEGMENT == this->getEditModeEnum());

        const uint32_t surfaceDbLen = static_cast<uint32_t>(surfaceDb.size());
        const uint32_t groundDbLen = static_cast<uint32_t>(groundDb.size());
        const uint32_t numRemovedCells = static_cast<uint32_t>(this->removedCells.size());

        const size_t totalSize = 4 + 4                                             // magic, version
                                 + 4 * 4                                           // width, height, depth, thickness
                                 + 1 + 1                                           // activated, edit mode
                                 + 4 + surfaceDbLen                                // surface datablock name
                                 + 4 + groundDbLen                                 // ground datablock name
                                 + 4 * 4                                           // surface + ground UV tiling
                                 + 4                                               // removed cell count
                                 + static_cast<size_t>(numRemovedCells) * (1 + 4); // side + index per cell

        std::vector<unsigned char> result(totalSize);
        size_t off = 0;

        const uint32_t magic = ProceduralPlatformBoundaryComponent::BOUNDARYDATA_MAGIC;
        const uint32_t version = ProceduralPlatformBoundaryComponent::BOUNDARYDATA_VERSION;
        memcpy(&result[off], &magic, 4);
        off += 4;
        memcpy(&result[off], &version, 4);
        off += 4;

        const float width = this->boundaryWidth->getReal();
        const float height = this->boundaryHeight->getReal();
        const float depth = this->boundaryDepth->getReal();
        const float thickness = this->wallThickness->getReal();
        memcpy(&result[off], &width, 4);
        off += 4;
        memcpy(&result[off], &height, 4);
        off += 4;
        memcpy(&result[off], &depth, 4);
        off += 4;
        memcpy(&result[off], &thickness, 4);
        off += 4;

        result[off++] = this->activated->getBool() ? 1 : 0;
        result[off++] = isSegmentMode ? 1 : 0;

        memcpy(&result[off], &surfaceDbLen, 4);
        off += 4;
        if (surfaceDbLen > 0)
        {
            memcpy(&result[off], surfaceDb.data(), surfaceDbLen);
        }
        off += surfaceDbLen;

        memcpy(&result[off], &groundDbLen, 4);
        off += 4;
        if (groundDbLen > 0)
        {
            memcpy(&result[off], groundDb.data(), groundDbLen);
        }
        off += groundDbLen;

        const Ogre::Vector2 surfUV = this->surfaceUVTiling->getVector2();
        const Ogre::Vector2 groundUV = this->groundUVTiling->getVector2();
        memcpy(&result[off], &surfUV.x, 4);
        off += 4;
        memcpy(&result[off], &surfUV.y, 4);
        off += 4;
        memcpy(&result[off], &groundUV.x, 4);
        off += 4;
        memcpy(&result[off], &groundUV.y, 4);
        off += 4;

        memcpy(&result[off], &numRemovedCells, 4);
        off += 4;

        for (const BoundaryCell& cell : this->removedCells)
        {
            result[off++] = static_cast<uint8_t>(cell.side);
            const int32_t index = static_cast<int32_t>(cell.index);
            memcpy(&result[off], &index, 4);
            off += 4;
        }

        return result;
    }

    void ProceduralPlatformBoundaryComponent::setPlatformData(const std::vector<unsigned char>& data)
    {
        if (true == data.empty())
        {
            // Mirrors ProceduralPlatformComponent::setPlatformData: empty is the legitimate
            // "nothing to restore" state a freshly created component starts in, not an error.
            this->removedCells.clear();
            this->rebuildMesh();
            this->scheduleSegmentOverlayUpdate();
            return;
        }

        // Only the fixed-size portion of the header can be checked up front. The datablock names
        // and the removed-cell list are variable length and come FROM the buffer, so each of them
        // is bounds-checked individually as it is read, the same layered approach
        // ProceduralPlatformComponent::setPlatformData uses for its own variable-length sections.
        const size_t fixedHeaderSize = 4 + 4 + 4 * 4 + 1 + 1 + 4 + 4 + 4 * 4 + 4;
        if (data.size() < fixedHeaderSize)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] setPlatformData: buffer too small");
            return;
        }

        size_t off = 0;

        uint32_t magic = 0;
        uint32_t version = 0;
        memcpy(&magic, &data[off], 4);
        off += 4;
        memcpy(&version, &data[off], 4);
        off += 4;

        if (magic != ProceduralPlatformBoundaryComponent::BOUNDARYDATA_MAGIC || version != ProceduralPlatformBoundaryComponent::BOUNDARYDATA_VERSION)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] setPlatformData: invalid magic/version");
            return;
        }

        float width = 0.0f;
        float height = 0.0f;
        float depth = 0.0f;
        float thickness = 0.0f;
        memcpy(&width, &data[off], 4);
        off += 4;
        memcpy(&height, &data[off], 4);
        off += 4;
        memcpy(&depth, &data[off], 4);
        off += 4;
        memcpy(&thickness, &data[off], 4);
        off += 4;

        const uint8_t activatedByte = data[off++];
        const uint8_t editModeByte = data[off++];

        uint32_t surfaceDbLen = 0;
        memcpy(&surfaceDbLen, &data[off], 4);
        off += 4;
        if (off + surfaceDbLen > data.size())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] setPlatformData: buffer too small for surface datablock name");
            return;
        }
        const Ogre::String surfaceDb(reinterpret_cast<const char*>(&data[off]), surfaceDbLen);
        off += surfaceDbLen;

        if (off + 4 > data.size())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] setPlatformData: buffer too small for ground datablock length");
            return;
        }
        uint32_t groundDbLen = 0;
        memcpy(&groundDbLen, &data[off], 4);
        off += 4;
        if (off + groundDbLen > data.size())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] setPlatformData: buffer too small for ground datablock name");
            return;
        }
        const Ogre::String groundDb(reinterpret_cast<const char*>(&data[off]), groundDbLen);
        off += groundDbLen;

        if (off + 4 * 4 + 4 > data.size())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] setPlatformData: buffer too small for UV tiling / cell count");
            return;
        }

        Ogre::Vector2 surfUV;
        Ogre::Vector2 groundUV;
        memcpy(&surfUV.x, &data[off], 4);
        off += 4;
        memcpy(&surfUV.y, &data[off], 4);
        off += 4;
        memcpy(&groundUV.x, &data[off], 4);
        off += 4;
        memcpy(&groundUV.y, &data[off], 4);
        off += 4;

        uint32_t numRemovedCells = 0;
        memcpy(&numRemovedCells, &data[off], 4);
        off += 4;

        std::set<BoundaryCell> restoredCells;
        for (uint32_t i = 0; i < numRemovedCells; ++i)
        {
            if (off + 1 + 4 > data.size())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] setPlatformData: unexpected end of buffer at removed cell " + Ogre::StringConverter::toString(i));
                break;
            }

            const uint8_t sideByte = data[off++];
            int32_t index = 0;
            memcpy(&index, &data[off], 4);
            off += 4;

            if (sideByte > 3 || index < 0)
            {
                continue;
            }

            BoundaryCell cell;
            cell.side = static_cast<BoundarySide>(sideByte);
            cell.index = static_cast<int>(index);
            restoredCells.insert(cell);
        }

        // Assigned directly to the Variants rather than through the public setBoundaryWidth() /
        // setEditMode() / etc. setters. Those setters each trigger their own rebuildMesh() (and
        // setEditMode additionally claims edit focus) - going through them here would mean up to
        // six redundant rebuilds and a focus steal on every single undo step. One rebuild at the
        // end, after every value is in place, is the entire reason this is its own code path
        // rather than a sequence of setter calls.
        this->boundaryWidth->setValue(width);
        this->boundaryHeight->setValue(height);
        this->boundaryDepth->setValue(depth);
        this->wallThickness->setValue(thickness);
        this->activated->setValue(activatedByte != 0);
        this->editMode->setListSelectedValue(editModeByte != 0 ? "Segment" : "Object");
        this->surfaceDatablock->setValue(surfaceDb);
        this->groundDatablock->setValue(groundDb);
        this->surfaceUVTiling->setValue(surfUV);
        this->groundUVTiling->setValue(groundUV);
        this->removedCells = restoredCells;

        if (true == this->activated->getBool())
        {
            this->rebuildMesh();
        }
        else
        {
            this->destroyBoundaryMesh();
        }

        this->scheduleSegmentOverlayUpdate();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformBoundaryComponent] setPlatformData: restored " + Ogre::StringConverter::toString(width) + " x " + Ogre::StringConverter::toString(height) + " x " +
                                                                               Ogre::StringConverter::toString(depth) + ", " + Ogre::StringConverter::toString(numRemovedCells) + " cell(s) removed.");
    }

    bool ProceduralPlatformBoundaryComponent::getNearestPointOnPlatform(const Ogre::Vector3& worldPos, Ogre::Real maxRadius, Ogre::Vector3& outPoint) const
    {
        return false;
    }

    int ProceduralPlatformBoundaryComponent::getCellCount(BoundarySide side) const
    {
        // Floor and ceiling run the full width; the side walls fill only the gap between them, so
        // the four sides meet at the corners without overlapping. Counting in whole meters is what
        // makes a doorway snap to the grid by construction rather than by rounding a mouse
        // position after the fact.
        const Ogre::Real thickness = this->wallThickness->getReal();

        if (BoundarySide::FLOOR == side || BoundarySide::CEILING == side)
        {
            return std::max(1, static_cast<int>(std::floor(this->boundaryWidth->getReal() + 0.5f)));
        }

        const Ogre::Real innerHeight = this->boundaryHeight->getReal() - 2.0f * thickness;
        return std::max(1, static_cast<int>(std::floor(innerHeight + 0.5f)));
    }

    bool ProceduralPlatformBoundaryComponent::isCellRemoved(BoundarySide side, int index) const
    {
        BoundaryCell cell;
        cell.side = side;
        cell.index = index;
        return this->removedCells.find(cell) != this->removedCells.end();
    }

    unsigned int ProceduralPlatformBoundaryComponent::getRemovedCellCount(void) const
    {
        return static_cast<unsigned int>(this->removedCells.size());
    }

    void ProceduralPlatformBoundaryComponent::applyCellChange(const std::set<BoundaryCell>& newRemovedCells, const Ogre::String& transactionName)
    {
        if (newRemovedCells == this->removedCells)
        {
            return;
        }

        // BUGFIX: this used to snapshot serializeRemovedCells() - the plain "side:index ..." text
        // also used for the scene XML - as the transaction's old/new bytes. That round-trips fine
        // through the XML loader, but it is NOT the format setPlatformData understands, and
        // setPlatformData is what the generic undo/redo mechanism calls through a
        // PlatformComponentBase pointer. An undo step built that way would have handed
        // setPlatformData a buffer it would reject on the first magic/version check - silently
        // doing nothing, since setPlatformData logs and returns rather than crashing.
        //
        // getPlatformData()/setPlatformData() are the only pair guaranteed to agree on the format,
        // so they are the only pair used for the transaction bytes here.
        std::vector<unsigned char> oldData = this->getPlatformData();

        this->removedCells = newRemovedCells;

        this->rebuildMesh();
        this->scheduleSegmentOverlayUpdate();

        std::vector<unsigned char> newData = this->getPlatformData();

        boost::shared_ptr<EventDataCommandTransactionBegin> evtBegin(new EventDataCommandTransactionBegin(transactionName));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtBegin);

        boost::shared_ptr<EventDataBoundaryModifyEnd> evtMod(new EventDataBoundaryModifyEnd(oldData, newData, this->gameObjectPtr->getId()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtMod);

        boost::shared_ptr<EventDataCommandTransactionEnd> evtEnd(new EventDataCommandTransactionEnd());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtEnd);
    }

    void ProceduralPlatformBoundaryComponent::removeCell(int side, int index)
    {
        if (side < 0 || side > 3)
        {
            return;
        }

        BoundaryCell cell;
        cell.side = static_cast<BoundarySide>(side);
        cell.index = index;

        if (cell.index < 0 || cell.index >= this->getCellCount(cell.side))
        {
            return;
        }

        std::set<BoundaryCell> newCells = this->removedCells;
        newCells.insert(cell);

        this->applyCellChange(newCells, "Cut Boundary Doorway");
    }

    void ProceduralPlatformBoundaryComponent::restoreCell(int side, int index)
    {
        if (side < 0 || side > 3)
        {
            return;
        }

        BoundaryCell cell;
        cell.side = static_cast<BoundarySide>(side);
        cell.index = index;

        std::set<BoundaryCell> newCells = this->removedCells;
        newCells.erase(cell);

        this->applyCellChange(newCells, "Close Boundary Doorway");
    }

    void ProceduralPlatformBoundaryComponent::clearAllCells(void)
    {
        std::set<BoundaryCell> newCells;
        this->applyCellChange(newCells, "Close All Boundary Doorways");
    }

    // =========================================================================================
    // Mesh generation
    // =========================================================================================

    void ProceduralPlatformBoundaryComponent::getBuffers(BoundaryMeshBuffer targetBuffer, std::vector<float>*& verts, std::vector<Ogre::uint32>*& inds, Ogre::uint32*& currentIdx)
    {
        if (BoundaryMeshBuffer::SURFACE == targetBuffer && true == this->emittingFloor)
        {
            targetBuffer = BoundaryMeshBuffer::FLOOR;
        }

        switch (targetBuffer)
        {
        case BoundaryMeshBuffer::SURFACE:
            verts = &this->surfaceVertices;
            inds = &this->surfaceIndices;
            currentIdx = &this->currentSurfaceVertexIndex;
            break;
        case BoundaryMeshBuffer::CAP:
            verts = &this->capVertices;
            inds = &this->capIndices;
            currentIdx = &this->currentCapVertexIndex;
            break;
        case BoundaryMeshBuffer::FLOOR:
            verts = &this->floorVertices;
            inds = &this->floorIndices;
            currentIdx = &this->currentFloorVertexIndex;
            break;
        default:
            verts = &this->groundVertices;
            inds = &this->groundIndices;
            currentIdx = &this->currentGroundVertexIndex;
            break;
        }
    }

    void ProceduralPlatformBoundaryComponent::addBoundaryQuad(const Ogre::Vector3& v0, const Ogre::Vector3& v1, const Ogre::Vector3& v2, const Ogre::Vector3& v3, const Ogre::Vector3& normal, Ogre::Real u0, Ogre::Real u1, Ogre::Real v0Coord,
        Ogre::Real v1Coord, BoundaryMeshBuffer targetBuffer)
    {
        std::vector<float>* vertsPtr = nullptr;
        std::vector<Ogre::uint32>* indsPtr = nullptr;
        Ogre::uint32* currentIdxPtr = nullptr;
        this->getBuffers(targetBuffer, vertsPtr, indsPtr, currentIdxPtr);
        std::vector<float>& verts = *vertsPtr;
        std::vector<Ogre::uint32>& inds = *indsPtr;
        Ogre::uint32& currentIdx = *currentIdxPtr;

        // Winding is derived from the normal rather than trusted from the caller. addBoundaryBox
        // emits six faces whose corner order follows the box's own axes, so half of them would
        // otherwise come out inside-out; deciding here means every call site can stay simple.
        const Ogre::Vector3 edge1 = v1 - v0;
        const Ogre::Vector3 edge2 = v3 - v0;
        const bool flip = edge1.crossProduct(edge2).dotProduct(normal) < 0.0f;

        const Ogre::Vector3 positions[4] = {v0, v1, v2, v3};
        const Ogre::Real uvs[4][2] = {{u0, v0Coord}, {u1, v0Coord}, {u1, v1Coord}, {u0, v1Coord}};

        for (int i = 0; i < 4; ++i)
        {
            verts.push_back(positions[i].x);
            verts.push_back(positions[i].y);
            verts.push_back(positions[i].z);
            verts.push_back(normal.x);
            verts.push_back(normal.y);
            verts.push_back(normal.z);
            verts.push_back(static_cast<float>(uvs[i][0]));
            verts.push_back(static_cast<float>(uvs[i][1]));
        }

        if (false == flip)
        {
            inds.push_back(currentIdx + 0);
            inds.push_back(currentIdx + 1);
            inds.push_back(currentIdx + 2);
            inds.push_back(currentIdx + 0);
            inds.push_back(currentIdx + 2);
            inds.push_back(currentIdx + 3);
        }
        else
        {
            inds.push_back(currentIdx + 0);
            inds.push_back(currentIdx + 2);
            inds.push_back(currentIdx + 1);
            inds.push_back(currentIdx + 0);
            inds.push_back(currentIdx + 3);
            inds.push_back(currentIdx + 2);
        }

        currentIdx += 4;
    }

    void ProceduralPlatformBoundaryComponent::addBoundaryBox(const Ogre::Vector3& minCorner, const Ogre::Vector3& maxCorner, const Ogre::Vector3& innerNormal)
    {
        // A run of consecutive kept cells is always exactly an axis-aligned box, which is why the
        // entire boundary can be built from this one primitive.
        //
        // The face whose outward normal matches innerNormal is the one pointing into the level -
        // what the player sees and walks on - so it goes to SURFACE. Everything else, including
        // the two faces that form the sides of a doorway, goes to GROUND. That is the same
        // Surface/Ground split ProceduralPlatformComponent uses, and it means a doorway's cut
        // edges automatically show rock rather than grass without any special case.
        const Ogre::Vector2 surfUV = this->surfaceUVTiling->getVector2();
        const Ogre::Vector2 groundUV = this->groundUVTiling->getVector2();

        struct Face
        {
            Ogre::Vector3 corners[4];
            Ogre::Vector3 normal;
            Ogre::Real uSpan;
            Ogre::Real vSpan;
        };

        const Ogre::Vector3& lo = minCorner;
        const Ogre::Vector3& hi = maxCorner;

        const Ogre::Real spanX = hi.x - lo.x;
        const Ogre::Real spanY = hi.y - lo.y;
        const Ogre::Real spanZ = hi.z - lo.z;

        const Face faces[6] = {// -X and +X: UVs run along Z and Y
            {{Ogre::Vector3(lo.x, lo.y, lo.z), Ogre::Vector3(lo.x, lo.y, hi.z), Ogre::Vector3(lo.x, hi.y, hi.z), Ogre::Vector3(lo.x, hi.y, lo.z)}, Ogre::Vector3(-1.0f, 0.0f, 0.0f), spanZ, spanY},
            {{Ogre::Vector3(hi.x, lo.y, lo.z), Ogre::Vector3(hi.x, lo.y, hi.z), Ogre::Vector3(hi.x, hi.y, hi.z), Ogre::Vector3(hi.x, hi.y, lo.z)}, Ogre::Vector3(1.0f, 0.0f, 0.0f), spanZ, spanY},
            // -Y and +Y: UVs run along X and Z
            {{Ogre::Vector3(lo.x, lo.y, lo.z), Ogre::Vector3(hi.x, lo.y, lo.z), Ogre::Vector3(hi.x, lo.y, hi.z), Ogre::Vector3(lo.x, lo.y, hi.z)}, Ogre::Vector3(0.0f, -1.0f, 0.0f), spanX, spanZ},
            {{Ogre::Vector3(lo.x, hi.y, lo.z), Ogre::Vector3(hi.x, hi.y, lo.z), Ogre::Vector3(hi.x, hi.y, hi.z), Ogre::Vector3(lo.x, hi.y, hi.z)}, Ogre::Vector3(0.0f, 1.0f, 0.0f), spanX, spanZ},
            // -Z and +Z: UVs run along X and Y
            {{Ogre::Vector3(lo.x, lo.y, lo.z), Ogre::Vector3(hi.x, lo.y, lo.z), Ogre::Vector3(hi.x, hi.y, lo.z), Ogre::Vector3(lo.x, hi.y, lo.z)}, Ogre::Vector3(0.0f, 0.0f, -1.0f), spanX, spanY},
            {{Ogre::Vector3(lo.x, lo.y, hi.z), Ogre::Vector3(hi.x, lo.y, hi.z), Ogre::Vector3(hi.x, hi.y, hi.z), Ogre::Vector3(lo.x, hi.y, hi.z)}, Ogre::Vector3(0.0f, 0.0f, 1.0f), spanX, spanY}};

        for (const Face& face : faces)
        {
            const bool isInnerFace = face.normal.dotProduct(innerNormal) > 0.5f;

            BoundaryMeshBuffer buffer = BoundaryMeshBuffer::GROUND;
            Ogre::Vector2 tiling = groundUV;
            if (true == isInnerFace)
            {
                buffer = BoundaryMeshBuffer::SURFACE;
                tiling = surfUV;
            }

            // UVs are derived from the face's real size in meters, so the texture density stays
            // constant whether a wall run is one meter long or ninety.
            this->addBoundaryQuad(face.corners[0], face.corners[1], face.corners[2], face.corners[3], face.normal, 0.0f, face.uSpan * tiling.x, 0.0f, face.vSpan * tiling.y, buffer);
        }
    }

    void ProceduralPlatformBoundaryComponent::addBoundaryPolygon(const std::vector<Ogre::Vector3>& positions, const std::vector<Ogre::Vector2>& uvs, const Ogre::Vector3& normal, BoundaryMeshBuffer targetBuffer)
    {
        std::vector<float>* vertsPtr = nullptr;
        std::vector<Ogre::uint32>* indsPtr = nullptr;
        Ogre::uint32* currentIdxPtr = nullptr;
        this->getBuffers(targetBuffer, vertsPtr, indsPtr, currentIdxPtr);
        std::vector<float>& verts = *vertsPtr;
        std::vector<Ogre::uint32>& inds = *indsPtr;
        Ogre::uint32& currentIdx = *currentIdxPtr;

        // Drops repeated corners first - a profile point coincides with its neighbour whenever an
        // end is not chamfered - then fans the remaining convex polygon from its first corner.
        std::vector<Ogre::Vector3> points;
        std::vector<Ogre::Vector2> pointUvs;
        for (size_t i = 0; i < positions.size(); ++i)
        {
            if (false == points.empty() && positions[i].squaredDistance(points.back()) < 0.0000001f)
            {
                continue;
            }
            points.push_back(positions[i]);
            pointUvs.push_back(uvs[i]);
        }
        if (points.size() > 1 && points.front().squaredDistance(points.back()) < 0.0000001f)
        {
            points.pop_back();
            pointUvs.pop_back();
        }
        if (points.size() < 3)
        {
            return;
        }

        // Same self-correcting winding as addBoundaryQuad: decided from the outward normal.
        const bool flip = (points[1] - points[0]).crossProduct(points[2] - points[0]).dotProduct(normal) < 0.0f;

        for (size_t i = 0; i < points.size(); ++i)
        {
            verts.push_back(points[i].x);
            verts.push_back(points[i].y);
            verts.push_back(points[i].z);
            verts.push_back(normal.x);
            verts.push_back(normal.y);
            verts.push_back(normal.z);
            verts.push_back(static_cast<float>(pointUvs[i].x));
            verts.push_back(static_cast<float>(pointUvs[i].y));
        }

        for (Ogre::uint32 i = 1; i + 1 < static_cast<Ogre::uint32>(points.size()); ++i)
        {
            inds.push_back(currentIdx);
            inds.push_back(currentIdx + ((false == flip) ? i : i + 1));
            inds.push_back(currentIdx + ((false == flip) ? i + 1 : i));
        }

        currentIdx += static_cast<Ogre::uint32>(points.size());
    }

    void ProceduralPlatformBoundaryComponent::addBoundaryFloorBox(Ogre::Real from, Ogre::Real to, Ogre::Real uOrigin, Ogre::Real thickness, Ogre::Real zFront, Ogre::Real zBack, Ogre::Real bevel, bool bevelLeftEnd, bool bevelRightEnd, Ogre::Real vTop,
        Ogre::Real capHeight)
    {
        // A floor piece from x = from to x = to, y = 0 to thickness, whose top front and top back
        // edges (along X, the ones facing the camera) are chamfered by 'bevel', and its left and
        // right ends only where asked (at a pit). With bevel 0 this is exactly addBoundaryBox's
        // floor box.
        //
        // UVs follow addBoundaryBox face for face - U from the run start 'uOrigin' along X, or
        // from zFront along Z, V from the floor's bottom - so the texture runs on seamlessly into
        // the plain pieces next to it and into anything built with the old mapping.
        const Ogre::Vector2 surfUV = this->surfaceUVTiling->getVector2();
        const Ogre::Vector2 groundUV = this->groundUVTiling->getVector2();

        const Ogre::Real bevelFront = bevel;
        const Ogre::Real bevelBack = bevel;
        const Ogre::Real bevelLeft = (true == bevelLeftEnd) ? bevel : 0.0f;
        const Ogre::Real bevelRight = (true == bevelRightEnd) ? bevel : 0.0f;

        // Corners counter-clockwise seen from above: front-left, front-right, back-right, back-left.
        const Ogre::Vector2 corners[4] = {Ogre::Vector2(from, zFront), Ogre::Vector2(to, zFront), Ogre::Vector2(to, zBack), Ogre::Vector2(from, zBack)};
        const Ogre::Real cornerHeights[4] = {thickness - std::max(bevelFront, bevelLeft), thickness - std::max(bevelFront, bevelRight), thickness - std::max(bevelBack, bevelRight), thickness - std::max(bevelBack, bevelLeft)};
        const Ogre::Vector3 topCorners[4] = {Ogre::Vector3(from + bevelLeft, thickness, zFront + bevelFront), Ogre::Vector3(to - bevelRight, thickness, zFront + bevelFront), Ogre::Vector3(to - bevelRight, thickness, zBack - bevelBack),
            Ogre::Vector3(from + bevelLeft, thickness, zBack - bevelBack)};

        auto topUv = [&](const Ogre::Vector3& position)
        {
            return Ogre::Vector2((position.x - uOrigin) * surfUV.x, (position.z - zFront) * surfUV.y);
        };

        // The cap strip hangs from the lowest corner, so it is a clean band of capHeight meters on
        // every wall of the piece.
        const Ogre::Real capTop = std::min(std::min(cornerHeights[0], cornerHeights[1]), std::min(cornerHeights[2], cornerHeights[3]));
        const Ogre::Real capBottom = (capHeight > 0.0f) ? std::max(0.0f, capTop - capHeight) : capTop;

        // Bottom - outer shell
        {
            const std::vector<Ogre::Vector3> p = {Ogre::Vector3(from, 0.0f, zFront), Ogre::Vector3(to, 0.0f, zFront), Ogre::Vector3(to, 0.0f, zBack), Ogre::Vector3(from, 0.0f, zBack)};
            std::vector<Ogre::Vector2> uv;
            for (const Ogre::Vector3& position : p)
            {
                uv.push_back(Ogre::Vector2((position.x - uOrigin) * groundUV.x, (position.z - zFront) * groundUV.y));
            }
            this->addBoundaryPolygon(p, uv, Ogre::Vector3::NEGATIVE_UNIT_Y, BoundaryMeshBuffer::GROUND);
        }

        // Walls, each running from corner i to corner i + 1: front, right, back, left. A wall
        // whose own edge is chamfered ends flat at its corner heights; one whose edge is not
        // reaches the full thickness and only slopes down into its neighbours' chamfers.
        struct Wall
        {
            int from;
            int to;
            Ogre::Real ownBevel;
            Ogre::Real startBevel;
            Ogre::Real endBevel;
            Ogre::Vector3 normal;
        };

        const Wall walls[4] = {{0, 1, bevelFront, bevelLeft, bevelRight, Ogre::Vector3::NEGATIVE_UNIT_Z}, {1, 2, bevelRight, bevelFront, bevelBack, Ogre::Vector3::UNIT_X}, {2, 3, bevelBack, bevelRight, bevelLeft, Ogre::Vector3::UNIT_Z},
            {3, 0, bevelLeft, bevelBack, bevelFront, Ogre::Vector3::NEGATIVE_UNIT_X}};

        for (const Wall& wall : walls)
        {
            const Ogre::Vector2 start = corners[wall.from];
            const Ogre::Vector2 end = corners[wall.to];
            const Ogre::Real span = start.distance(end);
            if (span < 0.0001f)
            {
                continue;
            }
            const Ogre::Vector2 direction = (end - start) / span;

            // Top profile in (s along the wall, y), from the end corner back to the start corner.
            std::vector<Ogre::Vector2> topProfile = {Ogre::Vector2(span, cornerHeights[wall.to])};
            if (wall.ownBevel <= 0.0f)
            {
                if (wall.endBevel > 0.0f)
                {
                    topProfile.push_back(Ogre::Vector2(span - wall.endBevel, thickness));
                }
                if (wall.startBevel > 0.0f)
                {
                    topProfile.push_back(Ogre::Vector2(wall.startBevel, thickness));
                }
            }
            topProfile.push_back(Ogre::Vector2(0.0f, cornerHeights[wall.from]));

            const bool alongX = std::abs(wall.normal.z) > 0.5f;
            auto toWorld = [&](Ogre::Real s, Ogre::Real y)
            {
                return Ogre::Vector3(start.x + direction.x * s, y, start.y + direction.y * s);
            };
            auto wallUv = [&](const Ogre::Vector3& position)
            {
                const Ogre::Real v = (vTop >= 0.0f) ? vTop - position.y : position.y;
                return Ogre::Vector2(((true == alongX) ? position.x - uOrigin : position.z - zFront) * groundUV.x, v * groundUV.y);
            };

            // Ground: from the bottom up to the cap strip, or up to the top profile without one.
            std::vector<Ogre::Vector3> p = {toWorld(0.0f, 0.0f), toWorld(span, 0.0f)};
            if (capBottom < capTop)
            {
                p.push_back(toWorld(span, capBottom));
                p.push_back(toWorld(0.0f, capBottom));
            }
            else
            {
                for (const Ogre::Vector2& point : topProfile)
                {
                    p.push_back(toWorld(point.x, point.y));
                }
            }
            std::vector<Ogre::Vector2> uv;
            for (const Ogre::Vector3& position : p)
            {
                uv.push_back(wallUv(position));
            }
            this->addBoundaryPolygon(p, uv, wall.normal, BoundaryMeshBuffer::GROUND);

            // Cap: from capBottom up to the top profile, with the ground's mapping.
            if (capBottom < capTop)
            {
                std::vector<Ogre::Vector3> capPositions = {toWorld(0.0f, capBottom), toWorld(span, capBottom)};
                for (const Ogre::Vector2& point : topProfile)
                {
                    capPositions.push_back(toWorld(point.x, point.y));
                }
                std::vector<Ogre::Vector2> capUvs;
                for (const Ogre::Vector3& position : capPositions)
                {
                    capUvs.push_back(wallUv(position));
                }
                this->addBoundaryPolygon(capPositions, capUvs, wall.normal, BoundaryMeshBuffer::CAP);
            }
        }

        // Top - the walkable surface
        {
            const std::vector<Ogre::Vector3> p(topCorners, topCorners + 4);
            const std::vector<Ogre::Vector2> uv = {topUv(topCorners[0]), topUv(topCorners[1]), topUv(topCorners[2]), topUv(topCorners[3])};
            this->addBoundaryPolygon(p, uv, Ogre::Vector3::UNIT_Y, BoundaryMeshBuffer::SURFACE);
        }

        // Chamfers - part of the surface, with the top's projection so the texture runs on over
        // the edge.
        const Ogre::Vector3 wallCorners[4] = {Ogre::Vector3(from, cornerHeights[0], zFront), Ogre::Vector3(to, cornerHeights[1], zFront), Ogre::Vector3(to, cornerHeights[2], zBack), Ogre::Vector3(from, cornerHeights[3], zBack)};
        const Ogre::Real invSqrt2 = 1.0f / std::sqrt(2.0f);
        const Ogre::Vector3 chamferNormals[4] = {Ogre::Vector3(0.0f, invSqrt2, -invSqrt2), Ogre::Vector3(invSqrt2, invSqrt2, 0.0f), Ogre::Vector3(0.0f, invSqrt2, invSqrt2), Ogre::Vector3(-invSqrt2, invSqrt2, 0.0f)};

        for (int i = 0; i < 4; ++i)
        {
            if (walls[i].ownBevel <= 0.0f)
            {
                continue;
            }
            const int j = (i + 1) % 4;
            const std::vector<Ogre::Vector3> p = {wallCorners[i], wallCorners[j], topCorners[j], topCorners[i]};
            const std::vector<Ogre::Vector2> uv = {topUv(p[0]), topUv(p[1]), topUv(p[2]), topUv(p[3])};
            this->addBoundaryPolygon(p, uv, chamferNormals[i], BoundaryMeshBuffer::SURFACE);
        }
    }

    void ProceduralPlatformBoundaryComponent::rebuildMesh(void)
    {
        this->surfaceVertices.clear();
        this->surfaceIndices.clear();
        this->currentSurfaceVertexIndex = 0;

        this->groundVertices.clear();
        this->groundIndices.clear();
        this->currentGroundVertexIndex = 0;

        this->capVertices.clear();
        this->capIndices.clear();
        this->currentCapVertexIndex = 0;

        this->floorVertices.clear();
        this->floorIndices.clear();
        this->currentFloorVertexIndex = 0;

        // Refilled below while the floor runs are emitted.
        this->surfaceFrames.clear();

        const Ogre::Real width = this->boundaryWidth->getReal();
        const Ogre::Real height = this->boundaryHeight->getReal();
        const Ogre::Real depth = this->boundaryDepth->getReal();
        Ogre::Real thickness = this->wallThickness->getReal();

        // Two walls have to fit inside the height with something left over, otherwise floor and
        // ceiling would overlap and the side walls would have negative length. Clamping here
        // rather than rejecting the value keeps a half-typed number in the editor from producing
        // broken geometry.
        thickness = std::min(thickness, std::min(width, height) * 0.4f);

        const Ogre::Real zFront = -depth * 0.5f;
        const Ogre::Real zBack = depth * 0.5f;

        // Emit one box per RUN of consecutive kept cells rather than one box per cell. Besides the
        // triangle saving, this is what makes a three-meter doorway read as a single opening:
        // without merging, every cell boundary would leave two coincident interior faces
        // z-fighting along the entire length of the level.
        auto emitRuns = [this](BoundarySide side, Ogre::Real cellSize, Ogre::Real spanStart, const Ogre::Vector3& innerNormal, std::function<void(Ogre::Real, Ogre::Real)> emitBox)
        {
            const int cellCount = this->getCellCount(side);

            int runStart = -1;
            for (int i = 0; i <= cellCount; ++i)
            {
                const bool kept = (i < cellCount) && (false == this->isCellRemoved(side, i));

                if (true == kept && runStart < 0)
                {
                    runStart = i;
                }
                else if (false == kept && runStart >= 0)
                {
                    emitBox(spanStart + static_cast<Ogre::Real>(runStart) * cellSize, spanStart + static_cast<Ogre::Real>(i) * cellSize);
                    runStart = -1;
                }
            }
        };

        // The cell grid is whole meters, but the boundary's dimensions need not be. The last cell
        // therefore absorbs the remainder, so the outer size stays exactly what was typed in -
        // which is the entire point of this component.
        const int floorCells = this->getCellCount(BoundarySide::FLOOR);
        const Ogre::Real floorCellSize = width / static_cast<Ogre::Real>(floorCells);

        const Ogre::Real innerBottom = thickness;
        const Ogre::Real innerTop = height - thickness;
        const int wallCells = this->getCellCount(BoundarySide::LEFT);
        const Ogre::Real wallCellSize = (innerTop - innerBottom) / static_cast<Ogre::Real>(wallCells);

        // ── Floor: inner face points up ──────────────────────────────────────────
        // With a floor bevel, the part of a run under a standing side wall stays a plain box: a
        // chamfer there would leave a notch below the wall's front face. The rest of the run is
        // chamfered along its front and back, and at its ends only where it borders a pit - never
        // at the boundary's outer ends.
        const Ogre::Real floorBevel = this->floorBevelSize->getReal();
        const bool hasFloorCap = false == this->floorCapDatablock->getString().empty();
        const Ogre::Real floorCapHeight = this->floorCapHeight->getReal();
        const bool leftWallOnFloor = false == this->isCellRemoved(BoundarySide::LEFT, 0);
        const bool rightWallOnFloor = false == this->isCellRemoved(BoundarySide::RIGHT, 0);

        // With a floor datablock, the floor's surface faces go to their own submesh.
        this->emittingFloor = false == this->floorDatablock->getString().empty();
        emitRuns(BoundarySide::FLOOR, floorCellSize, 0.0f, Ogre::Vector3::UNIT_Y,
            [this, width, thickness, zFront, zBack, floorBevel, hasFloorCap, floorCapHeight, leftWallOnFloor, rightWallOnFloor](Ogre::Real from, Ogre::Real to)
            {
                if (floorBevel <= 0.0f && false == hasFloorCap)
                {
                    this->addBoundaryBox(Ogre::Vector3(from, 0.0f, zFront), Ogre::Vector3(to, thickness, zBack), Ogre::Vector3::UNIT_Y);
                    // Grass and trees on the run, but not under a standing side wall.
                    const Ogre::Real grassFrom = (true == leftWallOnFloor) ? std::max(from, thickness) : from;
                    const Ogre::Real grassTo = (true == rightWallOnFloor) ? std::min(to, width - thickness) : to;
                    this->addFloorSurfaceFrames(grassFrom, grassTo, thickness, (zFront + zBack) * 0.5f, zBack - zFront);
                    return;
                }

                // The part under a standing side wall is split off for the bevel (no notch) and for the
                // cap (no grass edge below the wall's front face).
                const Ogre::Real chamferFrom = (true == leftWallOnFloor) ? std::max(from, thickness) : from;
                const Ogre::Real chamferTo = (true == rightWallOnFloor) ? std::min(to, width - thickness) : to;
                if (chamferTo - chamferFrom < 0.0001f)
                {
                    this->addBoundaryFloorBox(from, to, from, thickness, zFront, zBack, 0.0f, false, false, (true == hasFloorCap) ? thickness : -1.0f, 0.0f);
                    return;
                }

                // 45% keeps a strip of flat top between opposite chamfers.
                const Ogre::Real bevel = Ogre::Math::Clamp(floorBevel, 0.0f, std::min(std::min(thickness, zBack - zFront), chamferTo - chamferFrom) * 0.45f);
                const bool bevelLeftEnd = bevel > 0.0f && chamferFrom <= from && from > 0.0001f;
                const bool bevelRightEnd = bevel > 0.0f && chamferTo >= to && to < width - 0.0001f;

                // With a cap, every piece of the run measures V down from the chamfered piece's wall
                // top, so the ground texture runs on across the pieces. The plain pieces under a side
                // wall get no cap - the grass edge ends where the wall stands on the floor.
                const Ogre::Real vTop = (true == hasFloorCap) ? thickness - bevel : -1.0f;
                const Ogre::Real capHeight = (true == hasFloorCap) ? floorCapHeight : 0.0f;

                // U always counts from the run's start, so the three pieces share one continuous texture.
                if (chamferFrom > from)
                {
                    this->addBoundaryFloorBox(from, chamferFrom, from, thickness, zFront, zBack, 0.0f, false, false, vTop, 0.0f);
                }
                this->addBoundaryFloorBox(chamferFrom, chamferTo, from, thickness, zFront, zBack, bevel, bevelLeftEnd, bevelRightEnd, vTop, capHeight);
                // Grass and trees on the flat top of the chamfered piece only: not on the chamfers,
                // not on the plain pieces under a standing side wall.
                this->addFloorSurfaceFrames(chamferFrom + ((true == bevelLeftEnd) ? bevel : 0.0f), chamferTo - ((true == bevelRightEnd) ? bevel : 0.0f), thickness, (zFront + zBack) * 0.5f, (zBack - zFront) - 2.0f * bevel);
                if (chamferTo < to)
                {
                    this->addBoundaryFloorBox(chamferTo, to, from, thickness, zFront, zBack, 0.0f, false, false, vTop, 0.0f);
                }
            });
        this->emittingFloor = false;

        // ── Ceiling: inner face points down ──────────────────────────────────────
        emitRuns(BoundarySide::CEILING, floorCellSize, 0.0f, Ogre::Vector3::NEGATIVE_UNIT_Y,
            [this, height, thickness, zFront, zBack](Ogre::Real from, Ogre::Real to)
            {
                this->addBoundaryBox(Ogre::Vector3(from, height - thickness, zFront), Ogre::Vector3(to, height, zBack), Ogre::Vector3::NEGATIVE_UNIT_Y);
            });

        // ── Left wall: inner face points towards +X ──────────────────────────────
        emitRuns(BoundarySide::LEFT, wallCellSize, innerBottom, Ogre::Vector3::UNIT_X,
            [this, thickness, zFront, zBack](Ogre::Real from, Ogre::Real to)
            {
                this->addBoundaryBox(Ogre::Vector3(0.0f, from, zFront), Ogre::Vector3(thickness, to, zBack), Ogre::Vector3::UNIT_X);
            });

        // ── Right wall: inner face points towards -X ─────────────────────────────
        emitRuns(BoundarySide::RIGHT, wallCellSize, innerBottom, Ogre::Vector3::NEGATIVE_UNIT_X,
            [this, width, thickness, zFront, zBack](Ogre::Real from, Ogre::Real to)
            {
                this->addBoundaryBox(Ogre::Vector3(width - thickness, from, zFront), Ogre::Vector3(width, to, zBack), Ogre::Vector3::NEGATIVE_UNIT_X);
            });

        this->createBoundaryMesh();

        this->regenerateGrass();
        this->regenerateTrees();
    }

    void ProceduralPlatformBoundaryComponent::addFloorSurfaceFrames(Ogre::Real fromX, Ogre::Real toX, Ogre::Real y, Ogre::Real zCentre, Ogre::Real spanAcross)
    {
        // One frame per meter of walkable floor, so the blade count follows the real area.
        const Ogre::Real span = toX - fromX;
        if (span < 0.0001f || spanAcross < 0.0001f)
        {
            return;
        }

        const int frameCount = std::max(1, static_cast<int>(std::ceil(span)));
        const Ogre::Real step = span / static_cast<Ogre::Real>(frameCount);

        for (int i = 0; i < frameCount; ++i)
        {
            BoundarySurfaceFrame frame;
            frame.position = Ogre::Vector3(fromX + step * (static_cast<Ogre::Real>(i) + 0.5f), y, zCentre);
            frame.normal = Ogre::Vector3::UNIT_Y;
            frame.tangent = Ogre::Vector3::UNIT_X;
            frame.spanAlong = step;
            frame.spanAcross = spanAcross;
            this->surfaceFrames.push_back(frame);
        }
    }

    void ProceduralPlatformBoundaryComponent::createBoundaryMesh(void)
    {
        if (0 == this->currentSurfaceVertexIndex && 0 == this->currentGroundVertexIndex && 0 == this->currentCapVertexIndex && 0 == this->currentFloorVertexIndex)
        {
            this->destroyBoundaryMesh();
            return;
        }

        std::vector<float> surfaceVerticesCopy = this->surfaceVertices;
        std::vector<Ogre::uint32> surfaceIndicesCopy = this->surfaceIndices;
        const size_t numSurfaceVertices = this->currentSurfaceVertexIndex;

        std::vector<float> groundVerticesCopy = this->groundVertices;
        std::vector<Ogre::uint32> groundIndicesCopy = this->groundIndices;
        const size_t numGroundVertices = this->currentGroundVertexIndex;

        std::vector<float> capVerticesCopy = this->capVertices;
        std::vector<Ogre::uint32> capIndicesCopy = this->capIndices;
        const size_t numCapVertices = this->currentCapVertexIndex;

        std::vector<float> floorVerticesCopy = this->floorVertices;
        std::vector<Ogre::uint32> floorIndicesCopy = this->floorIndices;
        const size_t numFloorVertices = this->currentFloorVertexIndex;

        GraphicsModule::RenderCommand renderCommand =
            [this, surfaceVerticesCopy, surfaceIndicesCopy, numSurfaceVertices, groundVerticesCopy, groundIndicesCopy, numGroundVertices, capVerticesCopy, capIndicesCopy, numCapVertices, floorVerticesCopy, floorIndicesCopy, numFloorVertices]()
        {
            this->createBoundaryMeshInternal(surfaceVerticesCopy, surfaceIndicesCopy, numSurfaceVertices, groundVerticesCopy, groundIndicesCopy, numGroundVertices, capVerticesCopy, capIndicesCopy, numCapVertices, floorVerticesCopy, floorIndicesCopy,
                numFloorVertices);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformBoundaryComponent::createBoundaryMesh");

        this->updatePhysicsCollision();

        // The boundary's own extents just changed - a dimension, a doorway, an undo/redo. See
        // notifySceneBoundsDirty for why this does not compute the scene bounds itself.
        this->notifySceneBoundsDirty();
    }

    void ProceduralPlatformBoundaryComponent::createBoundaryMeshInternal(const std::vector<float>& surfaceVerts, const std::vector<Ogre::uint32>& surfaceInds, size_t numSurfaceVerts, const std::vector<float>& groundVerts,
        const std::vector<Ogre::uint32>& groundInds, size_t numGroundVerts, const std::vector<float>& capVerts, const std::vector<Ogre::uint32>& capInds, size_t numCapVerts, const std::vector<float>& floorVerts,
        const std::vector<Ogre::uint32>& floorInds, size_t numFloorVerts)
    {
        //  RUNS ON RENDER THREAD!
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

        // Destroy first, then rebuild. The boundary is regenerated whole on every change (see the
        // file header), so there is never a partial-update path to get wrong.
        if (nullptr != this->boundaryItem)
        {
            this->gameObjectPtr->getSceneNode()->detachObject(this->boundaryItem);
            sceneManager->destroyItem(this->boundaryItem);
            this->boundaryItem = nullptr;

            // Counterpart to gameObjectPtr->init(item) further down: the game object still points
            // at the item about to be freed, and the selection ray would read released memory in
            // the window before the new item replaces it.
            this->gameObjectPtr->nullMovableObject();
        }

        {
            Ogre::ResourcePtr existing = Ogre::MeshManager::getSingleton().getByName(this->boundaryMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
            if (false == existing.isNull())
            {
                Ogre::MeshManager::getSingleton().remove(existing->getHandle());
            }
        }

        Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().createManual(this->boundaryMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, &NOWA::gDummyMeshLoader);
        mesh->_setVaoManager(vaoManager);

        Ogre::Aabb bounds;
        Ogre::Vector3 aabbMin(std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
        Ogre::Vector3 aabbMax(-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max());

        // BUGFIX: the vertex declaration used to be position + normal + uv only, with the 8 floats
        // per vertex copied straight through. Any PBS datablock carrying a normal map then failed
        // with "Renderable can't use normal maps but datablock wants normal maps", Ogre fell back
        // to the default datablock, and the boundary rendered untextured - exactly what the log
        // showed for both grass_clean and rockClif_D.
        //
        // A normal map is sampled in tangent space, so the renderable has to supply VES_TANGENT.
        // The geometry buffers still hold 8 floats per vertex (pos, normal, uv); the tangent is
        // derived here while expanding them to 12, which is the same 8 -> 12 expansion
        // ProceduralPlatformComponent does in its own buildSubMesh - and the reason that component
        // never hit this.
        Ogre::VertexElement2Vec elements;
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

        const size_t srcFloatsPerVertex = 8u;
        const size_t dstFloatsPerVertex = 12u;

        auto buildSubMesh = [&](const std::vector<float>& verts, const std::vector<Ogre::uint32>& inds, size_t vertexCount, const char* label)
        {
            // Only created when it actually has geometry - an empty submesh would need a dummy VAO
            // with zero indices, which is exactly the trap that broke MeshModifyComponent on the
            // platform component's dead junction buffer.
            if (0u == vertexCount || true == inds.empty())
            {
                return;
            }

            float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertexCount * dstFloatsPerVertex * sizeof(float), Ogre::MEMCATEGORY_GEOMETRY));

            for (size_t vi = 0u; vi < vertexCount; ++vi)
            {
                const size_t srcOffset = vi * srcFloatsPerVertex;
                const size_t dstOffset = vi * dstFloatsPerVertex;

                const Ogre::Vector3 position(verts[srcOffset + 0], verts[srcOffset + 1], verts[srcOffset + 2]);
                aabbMin.makeFloor(position);
                aabbMax.makeCeil(position);

                vertexData[dstOffset + 0] = position.x;
                vertexData[dstOffset + 1] = position.y;
                vertexData[dstOffset + 2] = position.z;

                const Ogre::Vector3 normal(verts[srcOffset + 3], verts[srcOffset + 4], verts[srcOffset + 5]);
                vertexData[dstOffset + 3] = normal.x;
                vertexData[dstOffset + 4] = normal.y;
                vertexData[dstOffset + 5] = normal.z;

                // Same tangent construction as ProceduralPlatformComponent: cross the normal with
                // world up, and fall back to world X for faces that are themselves nearly
                // horizontal, where world up would be parallel to the normal and the cross product
                // would collapse to zero. Every boundary face is axis aligned, so this yields a
                // clean tangent for all six directions of every box.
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
                vertexData[dstOffset + 9] = 1.0f; // handedness

                vertexData[dstOffset + 10] = verts[srcOffset + 6];
                vertexData[dstOffset + 11] = verts[srcOffset + 7];
            }

            Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(inds.size() * sizeof(Ogre::uint32), Ogre::MEMCATEGORY_GEOMETRY));
            memcpy(indexData, inds.data(), inds.size() * sizeof(Ogre::uint32));

            Ogre::VertexBufferPacked* vertexBuffer = nullptr;
            Ogre::IndexBufferPacked* indexBuffer = nullptr;

            try
            {
                vertexBuffer = vaoManager->createVertexBuffer(elements, vertexCount, Ogre::BT_IMMUTABLE, vertexData, true);
                indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, inds.size(), Ogre::BT_IMMUTABLE, indexData, true);
            }
            catch (const Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, Ogre::String("[ProceduralPlatformBoundaryComponent] Failed to create ") + label + " buffers: " + e.getDescription());
                return;
            }

            Ogre::VertexBufferPackedVec vertexBuffers;
            vertexBuffers.push_back(vertexBuffer);

            Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

            Ogre::SubMesh* subMesh = mesh->createSubMesh();
            subMesh->mVao[Ogre::VpNormal].push_back(vao);
            subMesh->mVao[Ogre::VpShadow].push_back(vao);
        };

        buildSubMesh(surfaceVerts, surfaceInds, numSurfaceVerts, "surface");
        buildSubMesh(groundVerts, groundInds, numGroundVerts, "ground");
        buildSubMesh(capVerts, capInds, numCapVerts, "cap");
        buildSubMesh(floorVerts, floorInds, numFloorVerts, "floor");

        if (aabbMin.x > aabbMax.x)
        {
            aabbMin = aabbMax = Ogre::Vector3::ZERO;
        }

        bounds.setExtents(aabbMin, aabbMax);
        mesh->_setBounds(bounds, false);
        mesh->_setBoundingSphereRadius(bounds.getRadius());

        if (false == mesh->hasValidShadowMappingVaos())
        {
            mesh->prepareForShadowMapping(true);
        }

        Ogre::SceneNode* sceneNode = this->gameObjectPtr->getSceneNode();
        const bool nodeIsStatic = sceneNode->isStatic();
        this->boundaryItem = sceneManager->createItem(mesh, true == nodeIsStatic ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC);
        this->boundaryItem->setName("ProceduralBoundaryItem_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()));
        this->boundaryItem->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
        this->boundaryItem->setQueryFlags(this->gameObjectPtr->getCategoryId());
        this->boundaryItem->setCastShadows(this->gameObjectPtr->getCastShadows());

        const Ogre::String surfaceDbName = this->surfaceDatablock->getString();
        const Ogre::String groundDbName = this->groundDatablock->getString();

        // Submesh 0 is SURFACE and submesh 1 is GROUND, but only when both actually exist. A
        // boundary whose inner faces were all cut away would have just one - so the datablocks are
        // assigned by counting what was created rather than by assuming a fixed layout.
        unsigned int subItemIndex = 0u;
        if (0u != numSurfaceVerts && false == surfaceInds.empty())
        {
            if (false == surfaceDbName.empty() && subItemIndex < this->boundaryItem->getNumSubItems())
            {
                Ogre::HlmsDatablock* db = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(surfaceDbName);
                if (nullptr != db)
                {
                    this->boundaryItem->getSubItem(subItemIndex)->setDatablock(db);
                }
            }
            ++subItemIndex;
        }
        if (0u != numGroundVerts && false == groundInds.empty())
        {
            if (false == groundDbName.empty() && subItemIndex < this->boundaryItem->getNumSubItems())
            {
                Ogre::HlmsDatablock* db = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(groundDbName);
                if (nullptr != db)
                {
                    this->boundaryItem->getSubItem(subItemIndex)->setDatablock(db);
                }
            }
            ++subItemIndex;
        }
        if (0u != numCapVerts && false == capInds.empty())
        {
            if (subItemIndex < this->boundaryItem->getNumSubItems())
            {
                // A missing cap datablock falls back to the ground's, so a typo shows rock instead of
                // the default white.
                Ogre::HlmsDatablock* db = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(this->floorCapDatablock->getString());
                if (nullptr == db && false == groundDbName.empty())
                {
                    db = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(groundDbName);
                }
                if (nullptr != db)
                {
                    this->boundaryItem->getSubItem(subItemIndex)->setDatablock(db);
                }
            }
            ++subItemIndex;
        }
        if (0u != numFloorVerts && false == floorInds.empty() && subItemIndex < this->boundaryItem->getNumSubItems())
        {
            // A missing floor datablock falls back to the surface's, like the cap falls back to the ground's.
            Ogre::HlmsDatablock* db = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(this->floorDatablock->getString());
            if (nullptr == db && false == surfaceDbName.empty())
            {
                db = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(surfaceDbName);
            }
            if (nullptr != db)
            {
                this->boundaryItem->getSubItem(subItemIndex)->setDatablock(db);
            }
        }

        this->gameObjectPtr->getSceneNode()->attachObject(this->boundaryItem);
        this->boundaryItem->setCastShadows(this->gameObjectPtr->getCastShadows());

        // setDoNotDestroyMovableObject(true) goes with it: this component owns the item and
        // destroys it itself, so the GameObject must not also try to. Both calls, in this order,
        // are exactly what ProceduralPlatformComponent does after attaching its platform item.
        this->gameObjectPtr->setDoNotDestroyMovableObject(true);
        this->gameObjectPtr->init(this->boundaryItem);

        if (false == this->gameObjectPtr->isDynamic())
        {
            sceneManager->notifyStaticAabbDirty(this->boundaryItem);
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformBoundaryComponent] Boundary mesh created: " + Ogre::StringConverter::toString(static_cast<unsigned int>(numSurfaceVerts)) + " surface vertices, " +
                                                                               Ogre::StringConverter::toString(static_cast<unsigned int>(numGroundVerts)) + " ground vertices, " +
                                                                               Ogre::StringConverter::toString(static_cast<unsigned int>(this->removedCells.size())) + " cells removed.");
    }

    void ProceduralPlatformBoundaryComponent::destroyBoundaryMesh(void)
    {
        // Captured before the render command runs, so the notify below fires only when there was
        // actually something removed - not on a no-op call where the item was already gone.
        const bool hadItem = (nullptr != this->boundaryItem);

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (nullptr == this->boundaryItem)
            {
                return;
            }

            Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

            if (nullptr != this->gameObjectPtr->getSceneNode())
            {
                this->gameObjectPtr->getSceneNode()->detachObject(this->boundaryItem);
            }
            sceneManager->destroyItem(this->boundaryItem);
            this->boundaryItem = nullptr;
            this->gameObjectPtr->nullMovableObject();

            Ogre::ResourcePtr existing = Ogre::MeshManager::getSingleton().getByName(this->boundaryMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
            if (false == existing.isNull())
            {
                Ogre::MeshManager::getSingleton().remove(existing->getHandle());
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformBoundaryComponent::destroyBoundaryMesh");

        if (true == hadItem)
        {
            // The boundary just disappeared (deactivated, emptied by dimensions, or the component
            // is being removed) - the scene's overall extents may have shrunk.
            this->notifySceneBoundsDirty();
        }
    }

    void ProceduralPlatformBoundaryComponent::notifySceneBoundsDirty(void) const
    {
        // Guarded the same way scheduleSegmentOverlayUpdate already is elsewhere in this file: a
        // scene teardown destroys game objects one at a time, and each one's destruction would
        // otherwise fire a bounds update for a game object that is itself about to disappear.
        if (true == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            return;
        }

        // A level boundary's whole purpose is to define what the level's extents ARE, so the boundary's own
        // world-space box is the answer, computed directly from this component's own dimensions and transform.
        const Ogre::Real width = this->boundaryWidth->getReal();
        const Ogre::Real height = this->boundaryHeight->getReal();
        const Ogre::Real depth = this->boundaryDepth->getReal();

        // Local-space box, exactly the outer extents rebuildMesh() builds: x in [0, width], y in
        // [0, height], z in [-depth/2, +depth/2].
        const Ogre::Vector3 localMin(0.0f, 0.0f, -depth * 0.5f);
        const Ogre::Vector3 localMax(width, height, depth * 0.5f);

        const Ogre::Vector3 nodePosition = this->gameObjectPtr->getSceneNode()->_getDerivedPositionUpdated();
        const Ogre::Quaternion nodeOrientation = this->gameObjectPtr->getSceneNode()->_getDerivedOrientationUpdated();
        const Ogre::Vector3 nodeScale = this->gameObjectPtr->getSceneNode()->_getDerivedScaleUpdated();

        // All 8 corners of the local box are transformed rather than just min/max, because a rotated
        // boundary's world-space AABB is not simply the transform of its two local corners.
        Ogre::Vector3 worldMin(std::numeric_limits<Ogre::Real>::max(), std::numeric_limits<Ogre::Real>::max(), std::numeric_limits<Ogre::Real>::max());
        Ogre::Vector3 worldMax(-std::numeric_limits<Ogre::Real>::max(), -std::numeric_limits<Ogre::Real>::max(), -std::numeric_limits<Ogre::Real>::max());

        for (int cx = 0; cx < 2; ++cx)
        {
            for (int cy = 0; cy < 2; ++cy)
            {
                for (int cz = 0; cz < 2; ++cz)
                {
                    const Ogre::Vector3 localCorner(0 == cx ? localMin.x : localMax.x, 0 == cy ? localMin.y : localMax.y, 0 == cz ? localMin.z : localMax.z);
                    const Ogre::Vector3 worldCorner = nodePosition + nodeOrientation * (localCorner * nodeScale);
                    worldMin.makeFloor(worldCorner);
                    worldMax.makeCeil(worldCorner);
                }
            }
        }

        // Only the event was queued, but Core kept the old bounds of the full scene scan from the .scene file.
        // CameraBehaviorFollow2DComponent::setActivated and everything else that asks Core::getCurrentSceneBoundLeftNear/RightFar
        // got the wrong (bigger) bounds, so the camera could look over the boundary. Core::setCurrentSceneBounds stores the bounds
        // AND queues the same EventDataBoundsUpdated as before.
        Core::getSingletonPtr()->setCurrentSceneBounds(worldMin, worldMax);
    }

    void ProceduralPlatformBoundaryComponent::updatePhysicsCollision(void)
    {
        if (nullptr == this->boundaryItem)
        {
            return;
        }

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
    }

    // =========================================================================================
    // Cell picking
    // =========================================================================================

    bool ProceduralPlatformBoundaryComponent::raycastBoundaryPlane(Ogre::Real screenX, Ogre::Real screenY, const Ogre::Vector3& planeNormal, Ogre::Real planeOffset, Ogre::Vector3& hitPosition) const
    {
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        if (nullptr == camera)
        {
            return false;
        }

        const Ogre::Ray ray = camera->getCameraToViewportRay(screenX, screenY);

        // The plane is expressed in the game object's LOCAL space, so the ray is transformed into
        // that space rather than the plane out of it. That keeps a rotated or moved boundary
        // working without a single extra case: the cell grid only ever exists in local meters.
        const Ogre::Vector3 localOrigin = this->gameObjectPtr->getSceneNode()->convertWorldToLocalPosition(ray.getOrigin());
        const Ogre::Vector3 localDirection = this->gameObjectPtr->getSceneNode()->convertWorldToLocalDirection(ray.getDirection(), false);

        const Ogre::Ray localRay(localOrigin, localDirection);
        const Ogre::Plane plane(planeNormal, planeOffset);

        const std::pair<bool, Ogre::Real> result = localRay.intersects(plane);
        if (false == result.first)
        {
            return false;
        }

        hitPosition = localRay.getPoint(result.second);
        return true;
    }

    bool ProceduralPlatformBoundaryComponent::pickCell(Ogre::Real screenX, Ogre::Real screenY, BoundaryCell& outCell) const
    {
        const Ogre::Real width = this->boundaryWidth->getReal();
        const Ogre::Real height = this->boundaryHeight->getReal();
        Ogre::Real thickness = std::min(this->wallThickness->getReal(), std::min(width, height) * 0.4f);

        const Ogre::Real innerBottom = thickness;
        const Ogre::Real innerTop = height - thickness;

        // Every side is tested against its own INNER plane - the face the designer is actually
        // looking at - and the nearest valid hit wins. Testing the inner faces rather than the
        // outer shell is what makes clicking do the obvious thing when the camera is inside the
        // level, which is where it always is while building one.
        struct SideTest
        {
            BoundarySide side;
            Ogre::Vector3 normal;
            Ogre::Real offset;
        };

        const SideTest tests[4] = {{BoundarySide::FLOOR, Ogre::Vector3::UNIT_Y, thickness}, {BoundarySide::CEILING, Ogre::Vector3::UNIT_Y, innerTop}, {BoundarySide::LEFT, Ogre::Vector3::UNIT_X, thickness},
            {BoundarySide::RIGHT, Ogre::Vector3::UNIT_X, width - thickness}};

        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        if (nullptr == camera)
        {
            return false;
        }

        const Ogre::Vector3 localCameraPosition = this->gameObjectPtr->getSceneNode()->convertWorldToLocalPosition(camera->getDerivedPosition());

        bool found = false;
        Ogre::Real bestDistanceSq = std::numeric_limits<Ogre::Real>::max();

        for (const SideTest& test : tests)
        {
            Ogre::Vector3 hit;
            if (false == this->raycastBoundaryPlane(screenX, screenY, test.normal, test.offset, hit))
            {
                continue;
            }

            // Reject hits outside the side's own extent, so clicking past the end of a wall does
            // not silently select its last cell.
            int cellIndex = -1;

            if (BoundarySide::FLOOR == test.side || BoundarySide::CEILING == test.side)
            {
                if (hit.x < 0.0f || hit.x > width)
                {
                    continue;
                }
                const int cellCount = this->getCellCount(test.side);
                const Ogre::Real cellSize = width / static_cast<Ogre::Real>(cellCount);
                cellIndex = static_cast<int>(std::floor(hit.x / cellSize));
                cellIndex = Ogre::Math::Clamp(cellIndex, 0, cellCount - 1);
            }
            else
            {
                if (hit.y < innerBottom || hit.y > innerTop)
                {
                    continue;
                }
                const int cellCount = this->getCellCount(test.side);
                const Ogre::Real cellSize = (innerTop - innerBottom) / static_cast<Ogre::Real>(cellCount);
                cellIndex = static_cast<int>(std::floor((hit.y - innerBottom) / cellSize));
                cellIndex = Ogre::Math::Clamp(cellIndex, 0, cellCount - 1);
            }

            const Ogre::Real distanceSq = hit.squaredDistance(localCameraPosition);
            if (distanceSq < bestDistanceSq)
            {
                bestDistanceSq = distanceSq;
                outCell.side = test.side;
                outCell.index = cellIndex;
                found = true;
            }
        }

        return found;
    }

    void ProceduralPlatformBoundaryComponent::getCellOutline(const BoundaryCell& cell, std::vector<Ogre::Vector3>& outCorners) const
    {
        outCorners.clear();

        const Ogre::Real width = this->boundaryWidth->getReal();
        const Ogre::Real height = this->boundaryHeight->getReal();
        const Ogre::Real depth = this->boundaryDepth->getReal();
        const Ogre::Real thickness = std::min(this->wallThickness->getReal(), std::min(width, height) * 0.4f);

        // Nudged a little off the surface towards the level's interior, so the outline never
        // z-fights with the face it is outlining.
        const Ogre::Real push = 0.02f;

        const Ogre::Real zFront = -depth * 0.5f + push;
        const Ogre::Real zBack = depth * 0.5f - push;

        const Ogre::Real innerBottom = thickness;
        const Ogre::Real innerTop = height - thickness;

        if (BoundarySide::FLOOR == cell.side || BoundarySide::CEILING == cell.side)
        {
            const int cellCount = this->getCellCount(cell.side);
            const Ogre::Real cellSize = width / static_cast<Ogre::Real>(cellCount);
            const Ogre::Real from = static_cast<Ogre::Real>(cell.index) * cellSize;
            const Ogre::Real to = from + cellSize;

            Ogre::Real y = thickness + push;
            if (BoundarySide::CEILING == cell.side)
            {
                y = innerTop - push;
            }

            outCorners.push_back(Ogre::Vector3(from, y, zFront));
            outCorners.push_back(Ogre::Vector3(to, y, zFront));
            outCorners.push_back(Ogre::Vector3(to, y, zBack));
            outCorners.push_back(Ogre::Vector3(from, y, zBack));
        }
        else
        {
            const int cellCount = this->getCellCount(cell.side);
            const Ogre::Real cellSize = (innerTop - innerBottom) / static_cast<Ogre::Real>(cellCount);
            const Ogre::Real from = innerBottom + static_cast<Ogre::Real>(cell.index) * cellSize;
            const Ogre::Real to = from + cellSize;

            Ogre::Real x = thickness + push;
            if (BoundarySide::RIGHT == cell.side)
            {
                x = width - thickness - push;
            }

            outCorners.push_back(Ogre::Vector3(x, from, zFront));
            outCorners.push_back(Ogre::Vector3(x, to, zFront));
            outCorners.push_back(Ogre::Vector3(x, to, zBack));
            outCorners.push_back(Ogre::Vector3(x, from, zBack));
        }
    }

    // =========================================================================================
    // Selection overlay
    // =========================================================================================

    void ProceduralPlatformBoundaryComponent::createSegmentOverlay(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->segOverlayNode = this->gameObjectPtr->getSceneManager()->getRootSceneNode()->createChildSceneNode();

            this->segOverlayObject = this->gameObjectPtr->getSceneManager()->createManualObject();
            this->segOverlayObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
            this->segOverlayObject->setName("BoundarySegOverlay_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()));
            this->segOverlayObject->setQueryFlags(0u);
            this->segOverlayObject->setCastShadows(false);
            this->segOverlayNode->attachObject(this->segOverlayObject);
            this->segOverlayNode->setVisible(false);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "ProceduralPlatformBoundaryComponent::createSegmentOverlay");
    }

    void ProceduralPlatformBoundaryComponent::destroySegmentOverlay(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            if (nullptr == this->segOverlayNode)
            {
                return;
            }
            this->segOverlayNode->detachAllObjects();
            if (nullptr != this->segOverlayObject)
            {
                this->gameObjectPtr->getSceneManager()->destroyManualObject(this->segOverlayObject);
                this->segOverlayObject = nullptr;
            }
            this->segOverlayNode->getParentSceneNode()->removeAndDestroyChild(this->segOverlayNode);
            this->segOverlayNode = nullptr;
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "ProceduralPlatformBoundaryComponent::destroySegmentOverlay");
    }

    void ProceduralPlatformBoundaryComponent::scheduleSegmentOverlayUpdate(void)
    {
        if (true == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            return;
        }

        if (nullptr == this->segOverlayObject || nullptr == this->gameObjectPtr)
        {
            return;
        }

        const bool segmentMode = (EditMode::SEGMENT == this->getEditModeEnum());

        // BUGFIX: the overlay used to require a SELECTED cell, so with nothing selected yet -
        // which is the state Segment mode always starts in - absolutely nothing was drawn. There
        // was then no way to tell a working Segment mode from a broken one, and no indication of
        // where the one-meter cells actually sit before clicking.
        //
        // Now the whole cell grid is drawn as soon as Segment mode is active. That doubles as the
        // feedback that the mode is live at all.
        if (false == segmentMode)
        {
            NOWA::GraphicsModule::RenderCommand hideCmd = [this]()
            {
                if (nullptr != this->segOverlayObject)
                {
                    this->segOverlayObject->clear();
                }
                if (nullptr != this->segOverlayNode)
                {
                    this->segOverlayNode->setVisible(false);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(hideCmd), "ProceduralPlatformBoundaryComponent::segOverlay_hide");
            return;
        }

        struct LV
        {
            Ogre::Vector3 pos;
            Ogre::ColourValue col;
        };
        std::vector<LV> lines;

        // Colour carries the state, so the designer can see at a glance what a key press will do:
        // dim grey for an ordinary solid cell, green for an existing doorway, amber for whatever
        // is selected right now.
        const Ogre::ColourValue colourGrid(0.35f, 0.35f, 0.35f, 1.0f);
        const Ogre::ColourValue colourRemoved(0.20f, 0.90f, 0.30f, 1.0f);
        const Ogre::ColourValue colourSelected(1.00f, 0.75f, 0.00f, 1.0f);

        auto addCellOutline = [this, &lines](const BoundaryCell& cell, const Ogre::ColourValue& colour, bool withDiagonals)
        {
            std::vector<Ogre::Vector3> corners;
            this->getCellOutline(cell, corners);

            for (size_t i = 0u; i < corners.size(); ++i)
            {
                const Ogre::Vector3& a = corners[i];
                const Ogre::Vector3& b = corners[(i + 1u) % corners.size()];
                lines.push_back({a, colour});
                lines.push_back({b, colour});
            }

            // Diagonals make a cell read as filled rather than as a floating rectangle when seen
            // edge-on - which is most of the time on a floor or ceiling cell.
            if (true == withDiagonals && 4u == corners.size())
            {
                lines.push_back({corners[0], colour});
                lines.push_back({corners[2], colour});
                lines.push_back({corners[1], colour});
                lines.push_back({corners[3], colour});
            }
        };

        const BoundarySide allSides[4] = {BoundarySide::FLOOR, BoundarySide::CEILING, BoundarySide::LEFT, BoundarySide::RIGHT};

        for (const BoundarySide side : allSides)
        {
            const int cellCount = this->getCellCount(side);
            for (int index = 0; index < cellCount; ++index)
            {
                BoundaryCell cell;
                cell.side = side;
                cell.index = index;

                if (true == this->hasSelectedCell && cell == this->selectedCell)
                {
                    // Drawn last instead, so the selection is never overdrawn by the grid.
                    continue;
                }

                if (true == this->isCellRemoved(side, index))
                {
                    addCellOutline(cell, colourRemoved, true);
                }
                else
                {
                    addCellOutline(cell, colourGrid, false);
                }
            }
        }

        if (true == this->hasSelectedCell)
        {
            addCellOutline(this->selectedCell, colourSelected, true);
        }

        const Ogre::Vector3 nodePosition = this->gameObjectPtr->getSceneNode()->_getDerivedPositionUpdated();
        const Ogre::Quaternion nodeOrientation = this->gameObjectPtr->getSceneNode()->_getDerivedOrientationUpdated();
        const Ogre::Vector3 nodeScale = this->gameObjectPtr->getSceneNode()->_getDerivedScaleUpdated();

        NOWA::GraphicsModule::RenderCommand drawCmd = [this, lines = std::move(lines), nodePosition, nodeOrientation, nodeScale]()
        {
            if (nullptr == this->segOverlayObject)
            {
                return;
            }
            this->segOverlayObject->clear();

            if (true == lines.empty())
            {
                if (nullptr != this->segOverlayNode)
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
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] Overlay begin() FAILED: " + e.getDescription());
            }

            if (nullptr != this->segOverlayNode)
            {
                // The overlay node hangs off the scene root rather than the game object, so it has
                // to be given the object's full transform: the outline is built in local meters,
                // exactly like the boundary itself.
                this->segOverlayNode->setPosition(nodePosition);
                this->segOverlayNode->setOrientation(nodeOrientation);
                this->segOverlayNode->setScale(nodeScale);
                this->segOverlayNode->setVisible(true);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(drawCmd), "ProceduralPlatformBoundaryComponent::segOverlay_draw");
    }

    // =========================================================================================
    // Editor state and input
    // =========================================================================================

    ProceduralPlatformBoundaryComponent::EditMode ProceduralPlatformBoundaryComponent::getEditModeEnum(void) const
    {
        if ("Segment" == this->editMode->getListSelectedValue())
        {
            return EditMode::SEGMENT;
        }
        return EditMode::OBJECT;
    }

    void ProceduralPlatformBoundaryComponent::addInputListener(void)
    {
        const Ogre::String listenerName = ProceduralPlatformBoundaryComponent::getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        if (auto* core = InputDeviceCore::getSingletonPtr())
        {
            core->addKeyListener(this, listenerName);
            core->addMouseListener(this, listenerName);
        }
    }

    void ProceduralPlatformBoundaryComponent::removeInputListener(void)
    {
        const Ogre::String listenerName = ProceduralPlatformBoundaryComponent::getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        if (auto* core = InputDeviceCore::getSingletonPtr())
        {
            core->removeKeyListener(listenerName);
            core->removeMouseListener(listenerName);
        }
    }

    void ProceduralPlatformBoundaryComponent::claimEditFocus(void)
    {
        // Same mechanism as ProceduralPlatformComponent::claimEditFocus - one event type, one
        // handler, one truth. Several editing components can sit on the same game object, and
        // whichever one's modify-setter the designer touches last owns the mouse.
        unsigned short manipulationMode = NOWA::EditorManager::EDITOR_SELECT_MODE;
        if (EditMode::SEGMENT == this->getEditModeEnum())
        {
            manipulationMode = NOWA::EditorManager::EDITOR_MESH_MODIFY_MODE;
        }

        boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(manipulationMode, this->gameObjectPtr->getId(), ProceduralPlatformBoundaryComponent::getStaticClassName()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
    }

    bool ProceduralPlatformBoundaryComponent::isEditFocusOwner(void) const
    {
        // Empty means nobody has claimed editing on this game object, which is the normal case for
        // an object carrying a single editing component. Defaulting to "yes" there is what keeps a
        // lone boundary component working; the rule only bites once someone actually claims.
        if (true == this->editFocusOwner.empty())
        {
            return true;
        }
        return this->editFocusOwner == ProceduralPlatformBoundaryComponent::getStaticClassName();
    }

    void ProceduralPlatformBoundaryComponent::handleMeshModifyMode(NOWA::EventDataPtr eventData)
    {
        auto castEventData = boost::static_pointer_cast<EventDataEditorMode>(eventData);

        this->isEditorMeshModifyMode = (castEventData->getManipulationMode() == EditorManager::EDITOR_MESH_MODIFY_MODE);

        // Only a CLAIMING event carries an owner. Events built with the plain single-argument
        // constructor - EditorManager's own mode switches among them - must leave the recorded
        // owner alone, or every ordinary mode change would silently reassign editing.
        if (true == castEventData->hasEditFocusClaim() && castEventData->getGameObjectId() == this->gameObjectPtr->getId())
        {
            this->editFocusOwner = castEventData->getComponentClassName();
        }

        this->updateModificationState();
    }

    void ProceduralPlatformBoundaryComponent::handleGameObjectSelected(NOWA::EventDataPtr eventData)
    {
        auto castEventData = boost::static_pointer_cast<EventDataGameObjectSelected>(eventData);

        if (castEventData->getGameObjectId() == this->gameObjectPtr->getId())
        {
            this->isSelected = castEventData->getIsSelected();
            if (false == this->isSelected)
            {
                // Deselecting leaves Segment mode as well. A doorway cannot be cut on an object
                // that is not selected, so staying in Segment mode would only show a mode the
                // designer cannot act on.
                this->setEditMode("Object");
                return;
            }
        }
        else if (true == castEventData->getIsSelected())
        {
            // Another object was selected, so this one no longer is.
            this->isSelected = false;
        }

        // BUGFIX: selecting the object while Segment mode was already set did not put the EDITOR
        // into mesh modify mode. isEditorMeshModifyMode therefore stayed false and
        // updateModificationState refused to attach the input listener - Segment mode looked
        // switched on in the properties while nothing responded to clicks. Same nudge
        // ProceduralPlatformComponent gives in its own handler.
        if (false == castEventData->getIsPartOfMultiSelection())
        {
            if (EditMode::SEGMENT == this->getEditModeEnum())
            {
                boost::shared_ptr<EventDataEditorMode> eventDataEditorMode(new EventDataEditorMode(NOWA::EditorManager::EDITOR_MESH_MODIFY_MODE, this->gameObjectPtr->getId(), ProceduralPlatformBoundaryComponent::getStaticClassName()));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataEditorMode);
            }
        }

        this->updateModificationState();
    }

    void ProceduralPlatformBoundaryComponent::updateModificationState(void)
    {
        // Same diagnostic line ProceduralPlatformComponent has, and for the same reason: when
        // Segment mode "does nothing", exactly one of these four flags is false, and this line
        // says which one without any guessing.
        /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformBoundaryComponent] updateModificationState: activated=" + Ogre::StringConverter::toString(this->activated->getBool()) +
                                                                               " meshModifyMode=" + Ogre::StringConverter::toString(this->isEditorMeshModifyMode) + " selected=" + Ogre::StringConverter::toString(this->isSelected) +
                                                                               " focusOwner=" + Ogre::StringConverter::toString(this->isEditFocusOwner()) + " editMode=" + this->editMode->getListSelectedValue());*/

        // BUGFIX: this used to require EditMode::SEGMENT as a fifth condition. That looked
        // harmless - there is nothing to do in Object mode anyway - but it made the component
        // deaf at exactly the wrong moment. claimEditFocus() QUEUES its EventDataEditorMode, so
        // when the designer switches to Segment the sequence is: editMode becomes Segment ->
        // updateModificationState runs while isEditorMeshModifyMode is still false -> no listener
        // -> and the only thing that would re-run this is handleMeshModifyMode, which fires a
        // frame later. If anything in between reset the state, the listener was never attached at
        // all, and no click ever reached pickCell.
        //
        // ProceduralPlatformComponent gates on four conditions, not five, and lets its input
        // handlers decide what to do per edit mode. mousePressed and keyPressed here already do
        // exactly that - both return early unless Segment mode is active - so dropping the
        // condition costs nothing and removes the ordering trap.
        const bool shouldBeActive = this->activated->getBool() && this->isEditorMeshModifyMode && this->isSelected && this->isEditFocusOwner();

        if (true == shouldBeActive)
        {
            this->addInputListener();

            // Refresh the overlay whenever the component becomes active - covers the case where
            // the designer set Segment mode FIRST and only then clicked into mesh modify mode.
            this->scheduleSegmentOverlayUpdate();
        }
        else
        {
            this->removeInputListener();

            // Drop the selection along with the input. Leaving a highlighted cell behind after the
            // component stops listening would show a selection that no key can act on.
            if (true == this->hasSelectedCell)
            {
                this->hasSelectedCell = false;
            }
            this->scheduleSegmentOverlayUpdate();
        }
    }

    bool ProceduralPlatformBoundaryComponent::mouseMoved(const OIS::MouseEvent& evt)
    {
        return true;
    }

    bool ProceduralPlatformBoundaryComponent::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
    {
        if (false == this->activated->getBool() || EditMode::SEGMENT != this->getEditModeEnum())
        {
            return true;
        }

        if (OIS::MB_Left != id)
        {
            return true;
        }

        if (nullptr != NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget())
        {
            return true;
        }

        Ogre::Real screenX = 0.0f;
        Ogre::Real screenY = 0.0f;
        MathHelper::getInstance()->mouseToViewPort(evt.state.X.abs, evt.state.Y.abs, screenX, screenY, Core::getSingletonPtr()->getOgreRenderWindow());

        BoundaryCell cell;
        if (true == this->pickCell(screenX, screenY, cell))
        {
            this->selectedCell = cell;
            this->hasSelectedCell = true;
            this->scheduleSegmentOverlayUpdate();
            return false;
        }

        // Clicking past the boundary clears the selection, which is the least surprising way to
        // deselect. Logged because "click does nothing" and "click missed the boundary" look
        // identical on screen but have completely different causes.
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[ProceduralPlatformBoundaryComponent] Click at " + Ogre::StringConverter::toString(screenX) + ", " + Ogre::StringConverter::toString(screenY) + " did not hit any boundary cell.");

        if (true == this->hasSelectedCell)
        {
            this->hasSelectedCell = false;
            this->scheduleSegmentOverlayUpdate();
        }

        return true;
    }

    bool ProceduralPlatformBoundaryComponent::mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
    {
        return true;
    }

    bool ProceduralPlatformBoundaryComponent::keyPressed(const OIS::KeyEvent& evt)
    {
        if (OIS::KC_LSHIFT == evt.key || OIS::KC_RSHIFT == evt.key)
        {
            this->isShiftKeyDown = true;
            return true;
        }

        if (false == this->activated->getBool() || EditMode::SEGMENT != this->getEditModeEnum())
        {
            return true;
        }

        if (OIS::KC_X == evt.key && true == this->hasSelectedCell)
        {
            // X cuts, SHIFT+X closes. One key for both directions, because a doorway is edited by
            // looking at it and toggling, not by remembering two separate bindings.
            if (true == this->isShiftKeyDown)
            {
                this->restoreCell(static_cast<int>(this->selectedCell.side), this->selectedCell.index);
            }
            else
            {
                this->removeCell(static_cast<int>(this->selectedCell.side), this->selectedCell.index);
            }
            return false;
        }

        if (OIS::KC_ESCAPE == evt.key && true == this->hasSelectedCell)
        {
            this->hasSelectedCell = false;
            this->scheduleSegmentOverlayUpdate();
            return false;
        }

        return true;
    }

    bool ProceduralPlatformBoundaryComponent::keyReleased(const OIS::KeyEvent& evt)
    {
        if (OIS::KC_LSHIFT == evt.key || OIS::KC_RSHIFT == evt.key)
        {
            this->isShiftKeyDown = false;
        }
        return true;
    }

    // =========================================================================================
    // Setters and getters
    // =========================================================================================

    void ProceduralPlatformBoundaryComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);

        if (true == activated)
        {
            this->rebuildMesh();
        }
        else
        {
            this->surfaceFrames.clear();
            this->regenerateGrass();
            this->regenerateTrees();
            this->destroyBoundaryMesh();
        }

        this->updateModificationState();
    }

    bool ProceduralPlatformBoundaryComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void ProceduralPlatformBoundaryComponent::setBoundaryWidth(Ogre::Real width)
    {
        this->boundaryWidth->setValue(Ogre::Math::Clamp(width, 1.0f, 10000.0f));

        // Changing a dimension throws the whole boundary away and regenerates it, by design.
        // Removed cells are kept: a doorway is remembered as "floor, cell 12", so it survives the
        // level being made taller or deeper. Cells that fall outside the new size are simply never
        // emitted - they come back if the size is increased again, which is far friendlier than
        // silently discarding them on a mistyped number.
        this->rebuildMesh();
        this->scheduleSegmentOverlayUpdate();
    }

    Ogre::Real ProceduralPlatformBoundaryComponent::getBoundaryWidth(void) const
    {
        return this->boundaryWidth->getReal();
    }

    void ProceduralPlatformBoundaryComponent::setBoundaryHeight(Ogre::Real height)
    {
        this->boundaryHeight->setValue(Ogre::Math::Clamp(height, 1.0f, 10000.0f));
        this->rebuildMesh();
        this->scheduleSegmentOverlayUpdate();
    }

    Ogre::Real ProceduralPlatformBoundaryComponent::getBoundaryHeight(void) const
    {
        return this->boundaryHeight->getReal();
    }

    void ProceduralPlatformBoundaryComponent::setBoundaryDepth(Ogre::Real depth)
    {
        this->boundaryDepth->setValue(Ogre::Math::Clamp(depth, 0.1f, 1000.0f));
        this->rebuildMesh();
        this->scheduleSegmentOverlayUpdate();
    }

    Ogre::Real ProceduralPlatformBoundaryComponent::getBoundaryDepth(void) const
    {
        return this->boundaryDepth->getReal();
    }

    void ProceduralPlatformBoundaryComponent::setWallThickness(Ogre::Real thickness)
    {
        this->wallThickness->setValue(Ogre::Math::Clamp(thickness, 0.05f, 100.0f));
        this->rebuildMesh();
        this->scheduleSegmentOverlayUpdate();
    }

    Ogre::Real ProceduralPlatformBoundaryComponent::getWallThickness(void) const
    {
        return this->wallThickness->getReal();
    }

    void ProceduralPlatformBoundaryComponent::setSurfaceDatablock(const Ogre::String& datablock)
    {
        this->surfaceDatablock->setValue(datablock);
        this->rebuildMesh();
    }

    Ogre::String ProceduralPlatformBoundaryComponent::getSurfaceDatablock(void) const
    {
        return this->surfaceDatablock->getString();
    }

    void ProceduralPlatformBoundaryComponent::setGroundDatablock(const Ogre::String& datablock)
    {
        this->groundDatablock->setValue(datablock);
        this->rebuildMesh();
    }

    Ogre::String ProceduralPlatformBoundaryComponent::getGroundDatablock(void) const
    {
        return this->groundDatablock->getString();
    }

    void ProceduralPlatformBoundaryComponent::setSurfaceUVTiling(const Ogre::Vector2& tiling)
    {
        this->surfaceUVTiling->setValue(tiling);
        this->rebuildMesh();
    }

    Ogre::Vector2 ProceduralPlatformBoundaryComponent::getSurfaceUVTiling(void) const
    {
        return this->surfaceUVTiling->getVector2();
    }

    void ProceduralPlatformBoundaryComponent::setGroundUVTiling(const Ogre::Vector2& tiling)
    {
        this->groundUVTiling->setValue(tiling);
        this->rebuildMesh();
    }

    Ogre::Vector2 ProceduralPlatformBoundaryComponent::getGroundUVTiling(void) const
    {
        return this->groundUVTiling->getVector2();
    }

    void ProceduralPlatformBoundaryComponent::setEditMode(const Ogre::String& editMode)
    {
        this->editMode->setListSelectedValue(editMode);

        this->hasSelectedCell = false;

        // This component's modify-setter, so this is where it takes editing back from whichever
        // sibling had it - and, just as importantly, where the EDITOR is pushed into mesh modify
        // mode so segments can be picked straight away. claimEditFocus sends exactly that event,
        // with EDITOR_MESH_MODIFY_MODE when Segment is selected and EDITOR_SELECT_MODE otherwise.
        this->claimEditFocus();

        // BUGFIX: isEditorMeshModifyMode is set from the queued event above, which does not arrive
        // until the next event pump. Waiting for it means the listener is attached a frame late at
        // best, and never at all if the editor was ALREADY in mesh modify mode - in that case no
        // new mode event is broadcast, so handleMeshModifyMode never fires and the flag would stay
        // false forever. Setting it here from what was just requested makes the switch take effect
        // immediately; the event that follows simply confirms the same value.
        if (EditMode::SEGMENT == this->getEditModeEnum())
        {
            this->isEditorMeshModifyMode = true;
        }

        this->updateModificationState();
    }

    Ogre::String ProceduralPlatformBoundaryComponent::getEditMode(void) const
    {
        return this->editMode->getListSelectedValue();
    }

    void ProceduralPlatformBoundaryComponent::setFloorBevelSize(Ogre::Real bevelSize)
    {
        this->floorBevelSize->setValue(Ogre::Math::Clamp(bevelSize, 0.0f, 100.0f));
        this->rebuildMesh();
    }

    Ogre::Real ProceduralPlatformBoundaryComponent::getFloorBevelSize(void) const
    {
        return this->floorBevelSize->getReal();
    }

    void ProceduralPlatformBoundaryComponent::setFloorDatablock(const Ogre::String& datablock)
    {
        this->floorDatablock->setValue(datablock);
        this->rebuildMesh();
    }

    Ogre::String ProceduralPlatformBoundaryComponent::getFloorDatablock(void) const
    {
        return this->floorDatablock->getString();
    }

    void ProceduralPlatformBoundaryComponent::setFloorCapDatablock(const Ogre::String& datablock)
    {
        this->floorCapDatablock->setValue(datablock);
        this->rebuildMesh();
    }

    Ogre::String ProceduralPlatformBoundaryComponent::getFloorCapDatablock(void) const
    {
        return this->floorCapDatablock->getString();
    }

    void ProceduralPlatformBoundaryComponent::setFloorCapHeight(Ogre::Real capHeight)
    {
        this->floorCapHeight->setValue(Ogre::Math::Clamp(capHeight, 0.0f, 100.0f));
        this->rebuildMesh();
    }

    Ogre::Real ProceduralPlatformBoundaryComponent::getFloorCapHeight(void) const
    {
        return this->floorCapHeight->getReal();
    }

    void ProceduralPlatformBoundaryComponent::setUseGrass(bool useGrass)
    {
        this->useGrass->setValue(useGrass);
        this->regenerateGrass();
    }

    bool ProceduralPlatformBoundaryComponent::getUseGrass(void) const
    {
        return this->useGrass->getBool();
    }

    void ProceduralPlatformBoundaryComponent::setGrassMaterialName(const Ogre::String& materialName)
    {
        this->grassMaterialName->setValue(materialName);
        this->regenerateGrass();
    }

    Ogre::String ProceduralPlatformBoundaryComponent::getGrassMaterialName(void) const
    {
        return this->grassMaterialName->getString();
    }

    void ProceduralPlatformBoundaryComponent::setGrassDensity(Ogre::Real density)
    {
        this->grassDensity->setValue(Ogre::Math::Clamp(density, 0.1f, 200.0f));
        this->regenerateGrass();
    }

    Ogre::Real ProceduralPlatformBoundaryComponent::getGrassDensity(void) const
    {
        return this->grassDensity->getReal();
    }

    void ProceduralPlatformBoundaryComponent::setGrassBladeWidth(Ogre::Real width)
    {
        this->grassBladeWidth->setValue(Ogre::Math::Clamp(width, 0.01f, 2.0f));
        this->regenerateGrass();
    }

    Ogre::Real ProceduralPlatformBoundaryComponent::getGrassBladeWidth(void) const
    {
        return this->grassBladeWidth->getReal();
    }

    void ProceduralPlatformBoundaryComponent::setGrassBladeHeight(Ogre::Real height)
    {
        this->grassBladeHeight->setValue(Ogre::Math::Clamp(height, 0.05f, 5.0f));
        this->regenerateGrass();
    }

    Ogre::Real ProceduralPlatformBoundaryComponent::getGrassBladeHeight(void) const
    {
        return this->grassBladeHeight->getReal();
    }

    void ProceduralPlatformBoundaryComponent::setUseTrees(bool useTrees)
    {
        this->useTrees->setValue(useTrees);
        this->regenerateTrees();
    }

    bool ProceduralPlatformBoundaryComponent::getUseTrees(void) const
    {
        return this->useTrees->getBool();
    }

    void ProceduralPlatformBoundaryComponent::setTreeMeshName(const Ogre::String& meshName)
    {
        this->treeMeshName->setValue(meshName);
        this->regenerateTrees();
    }

    Ogre::String ProceduralPlatformBoundaryComponent::getTreeMeshName(void) const
    {
        return this->treeMeshName->getString();
    }

    void ProceduralPlatformBoundaryComponent::setTreeSpacing(Ogre::Real spacing)
    {
        this->treeSpacing->setValue(Ogre::Math::Clamp(spacing, 0.5f, 200.0f));
        this->regenerateTrees();
    }

    Ogre::Real ProceduralPlatformBoundaryComponent::getTreeSpacing(void) const
    {
        return this->treeSpacing->getReal();
    }

    void ProceduralPlatformBoundaryComponent::setTreeZStart(Ogre::Real zStart)
    {
        this->treeZStart->setValue(Ogre::Math::Clamp(zStart, 0.0f, 50.0f));
        this->regenerateTrees();
    }

    Ogre::Real ProceduralPlatformBoundaryComponent::getTreeZStart(void) const
    {
        return this->treeZStart->getReal();
    }

    void ProceduralPlatformBoundaryComponent::setTreeScale(Ogre::Real scale)
    {
        this->treeScale->setValue(Ogre::Math::Clamp(scale, 0.01f, 20.0f));
        this->regenerateTrees();
    }

    Ogre::Real ProceduralPlatformBoundaryComponent::getTreeScale(void) const
    {
        return this->treeScale->getReal();
    }

    void ProceduralPlatformBoundaryComponent::setTreeBranchClusterCount(int clusterCount)
    {
        this->treeBranchClusterCount->setValue(Ogre::Math::Clamp(clusterCount, 1, 64));
        this->regenerateTrees();
    }

    int ProceduralPlatformBoundaryComponent::getTreeBranchClusterCount(void) const
    {
        return this->treeBranchClusterCount->getInt();
    }

    // =========================================================================================
    // Swaying grass and trees on the floor
    // =========================================================================================

    void ProceduralPlatformBoundaryComponent::createGrassItems(void)
    {
        //  RUNS ON RENDER THREAD!
        //
        // Ported from ProceduralPlatformComponent::createGrassItems (itself adapted from
        // ProceduralFoliageVolumeComponent), so floor grass looks and sways exactly like
        // platform grass. Same cross-quad blade, same vertex layout, same wind UV convention:
        //   Bottom vertices: uv.y = 1.0 -> windFactor = 0 (rooted, no sway)
        //   Top vertices:    uv.y = 0.0 -> windFactor = 1 (tip, full sway)
        //
        // A blade is built in the SURFACE's frame (normal / tangent / binormal), so it stands off
        // the floor. Cells hang off the GameObject's own scene node in mesh-local
        // space, so the grass moves with the boundary.
        if (true == this->surfaceFrames.empty())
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
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] Grass datablock '" + this->grassMaterialName->getString() + "' not found in Wind HLMS or PBS. Grass will not be created.");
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

        // Group frames into 10m cells along the floor, matching the foliage component's own
        // cell size, so setRenderingDistance and frustum culling behave the same way.
        const Ogre::Real cellSize = 10.0f;
        std::map<int, std::vector<size_t>> cellMap;
        {
            Ogre::Real walked = 0.0f;
            for (size_t fi = 0; fi < this->surfaceFrames.size(); ++fi)
            {
                cellMap[static_cast<int>(std::floor(walked / cellSize))].push_back(fi);
                walked += this->surfaceFrames[fi].spanAlong;
            }
        }

        size_t cellIndex = 0u;

        for (auto& cellEntry : cellMap)
        {
            const std::vector<size_t>& cellFrames = cellEntry.second;

            // Blade count per frame is area * density, so density stays in blades per square
            // meter regardless of how finely the top happens to be subdivided.
            std::vector<size_t> bladesPerFrame(cellFrames.size(), 0u);
            size_t bladesInCell = 0u;
            for (size_t k = 0; k < cellFrames.size(); ++k)
            {
                const BoundarySurfaceFrame& f = this->surfaceFrames[cellFrames[k]];
                const size_t count = static_cast<size_t>(std::max(0.0f, f.spanAlong * f.spanAcross * density));
                bladesPerFrame[k] = count;
                bladesInCell += count;
            }

            if (0u == bladesInCell)
            {
                ++cellIndex;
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
                const BoundarySurfaceFrame& f = this->surfaceFrames[cellFrames[k]];

                // Orthonormal surface frame. binormal is the depth axis: the floor's top
                // lives entirely in the XY plane, so tangent x normal comes out along Z.
                Ogre::Vector3 up = f.normal;
                Ogre::Vector3 along = f.tangent;
                Ogre::Vector3 across = along.crossProduct(up);
                if (across.squaredLength() < 1e-8f)
                {
                    continue;
                }
                across.normalise();

                for (size_t b = 0; b < bladesPerFrame[k]; ++b)
                {
                    // Deterministic scatter, same idea as the foliage component's
                    // position-derived hash: no per-blade state is stored, yet a rebuild with
                    // unchanged attributes reproduces exactly the same field.
                    const Ogre::Real seed = f.position.x * 127.1f + f.position.y * 311.7f + f.position.z * 74.7f + static_cast<Ogre::Real>(b) * 43.3f;
                    const Ogre::Real r0 = std::fmod(std::abs(std::sin(seed) * 43758.5453f), 1.0f);
                    const Ogre::Real r1 = std::fmod(std::abs(std::sin(seed * 1.7f + 19.1f) * 24634.6345f), 1.0f);
                    const Ogre::Real r2 = std::fmod(std::abs(std::sin(seed * 2.3f + 7.7f) * 12784.1234f), 1.0f);

                    const Ogre::Vector3 root = f.position + along * ((r0 - 0.5f) * f.spanAlong) + across * ((r1 - 0.5f) * f.spanAcross);

                    const Ogre::Real angle = r2 * Ogre::Math::TWO_PI;
                    const Ogre::uint32 vBase = static_cast<Ogre::uint32>(bi * vertsPerBlade);

                    for (int q = 0; q < 2; ++q)
                    {
                        const Ogre::Real qa = angle + static_cast<Ogre::Real>(q) * Ogre::Math::HALF_PI;
                        // The blade's width axis, spun about the SURFACE normal rather than
                        // world Y - this is what makes the blade lie in the floor's own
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
                ++cellIndex;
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
                    "[ProceduralPlatformBoundaryComponent] Grass createVertexBuffer failed for cell " + Ogre::StringConverter::toString(static_cast<unsigned int>(cellIndex)) + ": " + e.getDescription());
                ++cellIndex;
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
                    "[ProceduralPlatformBoundaryComponent] Grass createIndexBuffer failed for cell " + Ogre::StringConverter::toString(static_cast<unsigned int>(cellIndex)) + ": " + e.getDescription());
                ++cellIndex;
                continue;
            }

            Ogre::VertexBufferPackedVec vbVec;
            vbVec.push_back(vb);
            Ogre::VertexArrayObject* mergedVao = vaoManager->createVertexArrayObject(vbVec, ib, Ogre::OT_TRIANGLE_LIST);

            const Ogre::String cellMeshName = "BoundaryGrassCell_GO" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_C" + Ogre::StringConverter::toString(static_cast<unsigned int>(cellIndex));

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
            cellItem->setName("BoundaryGrassItem_GO" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_C" + Ogre::StringConverter::toString(static_cast<unsigned int>(cellIndex)));

            if (cellItem->getNumSubItems() > 0u)
            {
                cellItem->getSubItem(0u)->setDatablock(grassDatablock);
            }

            cellItem->setRenderQueueGroup(renderQueue);
            cellItem->setCastShadows(false); // Grass never casts shadows.
            cellItem->setQueryFlags(this->gameObjectPtr->getCategoryId());
            // cellItem->setVisibilityFlags(NOWA::VISIBILITY_FLAG_GRASS);

            // Child of the boundary's own node, in mesh-local space - the same space the
            // frames were collected in - so the grass follows the boundary if the GameObject
            // is moved or reoriented.
            Ogre::SceneNode* cellNode = this->gameObjectPtr->getSceneNode()->createChildSceneNode(memoryType);
            cellNode->setPosition(cellCentre);
            cellNode->setOrientation(Ogre::Quaternion::IDENTITY);
            cellNode->setScale(Ogre::Vector3::UNIT_SCALE);
            cellNode->attachObject(cellItem);
            cellItem->setCastShadows(this->gameObjectPtr->getCastShadows());

            if (Ogre::SCENE_STATIC == memoryType)
            {
                // See ProceduralFoliageVolumeComponent: notifyStaticDirty(Node*) alone does
                // not refresh the Item's world AABB, and a stale one gets the grass culled
                // out of every view on the first rendered frame.
                sceneManager->notifyStaticAabbDirty(cellItem);
            }

            this->grassItems.push_back(cellItem);
            this->grassNodes.push_back(cellNode);

            ++cellIndex;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformBoundaryComponent] Grass: " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->surfaceFrames.size())) + " surface frames -> " +
                                                                               Ogre::StringConverter::toString(static_cast<unsigned int>(this->grassItems.size())) + " cell Items, material=" + this->grassMaterialName->getString());
    }

    void ProceduralPlatformBoundaryComponent::destroyGrassItems(void)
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
                    if (meshToRemove->getName().find("BoundaryGrassCell_") != Ogre::String::npos)
                    {
                        Ogre::MeshManager::getSingleton().remove(meshToRemove->getHandle());
                    }
                }
            }
        }

        this->grassItems.clear();
        this->grassNodes.clear();
    }

    bool ProceduralPlatformBoundaryComponent::isLeavesSubMesh(Ogre::HlmsDatablock* datablock) const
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

    void ProceduralPlatformBoundaryComponent::clusterLeafVerticesIntoBranches(const std::vector<Ogre::Vector3>& positions, int clusterCount, std::vector<int>& outBranchIds) const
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

    Ogre::HlmsDatablock* ProceduralPlatformBoundaryComponent::resolveSwayingLeavesDatablock(Ogre::HlmsDatablock* originalDatablock) const
    {
        // Same naming convention as ProceduralFoliageVolumeComponent: original name plus the
        // literal "Swaying" suffix, looked up in the Wind HLMS. Deliberately identical so a
        // Swaying datablock authored for the foliage component works for boundary trees too,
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
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] No Swaying Wind datablock '" + swayingName + "' found for leaves datablock '" + *originalDatablock->getNameStr() +
                                                                                    "'. Leaves will not sway - create it in a .material script (see SwayingTreeLeavesMaterials.material).");
            return nullptr;
        }

        return swayingDatablock;
    }

    bool ProceduralPlatformBoundaryComponent::prepareSwayingTreeMesh(void)
    {
        //  RUNS ON RENDER THREAD!
        //
        // Builds ONE rewritten clone of the authored tree mesh, which every instance then shares.
        //
        // The rewrite is the entire reason this function exists: HlmsWind's per-branch sway reads
        // (branchId, branchPhase) from VES_BLEND_WEIGHTS, a semantic no authored tree mesh
        // carries. ProceduralFoliageVolumeComponent bakes that attribute in while it merges
        // thousands of instances into cell meshes; a floor carries tens of trees, so the merge
        // machinery would be pure overhead here. Rewriting once and instancing normally gives the
        // same sway, keeps every tree individually cullable, and is a fraction of the code.
        //
        // Only leaf submeshes are rewritten. Trunk and bark submeshes are copied through
        // unchanged and keep their original datablock, so they stay rigid - which is what a trunk
        // should do.
        if (false == this->preparedTreeMeshName.empty())
        {
            // Already prepared for the current settings.
            return true;
        }

        const Ogre::String sourceMeshName = this->treeMeshName->getString();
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
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] Could not load tree mesh '" + sourceMeshName + "': " + e.getDescription());
            return false;
        }

        if (sourceMesh.isNull())
        {
            return false;
        }

        Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

        const Ogre::String targetMeshName = "BoundaryTree_GO" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());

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
                    "[ProceduralPlatformBoundaryComponent] Leaf submesh " + Ogre::StringConverter::toString(static_cast<unsigned int>(smIdx)) + " of tree mesh '" + sourceMeshName + "' has no POSITION element. It will not sway.");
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
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] Tree leaf createVertexBuffer failed: " + e.getDescription());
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
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralPlatformBoundaryComponent] Tree leaf createIndexBuffer failed: " + e.getDescription());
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

        this->preparedTreeMeshName = targetMeshName;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralPlatformBoundaryComponent] Prepared tree mesh '" + targetMeshName + "' from '" + sourceMeshName + "', " +
                                                                               Ogre::StringConverter::toString(static_cast<unsigned int>(leafSubMeshCount)) + " leaf submesh(es) clustered into " + Ogre::StringConverter::toString(clusterCount) +
                                                                               " branches.");
        return true;
    }

    void ProceduralPlatformBoundaryComponent::createTreeItems(void)
    {
        //  RUNS ON RENDER THREAD!
        if (true == this->surfaceFrames.empty())
        {
            return;
        }

        if (false == this->prepareSwayingTreeMesh())
        {
            return;
        }

        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

        const Ogre::Real spacing = std::max(0.5f, this->treeSpacing->getReal());
        const Ogre::Real scale = this->treeScale->getReal();
        const Ogre::Real depth = this->boundaryDepth->getReal();
        const Ogre::Real zStart = this->treeZStart->getReal();

        const bool parentIsStatic = this->gameObjectPtr->getSceneNode()->isStatic();
        Ogre::SceneMemoryMgrTypes memoryType = Ogre::SCENE_DYNAMIC;
        if (true == parentIsStatic)
        {
            memoryType = Ogre::SCENE_STATIC;
        }

        Ogre::MeshPtr treeMesh = Ogre::MeshManager::getSingleton().getByName(this->preparedTreeMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME).staticCast<Ogre::Mesh>();
        if (treeMesh.isNull())
        {
            return;
        }

        // Resolve the Swaying datablock per leaf submesh once, then apply it to every instance.
        std::vector<Ogre::HlmsDatablock*> subMeshDatablocks(treeMesh->getNumSubMeshes(), nullptr);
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
                    subMeshDatablocks[smIdx] = swayingDatablock;
                }
            }
        }

        // Walk the floor and drop a tree every 'spacing' meters. Distance-based rather than
        // per-frame, so the tree count follows the floor's real length.
        Ogre::Real walked = 0.0f;
        Ogre::Real nextTreeAt = spacing * 0.5f;
        size_t treeIndex = 0u;

        for (const BoundarySurfaceFrame& frame : this->surfaceFrames)
        {
            const Ogre::Real frameStart = walked;
            walked += frame.spanAlong;

            while (nextTreeAt >= frameStart && nextTreeAt < walked)
            {
                const Ogre::Real t = (nextTreeAt - frameStart) / std::max(0.001f, frame.spanAlong);
                nextTreeAt += spacing;

                // Deterministic per-tree jitter, same idea as the grass scatter: no per-instance
                // state is stored, yet a rebuild reproduces the identical layout.
                const Ogre::Real seed = frame.position.x * 71.3f + frame.position.y * 37.9f + static_cast<Ogre::Real>(treeIndex) * 91.7f;
                const Ogre::Real r0 = std::fmod(std::abs(std::sin(seed) * 43758.5453f), 1.0f);
                const Ogre::Real r1 = std::fmod(std::abs(std::sin(seed * 1.7f + 11.3f) * 24634.6345f), 1.0f);

                // ── The Z window ─────────────────────────────────────────────────
                // BUGFIX: this used to run towards +Z. The camera looks along -Z, so +Z is the
                // side FACING the player - exactly the running lane that has to stay clear. The
                // window now runs from the Tree Z Start line towards -Z, i.e. away from the
                // camera, and everything between that line and the front edge is left free.
                //
                // The frame's own Z is the centre of the boundary's depth, so the window is
                // expressed relative to it.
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

                const Ogre::Real treeZ = zBackEdge + r0 * (zStartLine - zBackEdge);

                // Position along the floor, at the surface, then into the Z window.
                Ogre::Vector3 position = frame.position + frame.tangent * ((t - 0.5f) * frame.spanAlong);
                position.z = treeZ;

                Ogre::Item* treeItem = sceneManager->createItem(treeMesh, memoryType);
                treeItem->setName("BoundaryTreeItem_GO" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_T" + Ogre::StringConverter::toString(static_cast<unsigned int>(treeIndex)));

                for (size_t smIdx = 0u; smIdx < treeItem->getNumSubItems() && smIdx < subMeshDatablocks.size(); ++smIdx)
                {
                    if (nullptr != subMeshDatablocks[smIdx])
                    {
                        treeItem->getSubItem(smIdx)->setDatablock(subMeshDatablocks[smIdx]);
                    }
                }

                treeItem->setQueryFlags(this->gameObjectPtr->getCategoryId());

                Ogre::SceneNode* treeNode = this->gameObjectPtr->getSceneNode()->createChildSceneNode(memoryType);
                treeNode->setPosition(position);
                // Upright in world space, per the design decision: a tree is not oriented to the
                // surface the way grass is. A surface-aligned tree would only differ on a slope,
                // where it would lean, which reads as broken rather than stylised. Only the spin about the trunk axis is randomised,
                // so repeated instances of one mesh do not look copy-pasted.
                treeNode->setOrientation(Ogre::Quaternion(Ogre::Radian(r1 * Ogre::Math::TWO_PI), Ogre::Vector3::UNIT_Y));
                treeNode->setScale(Ogre::Vector3(scale, scale, scale));
                treeNode->attachObject(treeItem);
                treeItem->setCastShadows(this->gameObjectPtr->getCastShadows());

                if (Ogre::SCENE_STATIC == memoryType)
                {
                    sceneManager->notifyStaticAabbDirty(treeItem);
                }

                this->treeItems.push_back(treeItem);
                this->treeNodes.push_back(treeNode);

                ++treeIndex;
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[ProceduralPlatformBoundaryComponent] Trees: " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->treeItems.size())) + " instances of '" + this->treeMeshName->getString() + "'.");
    }

    void ProceduralPlatformBoundaryComponent::destroyTreeItems(void)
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

        // The prepared mesh is shared by every instance, so it can only go once they are all
        // destroyed. Dropping it here rather than keeping it cached means a changed Tree Mesh or
        // Branch Clusters value takes effect on the next regenerate.
        if (false == this->preparedTreeMeshName.empty())
        {
            Ogre::ResourcePtr preparedMesh = Ogre::MeshManager::getSingleton().getByName(this->preparedTreeMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
            if (false == preparedMesh.isNull())
            {
                Ogre::MeshManager::getSingleton().remove(preparedMesh->getHandle());
            }
            this->preparedTreeMeshName.clear();
        }
    }

    void ProceduralPlatformBoundaryComponent::regenerateTrees(void)
    {
        // A clone's setters run before it has an owner; the grass and trees follow in its postInit.
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        // Same scheduling as regenerateGrass: called by rebuildMesh once the frames are refilled.
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->destroyTreeItems();
            if (true == this->useTrees->getBool())
            {
                this->createTreeItems();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformBoundaryComponent::regenerateTrees");
    }

    void ProceduralPlatformBoundaryComponent::regenerateGrass(void)
    {
        // A clone's setters run before it has an owner; the grass and trees follow in its postInit.
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        // The one entry point for "the grass is out of date". rebuildMesh refills surfaceFrames
        // (from the floor runs) and then calls this - the boundary is only rebuilt when an
        // attribute or a segment changes, never per mouse-move, so there is no dragging to protect.
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->destroyGrassItems();
            if (true == this->useGrass->getBool())
            {
                this->createGrassItems();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralPlatformBoundaryComponent::regenerateGrass");
    }

    // =========================================================================================
    // Lua API
    // =========================================================================================

    ProceduralPlatformBoundaryComponent* getProceduralPlatformBoundaryComponent(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<ProceduralPlatformBoundaryComponent>(gameObject->getComponentWithOccurrence<ProceduralPlatformBoundaryComponent>(occurrenceIndex)).get();
    }

    ProceduralPlatformBoundaryComponent* getProceduralPlatformBoundaryComponent(GameObject* gameObject)
    {
        return makeStrongPtr<ProceduralPlatformBoundaryComponent>(gameObject->getComponent<ProceduralPlatformBoundaryComponent>()).get();
    }

    ProceduralPlatformBoundaryComponent* getProceduralPlatformBoundaryComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<ProceduralPlatformBoundaryComponent>(gameObject->getComponentFromName<ProceduralPlatformBoundaryComponent>(name)).get();
    }

    void ProceduralPlatformBoundaryComponent::createStaticApiForLua(lua_State* lua, class_<GameObject>& gameObjectClass, class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<ProceduralPlatformBoundaryComponent, GameObjectComponent>("ProceduralPlatformBoundaryComponent")
                .def("setActivated", &ProceduralPlatformBoundaryComponent::setActivated)
                .def("isActivated", &ProceduralPlatformBoundaryComponent::isActivated)
                .def("setBoundaryWidth", &ProceduralPlatformBoundaryComponent::setBoundaryWidth)
                .def("getBoundaryWidth", &ProceduralPlatformBoundaryComponent::getBoundaryWidth)
                .def("setBoundaryHeight", &ProceduralPlatformBoundaryComponent::setBoundaryHeight)
                .def("getBoundaryHeight", &ProceduralPlatformBoundaryComponent::getBoundaryHeight)
                .def("setBoundaryDepth", &ProceduralPlatformBoundaryComponent::setBoundaryDepth)
                .def("getBoundaryDepth", &ProceduralPlatformBoundaryComponent::getBoundaryDepth)
                .def("setWallThickness", &ProceduralPlatformBoundaryComponent::setWallThickness)
                .def("getWallThickness", &ProceduralPlatformBoundaryComponent::getWallThickness)
                .def("setSurfaceDatablock", &ProceduralPlatformBoundaryComponent::setSurfaceDatablock)
                .def("getSurfaceDatablock", &ProceduralPlatformBoundaryComponent::getSurfaceDatablock)
                .def("setGroundDatablock", &ProceduralPlatformBoundaryComponent::setGroundDatablock)
                .def("getGroundDatablock", &ProceduralPlatformBoundaryComponent::getGroundDatablock)
                .def("removeCell", &ProceduralPlatformBoundaryComponent::removeCell)
                .def("restoreCell", &ProceduralPlatformBoundaryComponent::restoreCell)
                .def("clearAllCells", &ProceduralPlatformBoundaryComponent::clearAllCells)
                .def("getRemovedCellCount", &ProceduralPlatformBoundaryComponent::getRemovedCellCount)
                .def("setFloorBevelSize", &ProceduralPlatformBoundaryComponent::setFloorBevelSize)
                .def("getFloorBevelSize", &ProceduralPlatformBoundaryComponent::getFloorBevelSize)
                .def("setFloorDatablock", &ProceduralPlatformBoundaryComponent::setFloorDatablock)
                .def("getFloorDatablock", &ProceduralPlatformBoundaryComponent::getFloorDatablock)
                .def("setFloorCapDatablock", &ProceduralPlatformBoundaryComponent::setFloorCapDatablock)
                .def("getFloorCapDatablock", &ProceduralPlatformBoundaryComponent::getFloorCapDatablock)
                .def("setFloorCapHeight", &ProceduralPlatformBoundaryComponent::setFloorCapHeight)
                .def("getFloorCapHeight", &ProceduralPlatformBoundaryComponent::getFloorCapHeight)
                .def("setUseGrass", &ProceduralPlatformBoundaryComponent::setUseGrass)
                .def("getUseGrass", &ProceduralPlatformBoundaryComponent::getUseGrass)
                .def("setUseTrees", &ProceduralPlatformBoundaryComponent::setUseTrees)
                .def("getUseTrees", &ProceduralPlatformBoundaryComponent::getUseTrees)];

        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "class inherits GameObjectComponent", ProceduralPlatformBoundaryComponent::getStaticInfoText());

        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void setBoundaryWidth(float width)", "Sets the level length in meters. Regenerates the whole boundary.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "float getBoundaryWidth()", "Gets the level length in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void setBoundaryHeight(float height)", "Sets the level height in meters. Regenerates the whole boundary.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "float getBoundaryHeight()", "Gets the level height in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void setBoundaryDepth(float depth)", "Sets the level depth in meters. Regenerates the whole boundary.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "float getBoundaryDepth()", "Gets the level depth in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void setWallThickness(float thickness)", "Sets how solid floor, ceiling and walls are, in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "float getWallThickness()", "Gets the wall thickness in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void setSurfaceDatablock(String datablock)", "Sets the datablock for the faces pointing into the level.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "String getSurfaceDatablock()", "Gets the inner faces datablock.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void setGroundDatablock(String datablock)", "Sets the datablock for the outer shell and doorway cut faces.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "String getGroundDatablock()", "Gets the outer shell datablock.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void removeCell(int side, int index)",
            "Cuts a one-meter doorway cell. side: 0 = floor, 1 = ceiling, 2 = left wall, 3 = right wall. index counts in meters from the origin. "
            "Example: boundaryComp:removeCell(3, 5) -- opening in the right wall, 5 meters up");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void restoreCell(int side, int index)", "Closes a previously cut doorway cell again.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void clearAllCells()", "Closes every doorway, making the boundary solid again.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "unsigned int getRemovedCellCount()", "Gets how many cells are currently cut away.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void setFloorBevelSize(float bevelSize)",
            "Chamfers the floor's top front and back edges (and the edges at pits) by this many meters. 0 = no bevel. Regenerates the whole boundary.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "float getFloorBevelSize()", "Gets the floor bevel in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void setFloorDatablock(String datablock)",
            "Sets the datablock of the floor's walkable top, e.g. grass. Empty = surface datablock. Regenerates the whole boundary.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "String getFloorDatablock()", "Gets the floor datablock.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void setFloorCapDatablock(String datablock)",
            "Sets the datablock of the strip at the top of the floor's walls, e.g. a grass edge. Empty = no strip. Regenerates the whole boundary.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "String getFloorCapDatablock()", "Gets the floor cap datablock.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void setFloorCapHeight(float capHeight)", "Sets the height of the floor's cap strip in meters. Regenerates the whole boundary.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "float getFloorCapHeight()", "Gets the floor cap strip height in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void setUseGrass(bool useGrass)", "Sets whether swaying grass grows on the floor.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "bool getUseGrass()", "Gets whether grass grows on the floor.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "void setUseTrees(bool useTrees)", "Sets whether trees are placed on the floor.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralPlatformBoundaryComponent", "bool getUseTrees()", "Gets whether trees are placed on the floor.");

        gameObjectClass.def("getProceduralPlatformBoundaryComponentFromName", &getProceduralPlatformBoundaryComponentFromName);
        gameObjectClass.def("getProceduralPlatformBoundaryComponent", (ProceduralPlatformBoundaryComponent * (*)(GameObject*)) & getProceduralPlatformBoundaryComponent);
        gameObjectClass.def("getProceduralPlatformBoundaryComponent2", (ProceduralPlatformBoundaryComponent * (*)(GameObject*, unsigned int)) & getProceduralPlatformBoundaryComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralPlatformBoundaryComponent getProceduralPlatformBoundaryComponent()", "Gets the component. Use this if the game object has this component only once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralPlatformBoundaryComponent getProceduralPlatformBoundaryComponent2(unsigned int occurrenceIndex)",
            "Gets the component by the given occurrence index, since a game object may have this component several times.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralPlatformBoundaryComponent getProceduralPlatformBoundaryComponentFromName(String name)", "Gets the component by its custom name.");

        gameObjectControllerClass.def("castProceduralPlatformBoundaryComponent", &GameObjectController::cast<ProceduralPlatformBoundaryComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "ProceduralPlatformBoundaryComponent castProceduralPlatformBoundaryComponent(ProceduralPlatformBoundaryComponent other)",
            "Casts an incoming type from function for lua auto completion.");
    }

}; // namespace end
