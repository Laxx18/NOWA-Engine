/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#include "NOWAPrecompiled.h"
#include "ProceduralBlockComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsArtifactComponent.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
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

#include <map>

// =============================================================================
// ProceduralBlockComponent
//
// The simplest of the procedural mesh components - see the header for the full reasoning. Two
// points worth repeating here because they were both hard-won lessons from its two siblings:
//
//   - Every vertex carries a tangent from the start (ProceduralThornComponent's first draft did
//     not, and failed to apply a normal-mapped datablock at all).
//   - Face winding is derived from the intended outward normal via the same self-correcting
//     cross-product check ProceduralPlatformBoundaryComponent::addBoundaryQuad uses, rather than
//     worked out by hand per face (ProceduralThornComponent's cones needed several rounds of
//     fixing precisely because their winding was chosen manually).
// =============================================================================

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    ProceduralBlockComponent::ProceduralBlockComponent() :
        GameObjectComponent(),
        name("ProceduralBlockComponent"),
        activated(new Variant(ProceduralBlockComponent::AttrActivated(), true, this->attributes)),
        columns(new Variant(ProceduralBlockComponent::AttrColumns(), 5, this->attributes)),
        rows(new Variant(ProceduralBlockComponent::AttrRows(), 1, this->attributes)),
        depth(new Variant(ProceduralBlockComponent::AttrDepth(), 10.0f, this->attributes)),
        datablock(new Variant(ProceduralBlockComponent::AttrDatablock(), Ogre::String("rockClif_D"), this->attributes)),
        uvTiling(new Variant(ProceduralBlockComponent::AttrUVTiling(), Ogre::Vector2(1.0f, 1.0f), this->attributes)),
        useGradient(new Variant(ProceduralBlockComponent::AttrUseGradient(), false, this->attributes)),
        bevelSize(new Variant(ProceduralBlockComponent::AttrBevelSize(), 0.1f, this->attributes)),
        topDatablock(new Variant(ProceduralBlockComponent::AttrTopDatablock(), Ogre::String(""), this->attributes)),
        topCapHeight(new Variant(ProceduralBlockComponent::AttrTopCapHeight(), 0.3f, this->attributes)),
        capDatablock(new Variant(ProceduralBlockComponent::AttrCapDatablock(), Ogre::String(""), this->attributes)),
        bevelLeft(new Variant(ProceduralBlockComponent::AttrBevelLeft(), true, this->attributes)),
        bevelRight(new Variant(ProceduralBlockComponent::AttrBevelRight(), true, this->attributes)),
        useGrass(new Variant(ProceduralBlockComponent::AttrUseGrass(), false, this->attributes)),
        grassMaterialName(new Variant(ProceduralBlockComponent::AttrGrassMaterialName(), Ogre::String("SwayingGrass16Material"), this->attributes)),
        grassDensity(new Variant(ProceduralBlockComponent::AttrGrassDensity(), 20.0f, this->attributes)),
        grassBladeWidth(new Variant(ProceduralBlockComponent::AttrGrassBladeWidth(), 0.15f, this->attributes)),
        grassBladeHeight(new Variant(ProceduralBlockComponent::AttrGrassBladeHeight(), 0.5f, this->attributes)),
        useTrees(new Variant(ProceduralBlockComponent::AttrUseTrees(), false, this->attributes)),
        treeMeshName(new Variant(ProceduralBlockComponent::AttrTreeMeshName(), Ogre::String("treeAOG-17birTall.mesh"), this->attributes)),
        treeSpacing(new Variant(ProceduralBlockComponent::AttrTreeSpacing(), 8.0f, this->attributes)),
        treeZStart(new Variant(ProceduralBlockComponent::AttrTreeZStart(), 0.5f, this->attributes)),
        treeScale(new Variant(ProceduralBlockComponent::AttrTreeScale(), 1.0f, this->attributes)),
        treeBranchClusterCount(new Variant(ProceduralBlockComponent::AttrTreeBranchClusterCount(), 8, this->attributes)),
        seeThrough(new Variant(ProceduralBlockComponent::AttrSeeThrough(), false, this->attributes)),
        seeThroughTransparency(new Variant(ProceduralBlockComponent::AttrSeeThroughTransparency(), 0.8f, this->attributes)),
        seeThroughCategories(new Variant(ProceduralBlockComponent::AttrSeeThroughCategories(), Ogre::String("Player"), this->attributes)),
        seeThroughFadeTime(new Variant(ProceduralBlockComponent::AttrSeeThroughFadeTime(), 0.25f, this->attributes)),
        blockItem(nullptr),
        isCloning(false),
        physicsArtifactComponent(nullptr),
        seeThroughCategoryId(0),
        seeThroughAmount(0.0f),
        seeThroughClonesApplied(false),
        seeThroughWarmupFrames(0),
        seeThroughWarmupAabbChanged(false)
    {
        this->activated->setDescription("Activates the block. When deactivated the mesh is removed.");

        this->columns->setDescription("Length of the block in whole meters, along the direction of travel. 1 column = 1 meter, "
                                      "so several blocks placed side by side line up on exact meter boundaries.");
        this->columns->setConstraints(1, 10000);

        this->rows->setDescription("Height of the block in whole meters. 1 row = 1 meter.");
        this->rows->setConstraints(1, 10000);

        this->depth->setDescription("Depth of the block in meters - a plain value, not row/column based. The block spans "
                                    "-Depth/2 .. +Depth/2 in local Z.");
        this->depth->setConstraints(0.05f, 1000.0f);

        this->datablock->setDescription("The datablock of the block's body. Used for the whole block while 'Top Datablock' is empty.");

        this->uvTiling->setDescription("Texture tiling, in meters per texture repeat.");

        this->useGradient->setDescription("If true, builds the block as a sloped ramp instead of a straight box. The slope is not a "
                                          "separate setting - it is exactly Height / Length (Rows / Columns), rising from the ground "
                                          "at x = 0 to the full Height at x = Length. Takes priority over the bevel.");

        this->bevelSize->setDescription("Chamfers the top edges by this many meters along both axes each chamfer touches: front "
                                        "and back always, the left and right ends depending on 'Bevel Left' / 'Bevel Right'. On a ramp "
                                        "the slope's front and back edges are chamfered. 0 = no bevel at all. Clamped at build time to "
                                        "45% of the block's smallest dimension.");
        this->bevelSize->setConstraints(0.0f, 100.0f);

        this->topDatablock->setDescription("Optional datablock for the top surface, the top chamfers and the 'Top Cap Height' strip at "
                                           "the top of every wall, e.g. grass on top of rock. Empty = 'Datablock' for the whole block.");

        this->topCapHeight->setDescription("Height in meters of the strip at the top of every wall that uses 'Cap Datablock' (or 'Top "
                                           "Datablock'). Cap and body then share one mapping measured down from the top edge, so a cap "
                                           "texture that is the body texture with grass painted over its upper rows runs on seamlessly. "
                                           "0 = only the top surface and chamfers. Ignored while 'Top Datablock' and 'Cap Datablock' are empty.");
        this->topCapHeight->setConstraints(0.0f, 100.0f);

        this->capDatablock->setDescription("Optional datablock for the 'Top Cap Height' strip only, e.g. a grass edge texture while 'Top Datablock' "
                                           "holds a seamless grass texture. Empty = 'Top Datablock' for the strip.");

        this->bevelLeft->setDescription("If true, the block's left end (local x = 0) is chamfered too. Switch it off where the block joins "
                                        "another block seamlessly.");

        this->bevelRight->setDescription("If true, the block's right end (local x = Length) is chamfered too. Switch it off where the block "
                                         "joins another block seamlessly.");

        this->useGrass->setDescription("If true, scatters swaying cross-quad grass blades over the walkable top (on a ramp: the slope). "
                                       "Blades use the Wind HLMS datablock below and sway when a WindComponent exists in the scene. "
                                       "Blades are regenerated from the block, never saved.");
        this->grassMaterialName->setDescription("Wind HLMS datablock name for grass blades (must be registered as HLMS_USER0). "
                                                "Falls back to a PBS datablock of the same name if the Wind HLMS does not have it.");
        this->grassDensity->setDescription("Grass blades per square meter of walkable top.");
        this->grassDensity->setConstraints(0.1f, 200.0f);
        this->grassBladeWidth->setDescription("Half-width of one grass blade in meters. Wider = lush, narrower = fine grass.");
        this->grassBladeWidth->setConstraints(0.01f, 2.0f);
        this->grassBladeHeight->setDescription("Height of one grass blade in meters, measured along the surface normal.");
        this->grassBladeHeight->setConstraints(0.05f, 5.0f);
        this->useTrees->setDescription("If true, places instances of the tree mesh below along the block, standing upright in world "
                                       "space. Leaves sway when a WindComponent exists and a matching Swaying datablock is authored.");
        this->treeMeshName->setDescription("Mesh file used for the trees, e.g. 'Tree.mesh'. Any authored mesh works; submeshes whose "
                                           "datablock name contains leaf/leaves/twig are treated as foliage and made to sway, while "
                                           "bark/trunk/branch/wood submeshes stay rigid.");
        this->treeSpacing->setDescription("Distance in meters along the block between two trees. Larger = fewer trees.");
        this->treeSpacing->setConstraints(0.5f, 200.0f);
        this->treeZStart->setDescription("Trees are only placed BEHIND this line, away from the camera. The value is the distance from "
                                         "the middle of the block towards the back: 0 fills the whole back half, larger values push "
                                         "the trees further back and leave more of the running lane clear. At Depth / 2 no trees are placed.");
        this->treeZStart->setConstraints(0.0f, 50.0f);
        this->treeScale->setDescription("Uniform scale applied to each tree instance.");
        this->treeScale->setConstraints(0.01f, 20.0f);
        this->treeBranchClusterCount->setDescription("Number of pseudo-branches the leaf vertices are clustered into. Each cluster sways "
                                                     "with its own phase offset, so the canopy does not move as one rigid block.");
        this->treeBranchClusterCount->setConstraints(1, 64);

        this->seeThrough->setDescription("If true, the whole block gets transparent while a game object of 'See Through Categories' (e.g. the player) "
                                         "is inside it, and opaque again when it left. For secret passages: the player walks into the block and stays "
                                         "visible. Only X and Y of the block count (the camera looks along -Z), so a player behind the block counts too.");
        this->seeThroughTransparency->setDescription("How transparent the block gets: 0.8 = 80 percent transparent, 1 = invisible.");
        this->seeThroughTransparency->setConstraints(0.0f, 1.0f);
        this->seeThroughCategories->setDescription("Categories of the game objects, which make the block transparent, e.g. 'Player' or 'Player+Enemy'.");
        this->seeThroughFadeTime->setDescription("Seconds for fading in and out. 0 = at once.");
        this->seeThroughFadeTime->setConstraints(0.0f, 10.0f);

        this->blockMeshName = "";
    }

    ProceduralBlockComponent::~ProceduralBlockComponent()
    {
    }

    const Ogre::String& ProceduralBlockComponent::getName() const
    {
        return this->name;
    }

    void ProceduralBlockComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<ProceduralBlockComponent>(ProceduralBlockComponent::getStaticClassId(), ProceduralBlockComponent::getStaticClassName());
    }

    void ProceduralBlockComponent::shutdown()
    {
    }

    void ProceduralBlockComponent::uninstall()
    {
    }

    void ProceduralBlockComponent::initialise()
    {
    }

    void ProceduralBlockComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool ProceduralBlockComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrColumns())
        {
            this->columns->setValue(Ogre::Math::Clamp(XMLConverter::getAttribInt(propertyElement, "data", 5), 1, 10000));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrRows())
        {
            this->rows->setValue(Ogre::Math::Clamp(XMLConverter::getAttribInt(propertyElement, "data", 1), 1, 10000));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrDepth())
        {
            this->depth->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 2.0f), 0.05f, 1000.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrDatablock())
        {
            this->datablock->setValue(XMLConverter::getAttrib(propertyElement, "data", "rockClif_D"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrUVTiling())
        {
            this->uvTiling->setValue(XMLConverter::getAttribVector2(propertyElement, "data", Ogre::Vector2(1.0f, 1.0f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrUseGradient())
        {
            this->useGradient->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Older scenes still carry 'Use Bevel'. The bevel is now driven by 'Bevel Size' alone, so
        // the stored flag is skipped and every block gets its bevel without touching the scenes.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrUseBevel())
        {
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrBevelSize())
        {
            this->bevelSize->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.1f), 0.0f, 100.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrTopDatablock())
        {
            this->topDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrTopCapHeight())
        {
            this->topCapHeight->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.3f), 0.0f, 100.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrCapDatablock())
        {
            this->capDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrBevelLeft())
        {
            this->bevelLeft->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrBevelRight())
        {
            this->bevelRight->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrUseGrass())
        {
            this->useGrass->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrGrassMaterialName())
        {
            this->grassMaterialName->setValue(XMLConverter::getAttrib(propertyElement, "data", "SwayingGrass16Material"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrGrassDensity())
        {
            this->grassDensity->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 20.0f), 0.1f, 200.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrGrassBladeWidth())
        {
            this->grassBladeWidth->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.15f), 0.01f, 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrGrassBladeHeight())
        {
            this->grassBladeHeight->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.5f), 0.05f, 5.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrUseTrees())
        {
            this->useTrees->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrTreeMeshName())
        {
            this->treeMeshName->setValue(XMLConverter::getAttrib(propertyElement, "data", "treeAOG-17birTall.mesh"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrTreeSpacing())
        {
            this->treeSpacing->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 8.0f), 0.5f, 200.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrTreeZStart())
        {
            this->treeZStart->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.5f), 0.0f, 50.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrTreeScale())
        {
            this->treeScale->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.0f), 0.01f, 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrTreeBranchClusterCount())
        {
            this->treeBranchClusterCount->setValue(Ogre::Math::Clamp(XMLConverter::getAttribInt(propertyElement, "data", 8), 1, 64));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrSeeThrough())
        {
            this->seeThrough->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrSeeThroughTransparency())
        {
            this->seeThroughTransparency->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.8f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrSeeThroughCategories())
        {
            this->seeThroughCategories->setValue(XMLConverter::getAttrib(propertyElement, "data", "Player"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ProceduralBlockComponent::AttrSeeThroughFadeTime())
        {
            this->seeThroughFadeTime->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.25f), 0.0f, 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr ProceduralBlockComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        ProceduralBlockCompPtr clonedCompPtr(boost::make_shared<ProceduralBlockComponent>());

        clonedCompPtr->isCloning = true;

        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setColumns(this->columns->getInt());
        clonedCompPtr->setRows(this->rows->getInt());
        clonedCompPtr->setDepth(this->depth->getReal());
        clonedCompPtr->setDatablock(this->datablock->getString());
        clonedCompPtr->setUVTiling(this->uvTiling->getVector2());
        clonedCompPtr->setUseGradient(this->useGradient->getBool());
        clonedCompPtr->setBevelSize(this->bevelSize->getReal());
        clonedCompPtr->setTopDatablock(this->topDatablock->getString());
        clonedCompPtr->setTopCapHeight(this->topCapHeight->getReal());
        clonedCompPtr->setCapDatablock(this->capDatablock->getString());
        clonedCompPtr->setBevelLeft(this->bevelLeft->getBool());
        clonedCompPtr->setBevelRight(this->bevelRight->getBool());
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
        clonedCompPtr->setSeeThrough(this->seeThrough->getBool());
        clonedCompPtr->setSeeThroughTransparency(this->seeThroughTransparency->getReal());
        clonedCompPtr->setSeeThroughCategories(this->seeThroughCategories->getString());
        clonedCompPtr->setSeeThroughFadeTime(this->seeThroughFadeTime->getReal());
        clonedCompPtr->setActivated(this->activated->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        clonedCompPtr->isCloning = false;

        return clonedCompPtr;
    }

    bool ProceduralBlockComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralBlockComponent] Init block component for game object: " + this->gameObjectPtr->getName());

        this->blockMeshName = "ProceduralBlockMesh_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());

        // Attention: formerly the category was always forced to "Platform". A block with an own category (e.g. a moving slider with
        // category "Slider" for the Carrier material) lost it on every load. Only a block that still has the default category becomes a platform.
        if ("Default" == this->gameObjectPtr->getCategory())
        {
            this->gameObjectPtr->changeCategory("Platform");
        }

        assert(GraphicsModule::getInstance()->isRenderThread() && "postInit() must be called from the main/logic thread! Use queueEvent() from other threads.");

        // A cloned GameObject can still carry the source block Item on its scene node.
        // The cloned component does not own that stale pointer, so destroyBlockMesh()
        // cannot remove it. Clear every inherited Item before rebuilding; otherwise
        // the old and resized blocks remain renderable and selectable together.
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
            }
        }
        this->gameObjectPtr->nullMovableObject();

        if (true == this->activated->getBool())
        {
            this->rebuildMesh();
        }

        return true;
    }

    void ProceduralBlockComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralBlockComponent] Remove block component for game object: " + this->gameObjectPtr->getName());

        // Grass and trees first: their nodes are CHILDREN of the GameObject's own scene node.
        {
            GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->destroyGrassItems();
                this->destroyTreeItems();
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralBlockComponent::onRemoveComponent::destroyGrassAndTrees");
        }
        this->surfaceFrames.clear();

        this->destroyBlockMesh();
    }

    bool ProceduralBlockComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->seeThroughCategoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->seeThroughCategories->getString());
        this->seeThroughAmount = 0.0f;
        this->seeThroughWarmupFrames = 0;

        // Hang when walking into a secret passage (Level34): the first fade created the clones and the PBS shaders for the transparent,
        // depth write free variant, in the middle of the game. Now this happens here: the block is drawn faded for some frames, almost
        // opaque (alpha 0.999), then back. The clones stay until disconnect, so later fades cost nothing.
        if (true == this->seeThrough->getBool() && nullptr != this->blockItem)
        {
            this->seeThroughWarmupFrames = 4;
            const Ogre::Real transparency = this->seeThroughTransparency->getReal();
            GraphicsModule::RenderCommand renderCommand = [this, transparency]()
            {
                if (nullptr == this->blockItem)
                {
                    return;
                }
                if (false == this->seeThroughWarmupAabbChanged)
                {
                    this->seeThroughWarmupOriginalAabb = this->blockItem->getLocalAabb();
                    this->seeThroughWarmupAabbChanged = true;
                }
                // Never culled while warming up, also when the block is far off screen: the shaders get compiled anyway.
                this->blockItem->setLocalAabb(Ogre::Aabb(this->seeThroughWarmupOriginalAabb.mCenter, Ogre::Vector3(100000.0f)));
                this->applySeeThroughInternal(0.001f / std::max(transparency, 0.001f), transparency);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ProceduralBlockComponent::connect::seeThroughWarmup");
        }

        return true;
    }

    bool ProceduralBlockComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        // Back to the original datablocks at once, the editor shows the block opaque. The clones are destroyed here (they are kept while the game runs).
        this->seeThroughAmount = 0.0f;
        this->seeThroughWarmupFrames = 0;
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->endSeeThroughWarmupInternal();
            this->restoreSeeThroughInternal(true);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralBlockComponent::disconnect::restoreSeeThrough");

        return true;
    }

    void ProceduralBlockComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // The geometry itself is static, every change is property-driven. Only 'See Through' runs per frame.
        if (false == notSimulating && this->seeThroughWarmupFrames > 0)
        {
            // Shader warm up after connect, see connect. Then opaque again, unless the player is inside already (the next frame fades in).
            --this->seeThroughWarmupFrames;
            if (0 == this->seeThroughWarmupFrames)
            {
                GraphicsModule::RenderCommand renderCommand = [this]()
                {
                    this->endSeeThroughWarmupInternal();
                    this->restoreSeeThroughInternal(false);
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ProceduralBlockComponent::seeThroughWarmupEnd");
                this->seeThroughAmount = 0.0f;
            }
            return;
        }

        if (true == notSimulating || false == this->seeThrough->getBool())
        {
            if (this->seeThroughAmount > 0.0f)
            {
                this->seeThroughAmount = 0.0f;
                this->applySeeThroughAmount(0.0f);
            }
            return;
        }

        const bool inside = this->isSeeThroughTargetInside();
        const Ogre::Real fadeTime = this->seeThroughFadeTime->getReal();

        Ogre::Real amount = this->seeThroughAmount;
        if (fadeTime <= 0.0f)
        {
            amount = true == inside ? 1.0f : 0.0f;
        }
        else
        {
            amount = Ogre::Math::Clamp(amount + (true == inside ? dt : -dt) / fadeTime, 0.0f, 1.0f);
        }

        if (amount != this->seeThroughAmount)
        {
            this->seeThroughAmount = amount;
            this->applySeeThroughAmount(amount);
        }
    }

    void ProceduralBlockComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (ProceduralBlockComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (ProceduralBlockComponent::AttrColumns() == attribute->getName())
        {
            this->setColumns(attribute->getInt());
        }
        else if (ProceduralBlockComponent::AttrRows() == attribute->getName())
        {
            this->setRows(attribute->getInt());
        }
        else if (ProceduralBlockComponent::AttrDepth() == attribute->getName())
        {
            this->setDepth(attribute->getReal());
        }
        else if (ProceduralBlockComponent::AttrDatablock() == attribute->getName())
        {
            this->setDatablock(attribute->getString());
        }
        else if (ProceduralBlockComponent::AttrUVTiling() == attribute->getName())
        {
            this->setUVTiling(attribute->getVector2());
        }
        else if (ProceduralBlockComponent::AttrUseGradient() == attribute->getName())
        {
            this->setUseGradient(attribute->getBool());
        }
        else if (ProceduralBlockComponent::AttrBevelSize() == attribute->getName())
        {
            this->setBevelSize(attribute->getReal());
        }
        else if (ProceduralBlockComponent::AttrTopDatablock() == attribute->getName())
        {
            this->setTopDatablock(attribute->getString());
        }
        else if (ProceduralBlockComponent::AttrTopCapHeight() == attribute->getName())
        {
            this->setTopCapHeight(attribute->getReal());
        }
        else if (ProceduralBlockComponent::AttrCapDatablock() == attribute->getName())
        {
            this->setCapDatablock(attribute->getString());
        }
        else if (ProceduralBlockComponent::AttrBevelLeft() == attribute->getName())
        {
            this->setBevelLeft(attribute->getBool());
        }
        else if (ProceduralBlockComponent::AttrBevelRight() == attribute->getName())
        {
            this->setBevelRight(attribute->getBool());
        }
        else if (ProceduralBlockComponent::AttrUseGrass() == attribute->getName())
        {
            this->setUseGrass(attribute->getBool());
        }
        else if (ProceduralBlockComponent::AttrGrassMaterialName() == attribute->getName())
        {
            this->setGrassMaterialName(attribute->getString());
        }
        else if (ProceduralBlockComponent::AttrGrassDensity() == attribute->getName())
        {
            this->setGrassDensity(attribute->getReal());
        }
        else if (ProceduralBlockComponent::AttrGrassBladeWidth() == attribute->getName())
        {
            this->setGrassBladeWidth(attribute->getReal());
        }
        else if (ProceduralBlockComponent::AttrGrassBladeHeight() == attribute->getName())
        {
            this->setGrassBladeHeight(attribute->getReal());
        }
        else if (ProceduralBlockComponent::AttrUseTrees() == attribute->getName())
        {
            this->setUseTrees(attribute->getBool());
        }
        else if (ProceduralBlockComponent::AttrTreeMeshName() == attribute->getName())
        {
            this->setTreeMeshName(attribute->getString());
        }
        else if (ProceduralBlockComponent::AttrTreeSpacing() == attribute->getName())
        {
            this->setTreeSpacing(attribute->getReal());
        }
        else if (ProceduralBlockComponent::AttrTreeZStart() == attribute->getName())
        {
            this->setTreeZStart(attribute->getReal());
        }
        else if (ProceduralBlockComponent::AttrTreeScale() == attribute->getName())
        {
            this->setTreeScale(attribute->getReal());
        }
        else if (ProceduralBlockComponent::AttrTreeBranchClusterCount() == attribute->getName())
        {
            this->setTreeBranchClusterCount(attribute->getInt());
        }
        else if (ProceduralBlockComponent::AttrSeeThrough() == attribute->getName())
        {
            this->setSeeThrough(attribute->getBool());
        }
        else if (ProceduralBlockComponent::AttrSeeThroughTransparency() == attribute->getName())
        {
            this->setSeeThroughTransparency(attribute->getReal());
        }
        else if (ProceduralBlockComponent::AttrSeeThroughCategories() == attribute->getName())
        {
            this->setSeeThroughCategories(attribute->getString());
        }
        else if (ProceduralBlockComponent::AttrSeeThroughFadeTime() == attribute->getName())
        {
            this->setSeeThroughFadeTime(attribute->getReal());
        }
    }

    void ProceduralBlockComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int, 6 = real, 7 = string, 8 = vector2, 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrActivated().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrColumns().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->columns->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrRows().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->rows->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrDepth().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->depth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrDatablock().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->datablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrUVTiling().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->uvTiling->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrUseGradient().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useGradient->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrBevelSize().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->bevelSize->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrTopDatablock().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->topDatablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrTopCapHeight().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->topCapHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrCapDatablock().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->capDatablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrBevelLeft().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->bevelLeft->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrBevelRight().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->bevelRight->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrUseGrass().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useGrass->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrGrassMaterialName().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->grassMaterialName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrGrassDensity().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->grassDensity->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrGrassBladeWidth().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->grassBladeWidth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrGrassBladeHeight().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->grassBladeHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrUseTrees().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useTrees->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrTreeMeshName().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeMeshName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrTreeSpacing().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeSpacing->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrTreeZStart().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeZStart->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrTreeScale().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeScale->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrTreeBranchClusterCount().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->treeBranchClusterCount->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrSeeThrough().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->seeThrough->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrSeeThroughTransparency().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->seeThroughTransparency->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrSeeThroughCategories().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->seeThroughCategories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(ProceduralBlockComponent::AttrSeeThroughFadeTime().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->seeThroughFadeTime->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    // =========================================================================================
    // Mesh generation
    // =========================================================================================

    int ProceduralBlockComponent::resolvePart(BlockPart blockPart) const
    {
        // A part only gets its own submesh while its datablock is set. The cap falls back to the
        // top, the top falls back to the body, so a block without extra datablocks is still a
        // single submesh.
        const bool hasTop = false == this->topDatablock->getString().empty();
        const bool hasCap = false == this->capDatablock->getString().empty();

        if (BlockPart::CAP == blockPart)
        {
            if (true == hasCap)
            {
                return 2;
            }
            return (true == hasTop) ? 1 : 0;
        }
        if (BlockPart::TOP == blockPart)
        {
            return (true == hasTop) ? 1 : 0;
        }
        return 0;
    }

    void ProceduralBlockComponent::addBlockFace(BlockPart blockPart, const Ogre::Vector3* positions, const Ogre::Vector2* uvs, int count, const Ogre::Vector3& normal)
    {
        MeshPart& part = this->meshParts[this->resolvePart(blockPart)];

        // Winding is derived from the normal rather than worked out by hand per face - the same
        // self-correcting approach as ProceduralPlatformBoundaryComponent::addBoundaryQuad.
        const Ogre::Vector3 edge1 = positions[1] - positions[0];
        const Ogre::Vector3 edge2 = positions[2] - positions[0];
        const bool flip = edge1.crossProduct(edge2).dotProduct(normal) < 0.0f;

        // Tangent along increasing U, taken from the UV derivatives of the first triangle, so a
        // normal map lines up on chamfers and trapezoids too, not only on axis-aligned faces.
        const Ogre::Vector2 deltaUv1 = uvs[1] - uvs[0];
        const Ogre::Vector2 deltaUv2 = uvs[2] - uvs[0];
        const Ogre::Real determinant = deltaUv1.x * deltaUv2.y - deltaUv2.x * deltaUv1.y;

        Ogre::Vector3 tangent = edge1;
        Ogre::Vector3 bitangent = normal.crossProduct(edge1);
        if (std::abs(determinant) > 0.000001f)
        {
            tangent = (edge1 * deltaUv2.y - edge2 * deltaUv1.y) / determinant;
            bitangent = (edge2 * deltaUv1.x - edge1 * deltaUv2.x) / determinant;
        }
        tangent = tangent - normal * normal.dotProduct(tangent);
        if (tangent.squaredLength() < 0.000001f)
        {
            tangent = normal.perpendicular();
        }
        tangent.normalise();
        const float handedness = normal.crossProduct(tangent).dotProduct(bitangent) < 0.0f ? -1.0f : 1.0f;

        for (int i = 0; i < count; ++i)
        {
            part.vertices.push_back(positions[i].x);
            part.vertices.push_back(positions[i].y);
            part.vertices.push_back(positions[i].z);
            part.vertices.push_back(normal.x);
            part.vertices.push_back(normal.y);
            part.vertices.push_back(normal.z);
            part.vertices.push_back(tangent.x);
            part.vertices.push_back(tangent.y);
            part.vertices.push_back(tangent.z);
            part.vertices.push_back(handedness);
            part.vertices.push_back(static_cast<float>(uvs[i].x));
            part.vertices.push_back(static_cast<float>(uvs[i].y));
        }

        const Ogre::uint32 base = part.currentVertexIndex;
        if (false == flip)
        {
            part.indices.push_back(base + 0);
            part.indices.push_back(base + 1);
            part.indices.push_back(base + 2);
            if (4 == count)
            {
                part.indices.push_back(base + 0);
                part.indices.push_back(base + 2);
                part.indices.push_back(base + 3);
            }
        }
        else
        {
            part.indices.push_back(base + 0);
            part.indices.push_back(base + 2);
            part.indices.push_back(base + 1);
            if (4 == count)
            {
                part.indices.push_back(base + 0);
                part.indices.push_back(base + 3);
                part.indices.push_back(base + 2);
            }
        }

        part.currentVertexIndex += static_cast<Ogre::uint32>(count);
    }

    void ProceduralBlockComponent::addBlockPolygon(BlockPart blockPart, const std::vector<Ogre::Vector3>& positions, const std::vector<Ogre::Vector2>& uvs, const Ogre::Vector3& normal)
    {
        // Drops repeated corners first - a profile point coincides with its neighbour whenever a
        // bevel is off - then fans the remaining convex polygon from its first corner.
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

        if (4 == points.size())
        {
            this->addBlockFace(blockPart, points.data(), pointUvs.data(), 4, normal);
            return;
        }

        for (size_t i = 1; i + 1 < points.size(); ++i)
        {
            const Ogre::Vector3 triangle[3] = {points[0], points[i], points[i + 1]};
            const Ogre::Vector2 triangleUvs[3] = {pointUvs[0], pointUvs[i], pointUvs[i + 1]};
            this->addBlockFace(blockPart, triangle, triangleUvs, 3, normal);
        }
    }

    void ProceduralBlockComponent::addBlockBeveledBox(Ogre::Real length, Ogre::Real height, Ogre::Real halfDepth, Ogre::Real bevel, Ogre::Real capHeight)
    {
        const Ogre::Vector2 tiling = this->uvTiling->getVector2();

        // Front and back edges (along X, the ones facing the camera) are always chamfered by
        // 'bevel'. The left and right ends can be switched off, so blocks placed end to end join
        // seamlessly: the front chamfers then simply continue into each other.
        const Ogre::Real bevelFront = bevel;
        const Ogre::Real bevelBack = bevel;
        const Ogre::Real bevelLeftEnd = (true == this->bevelLeft->getBool()) ? bevel : 0.0f;
        const Ogre::Real bevelRightEnd = (true == this->bevelRight->getBool()) ? bevel : 0.0f;

        // Corners counter-clockwise seen from above: front-left, front-right, back-right, back-left.
        // Each corner's wall height is where its chamfers start - lowered as soon as one of the
        // two edges meeting there is chamfered.
        const Ogre::Vector2 corners[4] = {Ogre::Vector2(0.0f, -halfDepth), Ogre::Vector2(length, -halfDepth), Ogre::Vector2(length, halfDepth), Ogre::Vector2(0.0f, halfDepth)};
        const Ogre::Real cornerHeights[4] = {height - std::max(bevelFront, bevelLeftEnd), height - std::max(bevelFront, bevelRightEnd), height - std::max(bevelBack, bevelRightEnd), height - std::max(bevelBack, bevelLeftEnd)};

        // Inset top rectangle, same corner order.
        const Ogre::Vector3 topCorners[4] = {Ogre::Vector3(bevelLeftEnd, height, -halfDepth + bevelFront), Ogre::Vector3(length - bevelRightEnd, height, -halfDepth + bevelFront), Ogre::Vector3(length - bevelRightEnd, height, halfDepth - bevelBack),
            Ogre::Vector3(bevelLeftEnd, height, halfDepth - bevelBack)};

        // The cap strip only exists with a top or cap datablock - splitting a wall that keeps the
        // body datablock would just add a visible UV seam. It is cut out of the walls (not laid
        // over them), so wall, cap and chamfer share their edges exactly and leave no crack.
        const bool hasCap = 0 != this->resolvePart(BlockPart::CAP);
        const Ogre::Real lowestCorner = std::min(std::min(cornerHeights[0], cornerHeights[1]), std::min(cornerHeights[2], cornerHeights[3]));
        Ogre::Real capBottom = lowestCorner;
        if (true == hasCap)
        {
            capBottom = std::max(0.0f, lowestCorner - capHeight);
        }

        // Bottom (-Y)
        {
            const Ogre::Vector3 p[4] = {Ogre::Vector3(0.0f, 0.0f, -halfDepth), Ogre::Vector3(length, 0.0f, -halfDepth), Ogre::Vector3(length, 0.0f, halfDepth), Ogre::Vector3(0.0f, 0.0f, halfDepth)};
            const Ogre::Vector2 uv[4] = {Ogre::Vector2(0.0f, 0.0f), Ogre::Vector2(length * tiling.x, 0.0f), Ogre::Vector2(length * tiling.x, 2.0f * halfDepth * tiling.y), Ogre::Vector2(0.0f, 2.0f * halfDepth * tiling.y)};
            this->addBlockFace(BlockPart::BODY, p, uv, 4, Ogre::Vector3(0.0f, -1.0f, 0.0f));
        }

        // Walls, each running from corner i to corner i + 1: front, right, back, left. A wall
        // whose own edge is chamfered ends flat at its corner heights; a wall whose edge is not
        // chamfered reaches the full height and only slopes down into the chamfers of its
        // neighbours at both ends.
        struct Wall
        {
            int from;
            int to;
            Ogre::Real ownBevel;
            Ogre::Real startBevel;
            Ogre::Real endBevel;
            Ogre::Vector3 normal;
        };

        const Wall walls[4] = {{0, 1, bevelFront, bevelLeftEnd, bevelRightEnd, Ogre::Vector3(0.0f, 0.0f, -1.0f)}, {1, 2, bevelRightEnd, bevelFront, bevelBack, Ogre::Vector3(1.0f, 0.0f, 0.0f)},
            {2, 3, bevelBack, bevelRightEnd, bevelLeftEnd, Ogre::Vector3(0.0f, 0.0f, 1.0f)}, {3, 0, bevelLeftEnd, bevelBack, bevelFront, Ogre::Vector3(-1.0f, 0.0f, 0.0f)}};

        for (const Wall& wall : walls)
        {
            const Ogre::Vector2 start = corners[wall.from];
            const Ogre::Vector2 end = corners[wall.to];
            const Ogre::Real span = start.distance(end);
            const Ogre::Vector2 direction = (end - start) / span;

            // Top profile in (s along the wall, y), from the end corner back to the start corner.
            std::vector<Ogre::Vector2> topProfile;
            topProfile.push_back(Ogre::Vector2(span, cornerHeights[wall.to]));
            if (wall.ownBevel <= 0.0f)
            {
                if (wall.endBevel > 0.0f)
                {
                    topProfile.push_back(Ogre::Vector2(span - wall.endBevel, height));
                }
                if (wall.startBevel > 0.0f)
                {
                    topProfile.push_back(Ogre::Vector2(wall.startBevel, height));
                }
            }
            topProfile.push_back(Ogre::Vector2(0.0f, cornerHeights[wall.from]));

            auto toWorld = [&](Ogre::Real s, Ogre::Real y)
            {
                return Ogre::Vector3(start.x + direction.x * s, y, start.y + direction.y * s);
            };

            // U is taken from the world axis along the wall, NOT from the distance walked along it:
            // front and back run along X from x = 0, left and right along Z from z = -Depth/2 -
            // exactly the mapping of the former plain box, of ProceduralPlatformBoundaryComponent
            // and of every block before this one, so the texture still continues seamlessly into
            // them. Walking the back and left walls backwards would mirror it.
            const bool alongX = std::abs(wall.normal.z) > 0.5f;
            auto wallU = [&](Ogre::Real s)
            {
                const Ogre::Vector3 position = toWorld(s, 0.0f);
                return ((true == alongX) ? position.x : position.z + halfDepth) * tiling.x;
            };

            // V in meters. Without a cap it follows the height from the ground up, as before, so the
            // texture still continues into ProceduralPlatformBoundaryComponent and older blocks.
            // With a cap, body and cap share one mapping measured DOWN from the top of the walls
            // (v = 0 at the top edge, image top = up): the cap texture is then the body texture
            // with grass painted over its upper rows, and the stones run on from the cap into the
            // body without a seam, whatever the block's height.
            auto wallV = [&](Ogre::Real y)
            {
                return ((true == hasCap) ? lowestCorner - y : y) * tiling.y;
            };

            // Body: from the ground up to the cap strip, or up to the top profile without one.
            std::vector<Ogre::Vector3> bodyPositions = {toWorld(0.0f, 0.0f), toWorld(span, 0.0f)};
            std::vector<Ogre::Vector2> bodyUvs = {Ogre::Vector2(wallU(0.0f), wallV(0.0f)), Ogre::Vector2(wallU(span), wallV(0.0f))};
            if (true == hasCap)
            {
                bodyPositions.push_back(toWorld(span, capBottom));
                bodyUvs.push_back(Ogre::Vector2(wallU(span), wallV(capBottom)));
                bodyPositions.push_back(toWorld(0.0f, capBottom));
                bodyUvs.push_back(Ogre::Vector2(wallU(0.0f), wallV(capBottom)));
            }
            else
            {
                for (const Ogre::Vector2& point : topProfile)
                {
                    bodyPositions.push_back(toWorld(point.x, point.y));
                    bodyUvs.push_back(Ogre::Vector2(wallU(point.x), wallV(point.y)));
                }
            }
            this->addBlockPolygon(BlockPart::BODY, bodyPositions, bodyUvs, wall.normal);

            // Cap: from capBottom up to the top profile, with the body's mapping.
            if (true == hasCap)
            {
                std::vector<Ogre::Vector3> capPositions = {toWorld(0.0f, capBottom), toWorld(span, capBottom)};
                std::vector<Ogre::Vector2> capUvs = {Ogre::Vector2(wallU(0.0f), wallV(capBottom)), Ogre::Vector2(wallU(span), wallV(capBottom))};
                for (const Ogre::Vector2& point : topProfile)
                {
                    capPositions.push_back(toWorld(point.x, point.y));
                    capUvs.push_back(Ogre::Vector2(wallU(point.x), wallV(point.y)));
                }
                this->addBlockPolygon(BlockPart::CAP, capPositions, capUvs, wall.normal);
            }
        }

        // Top surface and chamfers share a top-down projection (U along X, V along Z), so the
        // texture runs on seamlessly from the top over each chamfer.
        auto topUv = [&](const Ogre::Vector3& position)
        {
            return Ogre::Vector2(position.x * tiling.x, (position.z + halfDepth) * tiling.y);
        };

        {
            const Ogre::Vector2 uv[4] = {topUv(topCorners[0]), topUv(topCorners[1]), topUv(topCorners[2]), topUv(topCorners[3])};
            this->addBlockFace(BlockPart::TOP, topCorners, uv, 4, Ogre::Vector3(0.0f, 1.0f, 0.0f));
        }

        // Chamfers: one quad per chamfered edge, from the wall's top edge up to the matching edge
        // of the inset top rectangle.
        const Ogre::Vector3 wallCorners[4] = {Ogre::Vector3(0.0f, cornerHeights[0], -halfDepth), Ogre::Vector3(length, cornerHeights[1], -halfDepth), Ogre::Vector3(length, cornerHeights[2], halfDepth),
            Ogre::Vector3(0.0f, cornerHeights[3], halfDepth)};
        const Ogre::Real invSqrt2 = 1.0f / std::sqrt(2.0f);
        const Ogre::Vector3 chamferNormals[4] = {Ogre::Vector3(0.0f, invSqrt2, -invSqrt2), Ogre::Vector3(invSqrt2, invSqrt2, 0.0f), Ogre::Vector3(0.0f, invSqrt2, invSqrt2), Ogre::Vector3(-invSqrt2, invSqrt2, 0.0f)};

        for (int i = 0; i < 4; ++i)
        {
            if (walls[i].ownBevel <= 0.0f)
            {
                continue;
            }
            const int j = (i + 1) % 4;
            const Ogre::Vector3 p[4] = {wallCorners[i], wallCorners[j], topCorners[j], topCorners[i]};
            const Ogre::Vector2 uv[4] = {topUv(p[0]), topUv(p[1]), topUv(p[2]), topUv(p[3])};
            this->addBlockFace(BlockPart::TOP, p, uv, 4, chamferNormals[i]);
        }
    }

    void ProceduralBlockComponent::addBlockWedge(Ogre::Real length, Ogre::Real height, Ogre::Real halfDepth, Ogre::Real bevel)
    {
        const Ogre::Vector2 tiling = this->uvTiling->getVector2();
        const Ogre::Real slopeLength = std::sqrt(length * length + height * height);

        // The front and back edges of the slope are chamfered by 'bevel'. The slope itself is
        // inset by 'bevel' in Z; the side triangles lose a strip of 'bevel' along their sloped
        // edge, which cuts the ground at x = bevelGround and the back wall at y = height - bevelWall.
        const Ogre::Real bevelGround = bevel * slopeLength / height;
        const Ogre::Real bevelWall = bevel * slopeLength / length;

        Ogre::Vector3 slopeNormal(-height, length, 0.0f);
        slopeNormal.normalise();
        const Ogre::Vector2 slopeDirection(length / slopeLength, height / slopeLength);

        // Bottom (y = 0) - a hexagon while chamfered, the full footprint otherwise.
        {
            const std::vector<Ogre::Vector3> p = {Ogre::Vector3(bevelGround, 0.0f, -halfDepth), Ogre::Vector3(length, 0.0f, -halfDepth), Ogre::Vector3(length, 0.0f, halfDepth), Ogre::Vector3(bevelGround, 0.0f, halfDepth),
                Ogre::Vector3(0.0f, 0.0f, halfDepth - bevel), Ogre::Vector3(0.0f, 0.0f, -halfDepth + bevel)};
            std::vector<Ogre::Vector2> uv;
            for (const Ogre::Vector3& position : p)
            {
                uv.push_back(Ogre::Vector2(position.x * tiling.x, (position.z + halfDepth) * tiling.y));
            }
            this->addBlockPolygon(BlockPart::BODY, p, uv, Ogre::Vector3(0.0f, -1.0f, 0.0f));
        }

        // Back wall (x = length) - a hexagon while chamfered.
        {
            const std::vector<Ogre::Vector3> p = {Ogre::Vector3(length, 0.0f, -halfDepth), Ogre::Vector3(length, 0.0f, halfDepth), Ogre::Vector3(length, height - bevelWall, halfDepth), Ogre::Vector3(length, height, halfDepth - bevel),
                Ogre::Vector3(length, height, -halfDepth + bevel), Ogre::Vector3(length, height - bevelWall, -halfDepth)};
            std::vector<Ogre::Vector2> uv;
            for (const Ogre::Vector3& position : p)
            {
                uv.push_back(Ogre::Vector2((position.z + halfDepth) * tiling.x, position.y * tiling.y));
            }
            this->addBlockPolygon(BlockPart::BODY, p, uv, Ogre::Vector3(1.0f, 0.0f, 0.0f));
        }

        // Two side triangles, closing the wedge's depth ends.
        for (int side = 0; side < 2; ++side)
        {
            const Ogre::Real z = (0 == side) ? -halfDepth : halfDepth;
            const std::vector<Ogre::Vector3> p = {Ogre::Vector3(bevelGround, 0.0f, z), Ogre::Vector3(length, 0.0f, z), Ogre::Vector3(length, height - bevelWall, z)};
            std::vector<Ogre::Vector2> uv;
            for (const Ogre::Vector3& position : p)
            {
                uv.push_back(Ogre::Vector2(position.x * tiling.x, position.y * tiling.y));
            }
            this->addBlockPolygon(BlockPart::BODY, p, uv, Ogre::Vector3(0.0f, 0.0f, (0 == side) ? -1.0f : 1.0f));
        }

        // Slope surface and its chamfers - part of the top. U runs along the slope, V along Z.
        auto slopeUv = [&](const Ogre::Vector3& position)
        {
            return Ogre::Vector2((position.x * slopeDirection.x + position.y * slopeDirection.y) * tiling.x, (position.z + halfDepth) * tiling.y);
        };

        {
            const std::vector<Ogre::Vector3> p = {Ogre::Vector3(0.0f, 0.0f, -halfDepth + bevel), Ogre::Vector3(length, height, -halfDepth + bevel), Ogre::Vector3(length, height, halfDepth - bevel), Ogre::Vector3(0.0f, 0.0f, halfDepth - bevel)};
            std::vector<Ogre::Vector2> uv;
            for (const Ogre::Vector3& position : p)
            {
                uv.push_back(slopeUv(position));
            }
            this->addBlockPolygon(BlockPart::TOP, p, uv, slopeNormal);
        }

        if (bevel <= 0.0f)
        {
            return;
        }

        for (int side = 0; side < 2; ++side)
        {
            const Ogre::Real sign = (0 == side) ? -1.0f : 1.0f;
            const Ogre::Real z = sign * halfDepth;
            const std::vector<Ogre::Vector3> p = {Ogre::Vector3(bevelGround, 0.0f, z), Ogre::Vector3(length, height - bevelWall, z), Ogre::Vector3(length, height, z - sign * bevel), Ogre::Vector3(0.0f, 0.0f, z - sign * bevel)};
            std::vector<Ogre::Vector2> uv;
            for (const Ogre::Vector3& position : p)
            {
                uv.push_back(slopeUv(position));
            }
            Ogre::Vector3 chamferNormal = slopeNormal + Ogre::Vector3(0.0f, 0.0f, sign);
            chamferNormal.normalise();
            this->addBlockPolygon(BlockPart::TOP, p, uv, chamferNormal);
        }
    }

    void ProceduralBlockComponent::rebuildMesh(void)
    {
        if (true == this->isCloning)
        {
            return;
        }

        for (MeshPart& part : this->meshParts)
        {
            part = MeshPart();
        }

        const Ogre::Real length = this->getLength();
        const Ogre::Real height = this->getHeight();
        const Ogre::Real halfDepth = this->depth->getReal() * 0.5f;

        Ogre::Real bevel = 0.0f;
        if (true == this->useGradient->getBool())
        {
            // The chamfer cuts the ground and the back wall further in the steeper or flatter the
            // ramp is, so it is clamped against those cuts as well as against the depth.
            const Ogre::Real slopeLength = std::sqrt(length * length + height * height);
            const Ogre::Real maxBevel = std::min(std::min(length * height / slopeLength, 2.0f * halfDepth) * 0.45f, this->bevelSize->getReal());
            bevel = std::max(0.0f, maxBevel);
            this->addBlockWedge(length, height, halfDepth, bevel);
        }
        else
        {
            // Clamped against the CURRENT size here, not only at the setter - Columns, Rows,
            // Depth and Bevel Size can each change independently, and a bevel that was valid for
            // one size might not be for another. 45% keeps a strip of flat top between opposite
            // chamfers.
            const Ogre::Real smallestDimension = std::min(std::min(length, height), 2.0f * halfDepth);
            bevel = Ogre::Math::Clamp(this->bevelSize->getReal(), 0.0f, smallestDimension * 0.45f);
            this->addBlockBeveledBox(length, height, halfDepth, bevel, this->topCapHeight->getReal());
        }

        this->collectSurfaceFrames(length, height, halfDepth, bevel);

        this->createBlockMesh();

        this->regenerateGrass();
        this->regenerateTrees();
    }

    void ProceduralBlockComponent::collectSurfaceFrames(Ogre::Real length, Ogre::Real height, Ogre::Real halfDepth, Ogre::Real bevel)
    {
        // The walkable top - the inset top rectangle, or the ramp's slope - cut into one frame per
        // meter, so the blade count follows the real area. The chamfers carry no frames: the grass
        // ends just inside the edge instead of hanging over it.
        this->surfaceFrames.clear();

        Ogre::Vector3 start;
        Ogre::Vector3 end;
        Ogre::Vector3 normal = Ogre::Vector3::UNIT_Y;
        if (true == this->useGradient->getBool())
        {
            start = Ogre::Vector3::ZERO;
            end = Ogre::Vector3(length, height, 0.0f);
            normal = Ogre::Vector3(-height, length, 0.0f);
            normal.normalise();
        }
        else
        {
            const Ogre::Real bevelLeftEnd = (true == this->bevelLeft->getBool()) ? bevel : 0.0f;
            const Ogre::Real bevelRightEnd = (true == this->bevelRight->getBool()) ? bevel : 0.0f;
            start = Ogre::Vector3(bevelLeftEnd, height, 0.0f);
            end = Ogre::Vector3(length - bevelRightEnd, height, 0.0f);
        }

        const Ogre::Real span = start.distance(end);
        const Ogre::Real spanAcross = 2.0f * (halfDepth - bevel);
        if (span < 0.0001f || spanAcross < 0.0001f)
        {
            return;
        }

        const Ogre::Vector3 tangent = (end - start) / span;
        const int frameCount = std::max(1, static_cast<int>(std::ceil(span)));
        const Ogre::Real step = span / static_cast<Ogre::Real>(frameCount);

        for (int i = 0; i < frameCount; ++i)
        {
            BlockSurfaceFrame frame;
            frame.position = start + tangent * (step * (static_cast<Ogre::Real>(i) + 0.5f));
            frame.normal = normal;
            frame.tangent = tangent;
            frame.spanAlong = step;
            frame.spanAcross = spanAcross;
            this->surfaceFrames.push_back(frame);
        }
    }

    void ProceduralBlockComponent::createBlockMesh(void)
    {
        size_t totalVertices = 0;
        for (const MeshPart& part : this->meshParts)
        {
            totalVertices += part.currentVertexIndex;
        }
        if (0 == totalVertices)
        {
            this->destroyBlockMesh();
            return;
        }

        std::array<MeshPart, 3> partsCopy = this->meshParts;

        // Datablock per part, each falling back like resolvePart() does.
        const Ogre::String bodyDatablockName = this->datablock->getString();
        const Ogre::String topDatablockName = this->topDatablock->getString().empty() ? bodyDatablockName : this->topDatablock->getString();
        const Ogre::String capDatablockName = this->capDatablock->getString().empty() ? topDatablockName : this->capDatablock->getString();
        std::array<Ogre::String, 3> datablockNames = {bodyDatablockName, topDatablockName, capDatablockName};

        // The new item gets the original datablocks, 'See Through' fades in again from there
        this->seeThroughAmount = 0.0f;

        GraphicsModule::RenderCommand renderCommand = [this, partsCopy, datablockNames]()
        {
            this->createBlockMeshInternal(partsCopy, datablockNames);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralBlockComponent::createBlockMesh");

        this->updatePhysicsCollision();
    }

    void ProceduralBlockComponent::createBlockMeshInternal(const std::array<MeshPart, 3>& parts, const std::array<Ogre::String, 3>& datablockNames)
    {
        //  RUNS ON RENDER THREAD!
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

        // The clones belong to the old item. The logic side starts at opaque again (createBlockMesh).
        this->endSeeThroughWarmupInternal();
        this->restoreSeeThroughInternal(true);

        if (nullptr != this->blockItem)
        {
            this->gameObjectPtr->getSceneNode()->detachObject(this->blockItem);
            sceneManager->destroyItem(this->blockItem);
            this->blockItem = nullptr;
            this->gameObjectPtr->nullMovableObject();
        }

        {
            Ogre::ResourcePtr existing = Ogre::MeshManager::getSingleton().getByName(this->blockMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
            if (false == existing.isNull())
            {
                Ogre::MeshManager::getSingleton().remove(existing->getHandle());
            }
        }

        Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().createManual(this->blockMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, &NOWA::gDummyMeshLoader);
        mesh->_setVaoManager(vaoManager);

        const size_t floatsPerVertex = 12u;

        Ogre::VertexElement2Vec elements;
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

        Ogre::Vector3 aabbMin(std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
        Ogre::Vector3 aabbMax(-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max());

        // One submesh per non-empty part (body, top, cap), each with its own buffers. The
        // datablock name of each created submesh is remembered, so it can be applied to the
        // matching sub item below.
        std::vector<Ogre::String> subMeshDatablocks;

        for (size_t partIndex = 0; partIndex < parts.size(); ++partIndex)
        {
            const MeshPart& part = parts[partIndex];
            const size_t numVerts = part.currentVertexIndex;
            if (0 == numVerts)
            {
                continue;
            }

            for (size_t vi = 0u; vi < numVerts; ++vi)
            {
                const Ogre::Vector3 position(part.vertices[vi * floatsPerVertex + 0], part.vertices[vi * floatsPerVertex + 1], part.vertices[vi * floatsPerVertex + 2]);
                aabbMin.makeFloor(position);
                aabbMax.makeCeil(position);
            }

            float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(numVerts * floatsPerVertex * sizeof(float), Ogre::MEMCATEGORY_GEOMETRY));
            memcpy(vertexData, part.vertices.data(), numVerts * floatsPerVertex * sizeof(float));

            Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(part.indices.size() * sizeof(Ogre::uint32), Ogre::MEMCATEGORY_GEOMETRY));
            memcpy(indexData, part.indices.data(), part.indices.size() * sizeof(Ogre::uint32));

            Ogre::VertexBufferPacked* vertexBuffer = nullptr;
            Ogre::IndexBufferPacked* indexBuffer = nullptr;

            try
            {
                vertexBuffer = vaoManager->createVertexBuffer(elements, numVerts, Ogre::BT_IMMUTABLE, vertexData, true);
                indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, part.indices.size(), Ogre::BT_IMMUTABLE, indexData, true);
            }
            catch (const Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralBlockComponent] Failed to create buffers: " + e.getDescription());
                return;
            }

            Ogre::VertexBufferPackedVec vertexBuffers;
            vertexBuffers.push_back(vertexBuffer);
            Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

            Ogre::SubMesh* subMesh = mesh->createSubMesh();
            subMesh->mVao[Ogre::VpNormal].push_back(vao);
            subMesh->mVao[Ogre::VpShadow].push_back(vao);

            subMeshDatablocks.push_back(datablockNames[partIndex]);
        }

        if (aabbMin.x > aabbMax.x)
        {
            aabbMin = aabbMax = Ogre::Vector3::ZERO;
        }

        Ogre::Aabb bounds;
        bounds.setExtents(aabbMin, aabbMax);
        mesh->_setBounds(bounds, false);
        mesh->_setBoundingSphereRadius(bounds.getRadius());

        if (false == mesh->hasValidShadowMappingVaos())
        {
            mesh->prepareForShadowMapping(true);
        }

        Ogre::SceneNode* sceneNode = this->gameObjectPtr->getSceneNode();
        const bool nodeIsStatic = sceneNode->isStatic();
        this->blockItem = sceneManager->createItem(mesh, true == nodeIsStatic ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC);
        this->blockItem->setName(this->gameObjectPtr->getName());
        this->blockItem->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
        this->blockItem->setQueryFlags(this->gameObjectPtr->getCategoryId());
        // The CastShadows attribute of the game object decides. Formerly always true here: the block is rebuilt on every scene load, so a
        // switched off shadow was on again after loading.
        this->blockItem->setCastShadows(this->gameObjectPtr->getCastShadows());

        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
        Ogre::HlmsDatablock* bodyDatablock = hlmsManager->getDatablockNoDefault(datablockNames[0]);
        for (size_t i = 0; i < subMeshDatablocks.size() && i < this->blockItem->getNumSubItems(); ++i)
        {
            // A missing top or cap datablock falls back to the body's, so a typo shows rock
            // instead of the default white.
            Ogre::HlmsDatablock* db = subMeshDatablocks[i].empty() ? nullptr : hlmsManager->getDatablockNoDefault(subMeshDatablocks[i]);
            if (nullptr == db)
            {
                db = bodyDatablock;
            }
            if (nullptr != db)
            {
                this->blockItem->getSubItem(i)->setDatablock(db);
            }
        }

        this->gameObjectPtr->getSceneNode()->attachObject(this->blockItem);

        // Registers this item as the game object's own movable object - without this the object
        // cannot be selected in the editor, because its bounding box never gets picked up. Same
        // fix ProceduralPlatformBoundaryComponent and ProceduralThornComponent both needed.
        this->gameObjectPtr->setDoNotDestroyMovableObject(true);
        this->gameObjectPtr->init(this->blockItem);

        if (true == this->blockItem->isStatic())
        {
            sceneManager->notifyStaticAabbDirty(this->blockItem);
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralBlockComponent] Block mesh created with " + Ogre::StringConverter::toString(static_cast<unsigned int>(subMeshDatablocks.size())) + " submeshes.");
    }

    void ProceduralBlockComponent::destroyBlockMesh(void)
    {
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (nullptr == this->blockItem)
            {
                return;
            }

            this->endSeeThroughWarmupInternal();
            this->restoreSeeThroughInternal(true);

            Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

            if (nullptr != this->gameObjectPtr->getSceneNode())
            {
                this->gameObjectPtr->getSceneNode()->detachObject(this->blockItem);
            }
            sceneManager->destroyItem(this->blockItem);
            this->blockItem = nullptr;
            this->gameObjectPtr->nullMovableObject();

            Ogre::ResourcePtr existing = Ogre::MeshManager::getSingleton().getByName(this->blockMeshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
            if (false == existing.isNull())
            {
                Ogre::MeshManager::getSingleton().remove(existing->getHandle());
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralBlockComponent::destroyBlockMesh");
    }

    void ProceduralBlockComponent::updatePhysicsCollision(void)
    {
        if (nullptr == this->blockItem)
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
    // Setters and getters
    // =========================================================================================

    void ProceduralBlockComponent::setActivated(bool activated)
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
            this->destroyBlockMesh();
        }
    }

    bool ProceduralBlockComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void ProceduralBlockComponent::setColumns(int columns)
    {
        this->columns->setValue(Ogre::Math::Clamp(columns, 1, 10000));
        this->rebuildMesh();
    }

    int ProceduralBlockComponent::getColumns(void) const
    {
        return this->columns->getInt();
    }

    void ProceduralBlockComponent::setRows(int rows)
    {
        this->rows->setValue(Ogre::Math::Clamp(rows, 1, 10000));
        this->rebuildMesh();
    }

    int ProceduralBlockComponent::getRows(void) const
    {
        return this->rows->getInt();
    }

    void ProceduralBlockComponent::setDepth(Ogre::Real depth)
    {
        this->depth->setValue(Ogre::Math::Clamp(depth, 0.05f, 1000.0f));
        this->rebuildMesh();
    }

    Ogre::Real ProceduralBlockComponent::getDepth(void) const
    {
        return this->depth->getReal();
    }

    Ogre::Real ProceduralBlockComponent::getLength(void) const
    {
        return static_cast<Ogre::Real>(this->columns->getInt()) * 1.0f;
    }

    Ogre::Real ProceduralBlockComponent::getHeight(void) const
    {
        return static_cast<Ogre::Real>(this->rows->getInt()) * 1.0f;
    }

    void ProceduralBlockComponent::setDatablock(const Ogre::String& datablock)
    {
        this->datablock->setValue(datablock);
        this->rebuildMesh();
    }

    Ogre::String ProceduralBlockComponent::getDatablock(void) const
    {
        return this->datablock->getString();
    }

    void ProceduralBlockComponent::setUVTiling(const Ogre::Vector2& tiling)
    {
        this->uvTiling->setValue(tiling);
        this->rebuildMesh();
    }

    Ogre::Vector2 ProceduralBlockComponent::getUVTiling(void) const
    {
        return this->uvTiling->getVector2();
    }

    void ProceduralBlockComponent::setUseGradient(bool useGradient)
    {
        this->useGradient->setValue(useGradient);
        this->rebuildMesh();
    }

    bool ProceduralBlockComponent::getUseGradient(void) const
    {
        return this->useGradient->getBool();
    }

    void ProceduralBlockComponent::setBevelSize(Ogre::Real bevelSize)
    {
        this->bevelSize->setValue(Ogre::Math::Clamp(bevelSize, 0.0f, 100.0f));
        this->rebuildMesh();
    }

    Ogre::Real ProceduralBlockComponent::getBevelSize(void) const
    {
        return this->bevelSize->getReal();
    }

    void ProceduralBlockComponent::setTopDatablock(const Ogre::String& topDatablock)
    {
        this->topDatablock->setValue(topDatablock);
        this->rebuildMesh();
    }

    Ogre::String ProceduralBlockComponent::getTopDatablock(void) const
    {
        return this->topDatablock->getString();
    }

    void ProceduralBlockComponent::setTopCapHeight(Ogre::Real topCapHeight)
    {
        this->topCapHeight->setValue(Ogre::Math::Clamp(topCapHeight, 0.0f, 100.0f));
        this->rebuildMesh();
    }

    Ogre::Real ProceduralBlockComponent::getTopCapHeight(void) const
    {
        return this->topCapHeight->getReal();
    }

    void ProceduralBlockComponent::setCapDatablock(const Ogre::String& capDatablock)
    {
        this->capDatablock->setValue(capDatablock);
        this->rebuildMesh();
    }

    Ogre::String ProceduralBlockComponent::getCapDatablock(void) const
    {
        return this->capDatablock->getString();
    }

    void ProceduralBlockComponent::setBevelLeft(bool bevelLeft)
    {
        this->bevelLeft->setValue(bevelLeft);
        this->rebuildMesh();
    }

    bool ProceduralBlockComponent::getBevelLeft(void) const
    {
        return this->bevelLeft->getBool();
    }

    void ProceduralBlockComponent::setBevelRight(bool bevelRight)
    {
        this->bevelRight->setValue(bevelRight);
        this->rebuildMesh();
    }

    bool ProceduralBlockComponent::getBevelRight(void) const
    {
        return this->bevelRight->getBool();
    }

    void ProceduralBlockComponent::setUseGrass(bool useGrass)
    {
        this->useGrass->setValue(useGrass);
        this->regenerateGrass();
    }

    bool ProceduralBlockComponent::getUseGrass(void) const
    {
        return this->useGrass->getBool();
    }

    void ProceduralBlockComponent::setGrassMaterialName(const Ogre::String& materialName)
    {
        this->grassMaterialName->setValue(materialName);
        this->regenerateGrass();
    }

    Ogre::String ProceduralBlockComponent::getGrassMaterialName(void) const
    {
        return this->grassMaterialName->getString();
    }

    void ProceduralBlockComponent::setGrassDensity(Ogre::Real density)
    {
        this->grassDensity->setValue(Ogre::Math::Clamp(density, 0.1f, 200.0f));
        this->regenerateGrass();
    }

    Ogre::Real ProceduralBlockComponent::getGrassDensity(void) const
    {
        return this->grassDensity->getReal();
    }

    void ProceduralBlockComponent::setGrassBladeWidth(Ogre::Real width)
    {
        this->grassBladeWidth->setValue(Ogre::Math::Clamp(width, 0.01f, 2.0f));
        this->regenerateGrass();
    }

    Ogre::Real ProceduralBlockComponent::getGrassBladeWidth(void) const
    {
        return this->grassBladeWidth->getReal();
    }

    void ProceduralBlockComponent::setGrassBladeHeight(Ogre::Real height)
    {
        this->grassBladeHeight->setValue(Ogre::Math::Clamp(height, 0.05f, 5.0f));
        this->regenerateGrass();
    }

    Ogre::Real ProceduralBlockComponent::getGrassBladeHeight(void) const
    {
        return this->grassBladeHeight->getReal();
    }

    void ProceduralBlockComponent::setUseTrees(bool useTrees)
    {
        this->useTrees->setValue(useTrees);
        this->regenerateTrees();
    }

    bool ProceduralBlockComponent::getUseTrees(void) const
    {
        return this->useTrees->getBool();
    }

    void ProceduralBlockComponent::setTreeMeshName(const Ogre::String& meshName)
    {
        this->treeMeshName->setValue(meshName);
        this->regenerateTrees();
    }

    Ogre::String ProceduralBlockComponent::getTreeMeshName(void) const
    {
        return this->treeMeshName->getString();
    }

    void ProceduralBlockComponent::setTreeSpacing(Ogre::Real spacing)
    {
        this->treeSpacing->setValue(Ogre::Math::Clamp(spacing, 0.5f, 200.0f));
        this->regenerateTrees();
    }

    Ogre::Real ProceduralBlockComponent::getTreeSpacing(void) const
    {
        return this->treeSpacing->getReal();
    }

    void ProceduralBlockComponent::setTreeZStart(Ogre::Real zStart)
    {
        this->treeZStart->setValue(Ogre::Math::Clamp(zStart, 0.0f, 50.0f));
        this->regenerateTrees();
    }

    Ogre::Real ProceduralBlockComponent::getTreeZStart(void) const
    {
        return this->treeZStart->getReal();
    }

    void ProceduralBlockComponent::setTreeScale(Ogre::Real scale)
    {
        this->treeScale->setValue(Ogre::Math::Clamp(scale, 0.01f, 20.0f));
        this->regenerateTrees();
    }

    Ogre::Real ProceduralBlockComponent::getTreeScale(void) const
    {
        return this->treeScale->getReal();
    }

    void ProceduralBlockComponent::setTreeBranchClusterCount(int clusterCount)
    {
        this->treeBranchClusterCount->setValue(Ogre::Math::Clamp(clusterCount, 1, 64));
        this->regenerateTrees();
    }

    int ProceduralBlockComponent::getTreeBranchClusterCount(void) const
    {
        return this->treeBranchClusterCount->getInt();
    }

    void ProceduralBlockComponent::setSeeThrough(bool seeThrough)
    {
        this->seeThrough->setValue(seeThrough);
    }

    bool ProceduralBlockComponent::getSeeThrough(void) const
    {
        return this->seeThrough->getBool();
    }

    void ProceduralBlockComponent::setSeeThroughTransparency(Ogre::Real transparency)
    {
        this->seeThroughTransparency->setValue(Ogre::Math::Clamp(transparency, 0.0f, 1.0f));
        // Already transparent: shows the new value at once
        if (this->seeThroughAmount > 0.0f)
        {
            this->applySeeThroughAmount(this->seeThroughAmount);
        }
    }

    Ogre::Real ProceduralBlockComponent::getSeeThroughTransparency(void) const
    {
        return this->seeThroughTransparency->getReal();
    }

    void ProceduralBlockComponent::setSeeThroughCategories(const Ogre::String& categories)
    {
        this->seeThroughCategories->setValue(categories);
        if (nullptr != this->gameObjectPtr)
        {
            this->seeThroughCategoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(categories);
        }
    }

    Ogre::String ProceduralBlockComponent::getSeeThroughCategories(void) const
    {
        return this->seeThroughCategories->getString();
    }

    void ProceduralBlockComponent::setSeeThroughFadeTime(Ogre::Real fadeTime)
    {
        this->seeThroughFadeTime->setValue(Ogre::Math::Clamp(fadeTime, 0.0f, 10.0f));
    }

    Ogre::Real ProceduralBlockComponent::getSeeThroughFadeTime(void) const
    {
        return this->seeThroughFadeTime->getReal();
    }

    bool ProceduralBlockComponent::isSeeThroughActive(void) const
    {
        return this->seeThroughAmount > 0.0f;
    }

    // =========================================================================================
    // See through (secret passages)
    // =========================================================================================

    bool ProceduralBlockComponent::isSeeThroughTargetInside(void) const
    {
        if (0 == this->seeThroughCategoryId)
        {
            return false;
        }

        const Ogre::Vector3 blockPosition = this->gameObjectPtr->getPosition();
        const Ogre::Quaternion inverseOrientation = this->gameObjectPtr->getOrientation().Inverse();
        Ogre::Vector3 blockScale = this->gameObjectPtr->getScale();
        blockScale.x = std::max(std::abs(blockScale.x), 0.0001f);
        blockScale.y = std::max(std::abs(blockScale.y), 0.0001f);
        blockScale.z = std::max(std::abs(blockScale.z), 0.0001f);

        // Local block space: x 0 .. Length, y 0 .. Height. A small margin, so the block does not flicker while the player stands exactly at its edge.
        const Ogre::Real margin = 0.05f;
        const Ogre::Real length = this->getLength();
        const Ogre::Real height = this->getHeight();

        auto isInside = [&](const Ogre::Vector3& worldPoint) -> bool
        {
            const Ogre::Vector3 local = (inverseOrientation * (worldPoint - blockPosition)) / blockScale;
            return local.x > -margin && local.x < length + margin && local.y > -margin && local.y < height + margin;
        };

        const auto gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromCategoryId(this->seeThroughCategoryId);
        for (const auto& gameObjectPtr : gameObjects)
        {
            if (nullptr == gameObjectPtr || gameObjectPtr.get() == this->gameObjectPtr.get())
            {
                continue;
            }

            // The feet and the middle of the body: half in the block is enough
            const Ogre::Vector3 feet = gameObjectPtr->getPosition();
            const Ogre::Vector3 middle = feet + Ogre::Vector3(0.0f, gameObjectPtr->getSize().y * 0.5f, 0.0f);
            if (true == isInside(feet + Ogre::Vector3(0.0f, 0.1f, 0.0f)) || true == isInside(middle))
            {
                return true;
            }
        }
        return false;
    }

    void ProceduralBlockComponent::applySeeThroughAmount(Ogre::Real amount)
    {
        const Ogre::Real transparency = this->seeThroughTransparency->getReal();
        GraphicsModule::RenderCommand renderCommand = [this, amount, transparency]()
        {
            this->applySeeThroughInternal(amount, transparency);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ProceduralBlockComponent::applySeeThroughAmount");
    }

    void ProceduralBlockComponent::applySeeThroughInternal(Ogre::Real amount, Ogre::Real transparency)
    {
        // RUNS ON RENDER THREAD!
        if (nullptr == this->blockItem)
        {
            return;
        }

        if (amount <= 0.0f)
        {
            // Only back to the originals, the clones stay for the next time (no new shaders, no hang)
            this->restoreSeeThroughInternal(false);
            return;
        }

        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();

        // First time: an own clone of every submesh datablock (body, top, cap), the originals are shared by many blocks
        if (true == this->seeThroughOriginalDatablocks.empty())
        {
            const size_t subItemCount = this->blockItem->getNumSubItems();
            for (size_t i = 0; i < subItemCount; ++i)
            {
                Ogre::SubItem* subItem = this->blockItem->getSubItem(i);
                Ogre::HlmsDatablock* original = subItem->getDatablock();
                Ogre::String cloneName;

                Ogre::HlmsPbsDatablock* originalPbs = dynamic_cast<Ogre::HlmsPbsDatablock*>(original);
                if (nullptr != originalPbs)
                {
                    cloneName = "SeeThrough_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(i);
                    Ogre::HlmsDatablock* clone = hlmsManager->getDatablockNoDefault(cloneName);
                    if (nullptr == clone)
                    {
                        clone = originalPbs->clone(cloneName);

                        // Bug: the faded block still wrote its depth. Everything behind it that is drawn in a later render queue (e.g. the save point
                        // bubble, queue 16, behind a secret block in queue 10) failed the depth test and stayed invisible even while the block was
                        // transparent. The clone exists only while the block is seen through, so the original keeps its depth write.
                        Ogre::HlmsMacroblock macroblock = *clone->getMacroblock();
                        macroblock.mDepthWrite = false;
                        clone->setMacroblock(macroblock);
                    }
                    subItem->setDatablock(clone);
                }

                this->seeThroughOriginalDatablocks.push_back(original);
                this->seeThroughCloneNames.push_back(cloneName);
            }
            this->seeThroughClonesApplied = true;
        }
        else if (false == this->seeThroughClonesApplied)
        {
            // The clones from before are still there: only put them on again
            const size_t subItemCount = std::min(this->blockItem->getNumSubItems(), this->seeThroughCloneNames.size());
            for (size_t i = 0; i < subItemCount; ++i)
            {
                if (true == this->seeThroughCloneNames[i].empty())
                {
                    continue;
                }
                Ogre::HlmsDatablock* clone = hlmsManager->getDatablockNoDefault(this->seeThroughCloneNames[i]);
                if (nullptr != clone)
                {
                    this->blockItem->getSubItem(i)->setDatablock(clone);
                }
            }
            this->seeThroughClonesApplied = true;
        }

        // Fade: the whole surface incl. specular gets transparent. Rendered after the opaque objects, so the player behind stays visible.
        const Ogre::Real alpha = Ogre::Math::Clamp(1.0f - transparency * amount, 0.0f, 1.0f);
        for (const Ogre::String& cloneName : this->seeThroughCloneNames)
        {
            if (true == cloneName.empty())
            {
                continue;
            }
            Ogre::HlmsPbsDatablock* clone = dynamic_cast<Ogre::HlmsPbsDatablock*>(hlmsManager->getDatablockNoDefault(cloneName));
            if (nullptr != clone)
            {
                clone->setTransparency(alpha, Ogre::HlmsPbsDatablock::Fade);
            }
        }
    }

    void ProceduralBlockComponent::endSeeThroughWarmupInternal(void)
    {
        // RUNS ON RENDER THREAD!
        if (true == this->seeThroughWarmupAabbChanged && nullptr != this->blockItem)
        {
            this->blockItem->setLocalAabb(this->seeThroughWarmupOriginalAabb);
        }
        this->seeThroughWarmupAabbChanged = false;
    }

    void ProceduralBlockComponent::restoreSeeThroughInternal(bool destroyClones)
    {
        // RUNS ON RENDER THREAD!
        if (true == this->seeThroughOriginalDatablocks.empty())
        {
            return;
        }

        if (true == this->seeThroughClonesApplied && nullptr != this->blockItem)
        {
            const size_t subItemCount = std::min(this->blockItem->getNumSubItems(), this->seeThroughOriginalDatablocks.size());
            for (size_t i = 0; i < subItemCount; ++i)
            {
                if (nullptr != this->seeThroughOriginalDatablocks[i])
                {
                    this->blockItem->getSubItem(i)->setDatablock(this->seeThroughOriginalDatablocks[i]);
                }
            }
        }
        this->seeThroughClonesApplied = false;

        if (false == destroyClones)
        {
            return;
        }

        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();
        for (const Ogre::String& cloneName : this->seeThroughCloneNames)
        {
            if (true == cloneName.empty())
            {
                continue;
            }
            Ogre::HlmsDatablock* clone = hlmsManager->getDatablockNoDefault(cloneName);
            if (nullptr != clone && true == clone->getLinkedRenderables().empty())
            {
                clone->getCreator()->destroyDatablock(cloneName);
            }
        }

        this->seeThroughOriginalDatablocks.clear();
        this->seeThroughCloneNames.clear();
    }

    // =========================================================================================
    // Swaying grass and trees
    // =========================================================================================

    void ProceduralBlockComponent::createGrassItems(void)
    {
        //  RUNS ON RENDER THREAD!
        //
        // Ported from ProceduralPlatformComponent::createGrassItems (itself adapted from
        // ProceduralFoliageVolumeComponent), so block grass looks and sways exactly like
        // platform grass. Same cross-quad blade, same vertex layout, same wind UV convention:
        //   Bottom vertices: uv.y = 1.0 -> windFactor = 0 (rooted, no sway)
        //   Top vertices:    uv.y = 0.0 -> windFactor = 1 (tip, full sway)
        //
        // A blade is built in the SURFACE's frame (normal / tangent / binormal), so on a ramp it
        // stands off the slope. Cells hang off the GameObject's own scene node in mesh-local
        // space, so the grass moves with the block.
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
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralBlockComponent] Grass datablock '" + this->grassMaterialName->getString() + "' not found in Wind HLMS or PBS. Grass will not be created.");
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

        // Group frames into 10m cells along the block, matching the foliage component's own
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
                const BlockSurfaceFrame& f = this->surfaceFrames[cellFrames[k]];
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
                const BlockSurfaceFrame& f = this->surfaceFrames[cellFrames[k]];

                // Orthonormal surface frame. binormal is the depth axis: the block's top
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
                        // world Y - this is what makes the blade lie in the slope's own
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
                    "[ProceduralBlockComponent] Grass createVertexBuffer failed for cell " + Ogre::StringConverter::toString(static_cast<unsigned int>(cellIndex)) + ": " + e.getDescription());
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
                    "[ProceduralBlockComponent] Grass createIndexBuffer failed for cell " + Ogre::StringConverter::toString(static_cast<unsigned int>(cellIndex)) + ": " + e.getDescription());
                ++cellIndex;
                continue;
            }

            Ogre::VertexBufferPackedVec vbVec;
            vbVec.push_back(vb);
            Ogre::VertexArrayObject* mergedVao = vaoManager->createVertexArrayObject(vbVec, ib, Ogre::OT_TRIANGLE_LIST);

            const Ogre::String cellMeshName = "BlockGrassCell_GO" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_C" + Ogre::StringConverter::toString(static_cast<unsigned int>(cellIndex));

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
            cellItem->setName("BlockGrassItem_GO" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_C" + Ogre::StringConverter::toString(static_cast<unsigned int>(cellIndex)));

            if (cellItem->getNumSubItems() > 0u)
            {
                cellItem->getSubItem(0u)->setDatablock(grassDatablock);
            }

            cellItem->setRenderQueueGroup(renderQueue);
            cellItem->setCastShadows(false); // Grass never casts shadows.
            cellItem->setQueryFlags(this->gameObjectPtr->getCategoryId());
            // cellItem->setVisibilityFlags(NOWA::VISIBILITY_FLAG_GRASS);

            // Child of the block's own node, in mesh-local space - the same space the
            // frames were collected in - so the grass follows the block if the GameObject
            // is moved or reoriented.
            Ogre::SceneNode* cellNode = this->gameObjectPtr->getSceneNode()->createChildSceneNode(memoryType);
            cellNode->setPosition(cellCentre);
            cellNode->setOrientation(Ogre::Quaternion::IDENTITY);
            cellNode->setScale(Ogre::Vector3::UNIT_SCALE);
            cellNode->attachObject(cellItem);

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

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralBlockComponent] Grass: " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->surfaceFrames.size())) + " surface frames -> " +
                                                                               Ogre::StringConverter::toString(static_cast<unsigned int>(this->grassItems.size())) + " cell Items, material=" + this->grassMaterialName->getString());
    }

    void ProceduralBlockComponent::destroyGrassItems(void)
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
                    if (meshToRemove->getName().find("BlockGrassCell_") != Ogre::String::npos)
                    {
                        Ogre::MeshManager::getSingleton().remove(meshToRemove->getHandle());
                    }
                }
            }
        }

        this->grassItems.clear();
        this->grassNodes.clear();
    }

    bool ProceduralBlockComponent::isLeavesSubMesh(Ogre::HlmsDatablock* datablock) const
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

    void ProceduralBlockComponent::clusterLeafVerticesIntoBranches(const std::vector<Ogre::Vector3>& positions, int clusterCount, std::vector<int>& outBranchIds) const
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

    Ogre::HlmsDatablock* ProceduralBlockComponent::resolveSwayingLeavesDatablock(Ogre::HlmsDatablock* originalDatablock) const
    {
        // Same naming convention as ProceduralFoliageVolumeComponent: original name plus the
        // literal "Swaying" suffix, looked up in the Wind HLMS. Deliberately identical so a
        // Swaying datablock authored for the foliage component works for block trees too,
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
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralBlockComponent] No Swaying Wind datablock '" + swayingName + "' found for leaves datablock '" + *originalDatablock->getNameStr() +
                                                                                    "'. Leaves will not sway - create it in a .material script (see SwayingTreeLeavesMaterials.material).");
            return nullptr;
        }

        return swayingDatablock;
    }

    bool ProceduralBlockComponent::prepareSwayingTreeMesh(void)
    {
        //  RUNS ON RENDER THREAD!
        //
        // Builds ONE rewritten clone of the authored tree mesh, which every instance then shares.
        //
        // The rewrite is the entire reason this function exists: HlmsWind's per-branch sway reads
        // (branchId, branchPhase) from VES_BLEND_WEIGHTS, a semantic no authored tree mesh
        // carries. ProceduralFoliageVolumeComponent bakes that attribute in while it merges
        // thousands of instances into cell meshes; a block carries tens of trees, so the merge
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
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralBlockComponent] Could not load tree mesh '" + sourceMeshName + "': " + e.getDescription());
            return false;
        }

        if (sourceMesh.isNull())
        {
            return false;
        }

        Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

        const Ogre::String targetMeshName = "BlockTree_GO" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());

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
                    "[ProceduralBlockComponent] Leaf submesh " + Ogre::StringConverter::toString(static_cast<unsigned int>(smIdx)) + " of tree mesh '" + sourceMeshName + "' has no POSITION element. It will not sway.");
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
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralBlockComponent] Tree leaf createVertexBuffer failed: " + e.getDescription());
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
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralBlockComponent] Tree leaf createIndexBuffer failed: " + e.getDescription());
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

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralBlockComponent] Prepared tree mesh '" + targetMeshName + "' from '" + sourceMeshName + "', " +
                                                                               Ogre::StringConverter::toString(static_cast<unsigned int>(leafSubMeshCount)) + " leaf submesh(es) clustered into " + Ogre::StringConverter::toString(clusterCount) +
                                                                               " branches.");
        return true;
    }

    void ProceduralBlockComponent::createTreeItems(void)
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
        const Ogre::Real depth = this->depth->getReal();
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

        // Walk the top and drop a tree every 'spacing' meters. Distance-based rather than
        // per-frame, so the tree count follows the block's real length.
        Ogre::Real walked = 0.0f;
        Ogre::Real nextTreeAt = spacing * 0.5f;
        size_t treeIndex = 0u;

        for (const BlockSurfaceFrame& frame : this->surfaceFrames)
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
                // The frame's own Z is the centre of the block's depth, so the window is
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

                // Position along the top, at the surface, then into the Z window.
                Ogre::Vector3 position = frame.position + frame.tangent * ((t - 0.5f) * frame.spanAlong);
                position.z = treeZ;

                Ogre::Item* treeItem = sceneManager->createItem(treeMesh, memoryType);
                treeItem->setName("BlockTreeItem_GO" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_T" + Ogre::StringConverter::toString(static_cast<unsigned int>(treeIndex)));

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
                // surface the way grass is. On a ramp a surface-aligned tree would lean with the
                // slope, which reads as broken rather than stylised. Only the spin about the trunk axis is randomised,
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
            "[ProceduralBlockComponent] Trees: " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->treeItems.size())) + " instances of '" + this->treeMeshName->getString() + "'.");
    }

    void ProceduralBlockComponent::destroyTreeItems(void)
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

    void ProceduralBlockComponent::regenerateTrees(void)
    {
        // A clone's setters run before its postInit; the grass and trees follow there.
        if (true == this->isCloning)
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
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralBlockComponent::regenerateTrees");
    }

    void ProceduralBlockComponent::regenerateGrass(void)
    {
        // A clone's setters run before its postInit; the grass and trees follow there.
        if (true == this->isCloning)
        {
            return;
        }

        // The one entry point for "the grass is out of date". rebuildMesh refills surfaceFrames
        // (via collectSurfaceFrames) and then calls this - a block is only rebuilt when one of
        // its attributes changes, never per mouse-move, so there is no dragging to protect.
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->destroyGrassItems();
            if (true == this->useGrass->getBool())
            {
                this->createGrassItems();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralBlockComponent::regenerateGrass");
    }

    // =========================================================================================
    // Lua API
    // =========================================================================================

    ProceduralBlockComponent* getProceduralBlockComponent(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<ProceduralBlockComponent>(gameObject->getComponentWithOccurrence<ProceduralBlockComponent>(occurrenceIndex)).get();
    }

    ProceduralBlockComponent* getProceduralBlockComponent(GameObject* gameObject)
    {
        return makeStrongPtr<ProceduralBlockComponent>(gameObject->getComponent<ProceduralBlockComponent>()).get();
    }

    ProceduralBlockComponent* getProceduralBlockComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<ProceduralBlockComponent>(gameObject->getComponentFromName<ProceduralBlockComponent>(name)).get();
    }

    void ProceduralBlockComponent::createStaticApiForLua(lua_State* lua, class_<GameObject>& gameObjectClass, class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<ProceduralBlockComponent, GameObjectComponent>("ProceduralBlockComponent")
                .def("setActivated", &ProceduralBlockComponent::setActivated)
                .def("isActivated", &ProceduralBlockComponent::isActivated)
                .def("setColumns", &ProceduralBlockComponent::setColumns)
                .def("getColumns", &ProceduralBlockComponent::getColumns)
                .def("setRows", &ProceduralBlockComponent::setRows)
                .def("getRows", &ProceduralBlockComponent::getRows)
                .def("setDepth", &ProceduralBlockComponent::setDepth)
                .def("getDepth", &ProceduralBlockComponent::getDepth)
                .def("getLength", &ProceduralBlockComponent::getLength)
                .def("getHeight", &ProceduralBlockComponent::getHeight)
                .def("setDatablock", &ProceduralBlockComponent::setDatablock)
                .def("getDatablock", &ProceduralBlockComponent::getDatablock)
                .def("setUseGradient", &ProceduralBlockComponent::setUseGradient)
                .def("getUseGradient", &ProceduralBlockComponent::getUseGradient)
                .def("setBevelSize", &ProceduralBlockComponent::setBevelSize)
                .def("getBevelSize", &ProceduralBlockComponent::getBevelSize)
                .def("setTopDatablock", &ProceduralBlockComponent::setTopDatablock)
                .def("getTopDatablock", &ProceduralBlockComponent::getTopDatablock)
                .def("setTopCapHeight", &ProceduralBlockComponent::setTopCapHeight)
                .def("getTopCapHeight", &ProceduralBlockComponent::getTopCapHeight)
                .def("setCapDatablock", &ProceduralBlockComponent::setCapDatablock)
                .def("getCapDatablock", &ProceduralBlockComponent::getCapDatablock)
                .def("setBevelLeft", &ProceduralBlockComponent::setBevelLeft)
                .def("getBevelLeft", &ProceduralBlockComponent::getBevelLeft)
                .def("setBevelRight", &ProceduralBlockComponent::setBevelRight)
                .def("getBevelRight", &ProceduralBlockComponent::getBevelRight)
                .def("setUseGrass", &ProceduralBlockComponent::setUseGrass)
                .def("getUseGrass", &ProceduralBlockComponent::getUseGrass)
                .def("setUseTrees", &ProceduralBlockComponent::setUseTrees)
                .def("getUseTrees", &ProceduralBlockComponent::getUseTrees)
                .def("setSeeThrough", &ProceduralBlockComponent::setSeeThrough)
                .def("getSeeThrough", &ProceduralBlockComponent::getSeeThrough)
                .def("setSeeThroughTransparency", &ProceduralBlockComponent::setSeeThroughTransparency)
                .def("getSeeThroughTransparency", &ProceduralBlockComponent::getSeeThroughTransparency)
                .def("isSeeThroughActive", &ProceduralBlockComponent::isSeeThroughActive)];

        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "class inherits GameObjectComponent", ProceduralBlockComponent::getStaticInfoText());

        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setColumns(int columns)", "Sets the block's length in whole meters (1 column = 1 meter). Regenerates the whole block.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "int getColumns()", "Gets the block's length in columns.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setRows(int rows)", "Sets the block's height in whole meters (1 row = 1 meter). Regenerates the whole block.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "int getRows()", "Gets the block's height in rows.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setDepth(float depth)", "Sets the block's depth in meters. Regenerates the whole block.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "float getDepth()", "Gets the block's depth in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "float getLength()", "Gets the block's actual length in meters (columns * 1.0).");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "float getHeight()", "Gets the block's actual height in meters (rows * 1.0).");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setDatablock(String datablock)", "Sets the datablock of the block's body.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "String getDatablock()", "Gets the block's datablock.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setUseGradient(bool useGradient)",
            "Sets whether the block is a sloped ramp instead of a straight box. The slope is Height / Length, not a separate setting. Takes priority over the bevel. Regenerates the whole block.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "bool getUseGradient()", "Gets whether the block is built as a ramp.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setBevelSize(float bevelSize)",
            "Sets how far the top edges are chamfered, in meters. 0 = no bevel at all. On a ramp the slope's front and back edges are chamfered. Regenerates the whole block.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "float getBevelSize()", "Gets the chamfer size in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setTopDatablock(String topDatablock)",
            "Sets the datablock for the top surface, the top chamfers and the top cap strip. Empty = the body datablock everywhere. Regenerates the whole block.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "String getTopDatablock()", "Gets the top datablock.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setTopCapHeight(float topCapHeight)",
            "Sets the height in meters of the strip at the top of every wall that uses the top datablock. Regenerates the whole block.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "float getTopCapHeight()", "Gets the top cap strip height in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setCapDatablock(String capDatablock)", "Sets the datablock for the top cap strip only. Empty = the top datablock. Regenerates the whole block.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "String getCapDatablock()", "Gets the cap datablock.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setBevelLeft(bool bevelLeft)", "Sets whether the left end (local x = 0) is chamfered. Regenerates the whole block.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "bool getBevelLeft()", "Gets whether the left end is chamfered.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setBevelRight(bool bevelRight)", "Sets whether the right end (local x = Length) is chamfered. Regenerates the whole block.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "bool getBevelRight()", "Gets whether the right end is chamfered.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setUseGrass(bool useGrass)", "Sets whether swaying grass grows on the walkable top.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "bool getUseGrass()", "Gets whether grass grows on the walkable top.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setUseTrees(bool useTrees)", "Sets whether trees are placed on the block.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "bool getUseTrees()", "Gets whether trees are placed on the block.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setSeeThrough(bool seeThrough)",
            "Sets whether the block gets transparent while a game object of 'See Through Categories' (e.g. the player) is inside it (secret passage).");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "bool getSeeThrough()", "Gets whether the block gets transparent while the player is inside it.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "void setSeeThroughTransparency(float transparency)", "Sets how transparent the block gets: 0.8 = 80 percent transparent.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "float getSeeThroughTransparency()", "Gets how transparent the block gets.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralBlockComponent", "bool isSeeThroughActive()", "Gets whether the block is transparent right now (someone is inside it).");

        gameObjectClass.def("getProceduralBlockComponentFromName", &getProceduralBlockComponentFromName);
        gameObjectClass.def("getProceduralBlockComponent", (ProceduralBlockComponent * (*)(GameObject*)) & getProceduralBlockComponent);
        gameObjectClass.def("getProceduralBlockComponent2", (ProceduralBlockComponent * (*)(GameObject*, unsigned int)) & getProceduralBlockComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralBlockComponent getProceduralBlockComponent()", "Gets the component. Use this if the game object has this component only once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralBlockComponent getProceduralBlockComponent2(unsigned int occurrenceIndex)",
            "Gets the component by the given occurrence index, since a game object may have this component several times.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralBlockComponent getProceduralBlockComponentFromName(String name)", "Gets the component by its custom name.");

        gameObjectControllerClass.def("castProceduralBlockComponent", &GameObjectController::cast<ProceduralBlockComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "ProceduralBlockComponent castProceduralBlockComponent(ProceduralBlockComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

}; // namespace end
