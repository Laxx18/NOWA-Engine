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
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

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
        blockItem(nullptr),
        isCloning(false),
        physicsArtifactComponent(nullptr)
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

        this->gameObjectPtr->changeCategory("Platform");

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

        this->destroyBlockMesh();
    }

    void ProceduralBlockComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // Nothing to do per frame: the block is static geometry and every change is
        // property-driven. Kept as an explicit empty override so it is clear this is
        // intentional rather than forgotten.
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

        if (true == this->useGradient->getBool())
        {
            // The chamfer cuts the ground and the back wall further in the steeper or flatter the
            // ramp is, so it is clamped against those cuts as well as against the depth.
            const Ogre::Real slopeLength = std::sqrt(length * length + height * height);
            const Ogre::Real maxBevel = std::min(std::min(length * height / slopeLength, 2.0f * halfDepth) * 0.45f, this->bevelSize->getReal());
            this->addBlockWedge(length, height, halfDepth, std::max(0.0f, maxBevel));
        }
        else
        {
            // Clamped against the CURRENT size here, not only at the setter - Columns, Rows,
            // Depth and Bevel Size can each change independently, and a bevel that was valid for
            // one size might not be for another. 45% keeps a strip of flat top between opposite
            // chamfers.
            const Ogre::Real smallestDimension = std::min(std::min(length, height), 2.0f * halfDepth);
            const Ogre::Real bevel = Ogre::Math::Clamp(this->bevelSize->getReal(), 0.0f, smallestDimension * 0.45f);
            this->addBlockBeveledBox(length, height, halfDepth, bevel, this->topCapHeight->getReal());
        }

        this->createBlockMesh();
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

        this->blockItem = sceneManager->createItem(mesh, this->gameObjectPtr->isDynamic() ? Ogre::SCENE_DYNAMIC : Ogre::SCENE_STATIC);
        this->blockItem->setName(this->gameObjectPtr->getName());
        this->blockItem->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
        this->blockItem->setQueryFlags(this->gameObjectPtr->getCategoryId());
        this->blockItem->setCastShadows(true);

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

        if (false == this->gameObjectPtr->isDynamic())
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
                .def("getBevelRight", &ProceduralBlockComponent::getBevelRight)];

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
