/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#include "NOWAPrecompiled.h"
#include "CrashDeformComponent.h"
#include "gameobject/GameObjectFactory.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScript.h"
#include "modules/LuaScriptApi.h"
#include "utilities/Helper.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"
#include "OgreBitwise.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreItem.h"
#include "OgreMesh2.h"
#include "OgreMeshManager2.h"
#include "OgreRenderSystem.h"
#include "OgreRoot.h"
#include "OgreSubMesh2.h"
#include "Vao/OgreAsyncTicket.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    CrashDeformComponent::CrashDeformComponent() :
        GameObjectComponent(),
        name("CrashDeformComponent"),
        originalItem(nullptr),
        deformItem(nullptr),
        latticeCountX(0),
        latticeCountY(0),
        latticeCountZ(0),
        latticeMin(Ogre::Vector3::ZERO),
        latticeCellSize(Ogre::Vector3::UNIT_SCALE),
        meshCenter(Ogre::Vector3::ZERO),
        meshHalfSize(Ogre::Vector3::UNIT_SCALE),
        localForward(Ogre::Vector3::UNIT_Z),
        localLeft(Ogre::Vector3::UNIT_X),
        latticeDirty(false),
        deformMeshCreated(false),
        activated(new Variant(CrashDeformComponent::AttrActivated(), true, this->attributes)),
        latticeResolution(new Variant(CrashDeformComponent::AttrLatticeResolution(), Ogre::Vector3(6.0f, 4.0f, 8.0f), this->attributes)),
        impactRadius(new Variant(CrashDeformComponent::AttrImpactRadius(), 0.8f, this->attributes)),
        maxDentDepth(new Variant(CrashDeformComponent::AttrMaxDentDepth(), 0.35f, this->attributes)),
        minImpactSpeed(new Variant(CrashDeformComponent::AttrMinImpactSpeed(), 4.0f, this->attributes)),
        fullDentSpeed(new Variant(CrashDeformComponent::AttrFullDentSpeed(), 25.0f, this->attributes)),
        stiffnessFront(new Variant(CrashDeformComponent::AttrStiffnessFront(), 1.0f, this->attributes)),
        stiffnessRear(new Variant(CrashDeformComponent::AttrStiffnessRear(), 1.0f, this->attributes)),
        stiffnessSide(new Variant(CrashDeformComponent::AttrStiffnessSide(), 1.5f, this->attributes)),
        stiffnessRoof(new Variant(CrashDeformComponent::AttrStiffnessRoof(), 2.0f, this->attributes)),
        onDamageFunctionName(new Variant(CrashDeformComponent::AttrOnDamageFunctionName(), Ogre::String(""), this->attributes))
    {
        this->activated->setDescription("If activated, the mesh is replaced by a deformable copy at simulation start and can be dented by applyImpact and crushed by crushWithPlane/crushWithGameObject.");
        this->latticeResolution->setDescription("Number of lattice points along the local x, y and z axis of the mesh (each at least 2). More points = more local dents, but more work per impact. "
                                                "For a car facing local +z, e.g. 6 4 8. Applied at the next simulation start.");
        this->impactRadius->setDescription("Radius in meters around the contact point, in which the lattice is dented.");
        this->maxDentDepth->setDescription("Maximum depth in meters of a dent at one lattice point. Pressing (crush) is not limited by this.");
        this->minImpactSpeed->setDescription("Impacts with a lower contact speed do not dent the body.");
        this->fullDentSpeed->setDescription("At this contact speed and above, a dent gets the full Max Dent Depth (divided by the zone stiffness).");
        this->stiffnessFront->setDescription("Stiffness of the front zone (along the default direction of the game object). Higher = smaller dents.");
        this->stiffnessRear->setDescription("Stiffness of the rear zone. Higher = smaller dents.");
        this->stiffnessSide->setDescription("Stiffness of the left and right zone. Higher = smaller dents.");
        this->stiffnessRoof->setDescription("Stiffness of the roof zone. Higher = smaller dents.");
        this->onDamageFunctionName->setDescription("Optional lua function, called after an impact dented the body: onDamage(zoneName, hitDamage, totalDamage). "
                                                   "zoneName is 'Front', 'Rear', 'Left', 'Right' or 'Roof', hitDamage and totalDamage are 0 .. 1.");

        this->impactRadius->setConstraints(0.05f, 10.0f);
        this->maxDentDepth->setConstraints(0.01f, 5.0f);
        this->minImpactSpeed->setConstraints(0.0f, 500.0f);
        this->fullDentSpeed->setConstraints(0.1f, 500.0f);
        this->stiffnessFront->setConstraints(0.05f, 100.0f);
        this->stiffnessRear->setConstraints(0.05f, 100.0f);
        this->stiffnessSide->setConstraints(0.05f, 100.0f);
        this->stiffnessRoof->setConstraints(0.05f, 100.0f);
    }

    CrashDeformComponent::~CrashDeformComponent(void)
    {
    }

    const Ogre::String& CrashDeformComponent::getName() const
    {
        return this->name;
    }

    void CrashDeformComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<CrashDeformComponent>(CrashDeformComponent::getStaticClassId(), CrashDeformComponent::getStaticClassName());
    }

    void CrashDeformComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool CrashDeformComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CrashDeformComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CrashDeformComponent::AttrLatticeResolution())
        {
            this->latticeResolution->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CrashDeformComponent::AttrImpactRadius())
        {
            this->impactRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.8f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CrashDeformComponent::AttrMaxDentDepth())
        {
            this->maxDentDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.35f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CrashDeformComponent::AttrMinImpactSpeed())
        {
            this->minImpactSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 4.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CrashDeformComponent::AttrFullDentSpeed())
        {
            this->fullDentSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 25.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CrashDeformComponent::AttrStiffnessFront())
        {
            this->stiffnessFront->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CrashDeformComponent::AttrStiffnessRear())
        {
            this->stiffnessRear->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CrashDeformComponent::AttrStiffnessSide())
        {
            this->stiffnessSide->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CrashDeformComponent::AttrStiffnessRoof())
        {
            this->stiffnessRoof->setValue(XMLConverter::getAttribReal(propertyElement, "data", 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CrashDeformComponent::AttrOnDamageFunctionName())
        {
            this->setOnDamageFunctionName(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr CrashDeformComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CrashDeformComponentPtr clonedCompPtr(boost::make_shared<CrashDeformComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setLatticeResolution(this->latticeResolution->getVector3());
        clonedCompPtr->setImpactRadius(this->impactRadius->getReal());
        clonedCompPtr->setMaxDentDepth(this->maxDentDepth->getReal());
        clonedCompPtr->setMinImpactSpeed(this->minImpactSpeed->getReal());
        clonedCompPtr->setFullDentSpeed(this->fullDentSpeed->getReal());
        clonedCompPtr->setStiffnessFront(this->stiffnessFront->getReal());
        clonedCompPtr->setStiffnessRear(this->stiffnessRear->getReal());
        clonedCompPtr->setStiffnessSide(this->stiffnessSide->getReal());
        clonedCompPtr->setStiffnessRoof(this->stiffnessRoof->getReal());
        clonedCompPtr->setOnDamageFunctionName(this->onDamageFunctionName->getString());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool CrashDeformComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CrashDeformComponent] Init component for game object: " + this->gameObjectPtr->getName());
        return true;
    }

    bool CrashDeformComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->pendingImpacts.clear();

        if (true == this->activated->getBool())
        {
            if (false == this->createDeformMesh())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CrashDeformComponent] Could not create the deformable mesh for game object: " + this->gameObjectPtr->getName());
            }
        }

        return true;
    }

    bool CrashDeformComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->pendingImpacts.clear();
        this->destroyDeformMesh();

        return true;
    }

    bool CrashDeformComponent::onCloned(void)
    {
        return true;
    }

    void CrashDeformComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->destroyDeformMesh();
    }

    void CrashDeformComponent::onOtherComponentRemoved(unsigned int index)
    {
    }

    void CrashDeformComponent::onOtherComponentAdded(unsigned int index)
    {
    }

    void CrashDeformComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || false == this->deformMeshCreated || false == this->activated->getBool())
        {
            return;
        }

        if (false == this->pendingImpacts.empty())
        {
            this->processPendingImpacts();
        }

        if (true == this->latticeDirty)
        {
            this->latticeDirty = false;
            this->deformVertices();
            this->uploadVertices();
        }
    }

    void CrashDeformComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (CrashDeformComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (CrashDeformComponent::AttrLatticeResolution() == attribute->getName())
        {
            this->setLatticeResolution(attribute->getVector3());
        }
        else if (CrashDeformComponent::AttrImpactRadius() == attribute->getName())
        {
            this->setImpactRadius(attribute->getReal());
        }
        else if (CrashDeformComponent::AttrMaxDentDepth() == attribute->getName())
        {
            this->setMaxDentDepth(attribute->getReal());
        }
        else if (CrashDeformComponent::AttrMinImpactSpeed() == attribute->getName())
        {
            this->setMinImpactSpeed(attribute->getReal());
        }
        else if (CrashDeformComponent::AttrFullDentSpeed() == attribute->getName())
        {
            this->setFullDentSpeed(attribute->getReal());
        }
        else if (CrashDeformComponent::AttrStiffnessFront() == attribute->getName())
        {
            this->setStiffnessFront(attribute->getReal());
        }
        else if (CrashDeformComponent::AttrStiffnessRear() == attribute->getName())
        {
            this->setStiffnessRear(attribute->getReal());
        }
        else if (CrashDeformComponent::AttrStiffnessSide() == attribute->getName())
        {
            this->setStiffnessSide(attribute->getReal());
        }
        else if (CrashDeformComponent::AttrStiffnessRoof() == attribute->getName())
        {
            this->setStiffnessRoof(attribute->getReal());
        }
        else if (CrashDeformComponent::AttrOnDamageFunctionName() == attribute->getName())
        {
            this->setOnDamageFunctionName(attribute->getString());
        }
    }

    void CrashDeformComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, CrashDeformComponent::AttrActivated())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, CrashDeformComponent::AttrLatticeResolution())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->latticeResolution->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, CrashDeformComponent::AttrImpactRadius())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->impactRadius->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, CrashDeformComponent::AttrMaxDentDepth())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxDentDepth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, CrashDeformComponent::AttrMinImpactSpeed())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->minImpactSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, CrashDeformComponent::AttrFullDentSpeed())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fullDentSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, CrashDeformComponent::AttrStiffnessFront())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->stiffnessFront->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, CrashDeformComponent::AttrStiffnessRear())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->stiffnessRear->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, CrashDeformComponent::AttrStiffnessSide())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->stiffnessSide->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, CrashDeformComponent::AttrStiffnessRoof())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->stiffnessRoof->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, CrashDeformComponent::AttrOnDamageFunctionName())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->onDamageFunctionName->getString())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CrashDeformComponent::getClassName(void) const
    {
        return "CrashDeformComponent";
    }

    Ogre::String CrashDeformComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void CrashDeformComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
    }

    bool CrashDeformComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void CrashDeformComponent::setLatticeResolution(const Ogre::Vector3& latticeResolution)
    {
        Ogre::Vector3 resolution = latticeResolution;
        resolution.x = Ogre::Math::Clamp(Ogre::Math::Floor(resolution.x), 2.0f, 32.0f);
        resolution.y = Ogre::Math::Clamp(Ogre::Math::Floor(resolution.y), 2.0f, 32.0f);
        resolution.z = Ogre::Math::Clamp(Ogre::Math::Floor(resolution.z), 2.0f, 32.0f);
        this->latticeResolution->setValue(resolution);
    }

    Ogre::Vector3 CrashDeformComponent::getLatticeResolution(void) const
    {
        return this->latticeResolution->getVector3();
    }

    void CrashDeformComponent::setImpactRadius(Ogre::Real impactRadius)
    {
        this->impactRadius->setValue(impactRadius);
    }

    Ogre::Real CrashDeformComponent::getImpactRadius(void) const
    {
        return this->impactRadius->getReal();
    }

    void CrashDeformComponent::setMaxDentDepth(Ogre::Real maxDentDepth)
    {
        this->maxDentDepth->setValue(maxDentDepth);
    }

    Ogre::Real CrashDeformComponent::getMaxDentDepth(void) const
    {
        return this->maxDentDepth->getReal();
    }

    void CrashDeformComponent::setMinImpactSpeed(Ogre::Real minImpactSpeed)
    {
        this->minImpactSpeed->setValue(minImpactSpeed);
    }

    Ogre::Real CrashDeformComponent::getMinImpactSpeed(void) const
    {
        return this->minImpactSpeed->getReal();
    }

    void CrashDeformComponent::setFullDentSpeed(Ogre::Real fullDentSpeed)
    {
        this->fullDentSpeed->setValue(fullDentSpeed);
    }

    Ogre::Real CrashDeformComponent::getFullDentSpeed(void) const
    {
        return this->fullDentSpeed->getReal();
    }

    void CrashDeformComponent::setStiffnessFront(Ogre::Real stiffness)
    {
        this->stiffnessFront->setValue(stiffness);
    }

    Ogre::Real CrashDeformComponent::getStiffnessFront(void) const
    {
        return this->stiffnessFront->getReal();
    }

    void CrashDeformComponent::setStiffnessRear(Ogre::Real stiffness)
    {
        this->stiffnessRear->setValue(stiffness);
    }

    Ogre::Real CrashDeformComponent::getStiffnessRear(void) const
    {
        return this->stiffnessRear->getReal();
    }

    void CrashDeformComponent::setStiffnessSide(Ogre::Real stiffness)
    {
        this->stiffnessSide->setValue(stiffness);
    }

    Ogre::Real CrashDeformComponent::getStiffnessSide(void) const
    {
        return this->stiffnessSide->getReal();
    }

    void CrashDeformComponent::setStiffnessRoof(Ogre::Real stiffness)
    {
        this->stiffnessRoof->setValue(stiffness);
    }

    Ogre::Real CrashDeformComponent::getStiffnessRoof(void) const
    {
        return this->stiffnessRoof->getReal();
    }

    void CrashDeformComponent::setOnDamageFunctionName(const Ogre::String& onDamageFunctionName)
    {
        this->onDamageFunctionName->setValue(onDamageFunctionName);
        if (false == onDamageFunctionName.empty())
        {
            this->onDamageFunctionName->addUserData(GameObject::AttrActionGenerateLuaFunction(), onDamageFunctionName + "(zoneName, hitDamage, totalDamage)");
        }
    }

    Ogre::String CrashDeformComponent::getOnDamageFunctionName(void) const
    {
        return this->onDamageFunctionName->getString();
    }

    void CrashDeformComponent::applyImpact(const Ogre::Vector3& worldPosition, const Ogre::Vector3& worldNormal, Ogre::Real impactSpeed)
    {
        if (false == this->deformMeshCreated || false == this->activated->getBool())
        {
            return;
        }

        // A crash produces many contact points in the same frame, only a few are needed for the dent shape
        if (this->pendingImpacts.size() >= 16)
        {
            return;
        }

        PendingImpact pendingImpact;
        pendingImpact.localPosition = this->worldToLocalPosition(worldPosition);
        pendingImpact.localNormal = this->worldToLocalNormal(worldNormal);
        pendingImpact.impactSpeed = Ogre::Math::Abs(impactSpeed);
        this->pendingImpacts.emplace_back(pendingImpact);
    }

    void CrashDeformComponent::crushWithPlane(const Ogre::Vector3& worldPoint, const Ogre::Vector3& worldNormal)
    {
        if (false == this->deformMeshCreated || false == this->activated->getBool())
        {
            return;
        }

        const Ogre::Vector3 localPoint = this->worldToLocalPosition(worldPoint);
        Ogre::Vector3 localNormal = this->worldToLocalNormal(worldNormal);

        // The normal must point into the body
        if (localNormal.dotProduct(this->meshCenter - localPoint) < 0.0f)
        {
            localNormal = -localNormal;
        }

        bool changed = false;
        for (int iz = 0; iz < this->latticeCountZ; ++iz)
        {
            for (int iy = 0; iy < this->latticeCountY; ++iy)
            {
                for (int ix = 0; ix < this->latticeCountX; ++ix)
                {
                    const size_t index = this->getLatticeIndex(ix, iy, iz);
                    const Ogre::Vector3 currentPosition = this->getLatticeRestPosition(ix, iy, iz) + this->dentOffsets[index] + this->crushOffsets[index];
                    const Ogre::Real signedDistance = localNormal.dotProduct(currentPosition - localPoint);
                    if (signedDistance < -0.0001f)
                    {
                        this->crushOffsets[index] -= localNormal * signedDistance;
                        changed = true;
                    }
                }
            }
        }

        if (true == changed)
        {
            this->latticeDirty = true;
        }
    }

    void CrashDeformComponent::crushWithGameObject(GameObject* otherGameObject)
    {
        if (nullptr == otherGameObject || false == this->deformMeshCreated || false == this->activated->getBool())
        {
            return;
        }

        Ogre::Item* otherItem = otherGameObject->getMovableObject<Ogre::Item>();
        if (nullptr == otherItem)
        {
            return;
        }

        // Mesh bounding box is CPU side meta data, no GPU access
        const Ogre::Aabb otherAabb = otherItem->getMesh()->getAabb();
        const Ogre::Vector3 otherPosition = otherGameObject->getPosition();
        const Ogre::Quaternion otherOrientation = otherGameObject->getOrientation();
        const Ogre::Vector3 otherScale = otherGameObject->getScale();

        const Ogre::Vector3 otherCenter = otherPosition + otherOrientation * (otherAabb.mCenter * otherScale);
        Ogre::Vector3 directionToThis = this->gameObjectPtr->getPosition() - otherCenter;
        if (directionToThis.squaredLength() < 0.000001f)
        {
            return;
        }
        directionToThis.normalise();

        // The face of the other box which looks at this body
        const Ogre::Vector3 axes[3] = {otherOrientation.xAxis(), otherOrientation.yAxis(), otherOrientation.zAxis()};
        const Ogre::Real halfExtents[3] = {otherAabb.mHalfSize.x * Ogre::Math::Abs(otherScale.x), otherAabb.mHalfSize.y * Ogre::Math::Abs(otherScale.y), otherAabb.mHalfSize.z * Ogre::Math::Abs(otherScale.z)};

        // A press plate or wall is a flat box, so its thinnest axis is the pressing direction. Choosing the axis by the direction from the
        // box center to this body fails for tall walls: a wall center above the car makes the vertical axis win and the bottom face then
        // flattens the whole car to the floor. Only for box like shapes without a clearly thinnest axis the direction decides.
        int thinnestAxis = 0;
        for (int i = 1; i < 3; ++i)
        {
            if (halfExtents[i] < halfExtents[thinnestAxis])
            {
                thinnestAxis = i;
            }
        }
        Ogre::Real secondExtent = std::numeric_limits<Ogre::Real>::max();
        for (int i = 0; i < 3; ++i)
        {
            if (i != thinnestAxis && halfExtents[i] < secondExtent)
            {
                secondExtent = halfExtents[i];
            }
        }

        int bestAxis = 0;
        Ogre::Real bestDot = 0.0f;
        if (halfExtents[thinnestAxis] < 0.5f * secondExtent)
        {
            bestAxis = thinnestAxis;
            bestDot = axes[bestAxis].dotProduct(directionToThis);
        }
        else
        {
            for (int i = 0; i < 3; ++i)
            {
                const Ogre::Real dot = axes[i].dotProduct(directionToThis);
                if (Ogre::Math::Abs(dot) > Ogre::Math::Abs(bestDot))
                {
                    bestDot = dot;
                    bestAxis = i;
                }
            }
        }

        const Ogre::Vector3 faceNormal = (bestDot >= 0.0f) ? axes[bestAxis] : -axes[bestAxis];
        const Ogre::Vector3 facePoint = otherCenter + faceNormal * halfExtents[bestAxis];

        // faceNormal points from the press towards this body, which is "into the body" for the plane
        const Ogre::Vector3 localPoint = this->worldToLocalPosition(facePoint);
        const Ogre::Vector3 localNormal = this->worldToLocalNormal(faceNormal);

        bool changed = false;
        for (int iz = 0; iz < this->latticeCountZ; ++iz)
        {
            for (int iy = 0; iy < this->latticeCountY; ++iy)
            {
                for (int ix = 0; ix < this->latticeCountX; ++ix)
                {
                    const size_t index = this->getLatticeIndex(ix, iy, iz);
                    const Ogre::Vector3 currentPosition = this->getLatticeRestPosition(ix, iy, iz) + this->dentOffsets[index] + this->crushOffsets[index];
                    const Ogre::Real signedDistance = localNormal.dotProduct(currentPosition - localPoint);
                    if (signedDistance < -0.0001f)
                    {
                        this->crushOffsets[index] -= localNormal * signedDistance;
                        changed = true;
                    }
                }
            }
        }

        if (true == changed)
        {
            this->latticeDirty = true;
        }
    }

    Ogre::Real CrashDeformComponent::getDamage(void) const
    {
        if (true == this->dentOffsets.empty())
        {
            return 0.0f;
        }

        const Ogre::Real maxDentLocal = std::max(this->maxDentDepth->getReal() / this->getAverageScale(), 0.0001f);
        Ogre::Real sum = 0.0f;
        for (size_t i = 0; i < this->dentOffsets.size(); ++i)
        {
            sum += std::min(1.0f, (this->dentOffsets[i] + this->crushOffsets[i]).length() / maxDentLocal);
        }
        return sum / static_cast<Ogre::Real>(this->dentOffsets.size());
    }

    Ogre::Real CrashDeformComponent::getZoneDamage(const Ogre::String& zoneName) const
    {
        Zone zone = Zone::COUNT;
        for (unsigned char i = 0; i < static_cast<unsigned char>(Zone::COUNT); ++i)
        {
            if (this->getZoneName(static_cast<Zone>(i)) == zoneName)
            {
                zone = static_cast<Zone>(i);
                break;
            }
        }

        if (Zone::COUNT == zone || true == this->dentOffsets.empty())
        {
            return 0.0f;
        }

        const Ogre::Real maxDentLocal = std::max(this->maxDentDepth->getReal() / this->getAverageScale(), 0.0001f);
        Ogre::Real sum = 0.0f;
        size_t count = 0;
        for (size_t i = 0; i < this->dentOffsets.size(); ++i)
        {
            if (this->latticeZones[i] == zone)
            {
                sum += std::min(1.0f, (this->dentOffsets[i] + this->crushOffsets[i]).length() / maxDentLocal);
                ++count;
            }
        }
        return (count > 0) ? sum / static_cast<Ogre::Real>(count) : 0.0f;
    }

    void CrashDeformComponent::repair(void)
    {
        if (false == this->deformMeshCreated)
        {
            return;
        }

        std::fill(this->dentOffsets.begin(), this->dentOffsets.end(), Ogre::Vector3::ZERO);
        std::fill(this->crushOffsets.begin(), this->crushOffsets.end(), Ogre::Vector3::ZERO);
        this->pendingImpacts.clear();
        this->latticeDirty = true;
    }

    bool CrashDeformComponent::createDeformMesh(void)
    {
        if (true == this->deformMeshCreated)
        {
            return true;
        }

        Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr == item)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CrashDeformComponent] Game object has no item: " + this->gameObjectPtr->getName());
            return false;
        }

        bool success = false;

        GraphicsModule::RenderCommand renderCommand = [this, item, &success]()
        {
            try
            {
                success = this->extractMeshData(item) && this->createBuffers(item);
            }
            catch (const Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CrashDeformComponent] Creating the deformable mesh failed: " + e.getDescription());
                success = false;
            }

            if (false == success)
            {
                if (nullptr != this->deformItem)
                {
                    this->gameObjectPtr->getSceneManager()->destroyItem(this->deformItem);
                    this->deformItem = nullptr;
                }
                if (this->deformMesh)
                {
                    Ogre::MeshManager::getSingleton().remove(this->deformMesh);
                    this->deformMesh.reset();
                }
                this->subMeshDataList.clear();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CrashDeformComponent::createDeformMesh");

        if (false == success)
        {
            return false;
        }

        Ogre::MovableObject* oldMovableObject = nullptr;
        this->gameObjectPtr->swapMovableObject(this->deformItem, oldMovableObject);
        this->originalItem = static_cast<Ogre::Item*>(oldMovableObject);

        this->buildLattice();

        this->deformMeshCreated = true;
        this->latticeDirty = false;

        return true;
    }

    void CrashDeformComponent::destroyDeformMesh(void)
    {
        if (false == this->deformMeshCreated)
        {
            return;
        }

        this->deformMeshCreated = false;

        // Destroys the deformable item and attaches the original one again
        if (nullptr != this->originalItem)
        {
            this->gameObjectPtr->restoreMovableObject(this->originalItem, true);
        }
        this->originalItem = nullptr;
        this->deformItem = nullptr;

        // Queued after all pending uploads, so no upload can touch a destroyed buffer
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            for (SubMeshData& subMeshData : this->subMeshDataList)
            {
                subMeshData.vertexBuffer = nullptr;
            }
            this->subMeshDataList.clear();

            // Removing the mesh destroys its vaos and buffers
            if (this->deformMesh)
            {
                Ogre::MeshManager::getSingleton().remove(this->deformMesh);
                this->deformMesh.reset();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CrashDeformComponent::destroyDeformMesh");

        this->restPositions.clear();
        this->restNormals.clear();
        this->restTangents.clear();
        this->uvCoordinates.clear();
        this->positions.clear();
        this->normals.clear();
        this->tangents.clear();
        this->vertexBindings.clear();
        this->dentOffsets.clear();
        this->crushOffsets.clear();
        this->latticeZones.clear();
        this->pendingImpacts.clear();
        this->latticeDirty = false;
    }

    bool CrashDeformComponent::extractMeshData(Ogre::Item* item)
    {
        Ogre::MeshPtr mesh = item->getMesh();
        if (!mesh)
        {
            return false;
        }

        this->restPositions.clear();
        this->restNormals.clear();
        this->restTangents.clear();
        this->uvCoordinates.clear();
        this->subMeshDataList.clear();

        // Finds the type of a vertex element, returns false if the vao does not have it
        auto findElement = [](Ogre::VertexArrayObject* vao, Ogre::VertexElementSemantic semantic, Ogre::VertexElementType& outType) -> bool
        {
            for (const Ogre::VertexBufferPacked* vertexBuffer : vao->getVertexBuffers())
            {
                for (const Ogre::VertexElement2& element : vertexBuffer->getVertexElements())
                {
                    if (element.mSemantic == semantic)
                    {
                        outType = element.mType;
                        return true;
                    }
                }
            }
            return false;
        };

        const unsigned int numSubMeshes = static_cast<unsigned int>(mesh->getNumSubMeshes());
        for (unsigned int subMeshIndex = 0; subMeshIndex < numSubMeshes; ++subMeshIndex)
        {
            Ogre::SubMesh* subMesh = mesh->getSubMesh(subMeshIndex);
            if (true == subMesh->mVao[Ogre::VpNormal].empty())
            {
                continue;
            }

            Ogre::VertexArrayObject* vao = subMesh->mVao[Ogre::VpNormal][0];
            Ogre::IndexBufferPacked* indexBuffer = vao->getIndexBuffer();
            if (true == vao->getVertexBuffers().empty() || nullptr == indexBuffer || 0 == indexBuffer->getNumElements())
            {
                continue;
            }

            Ogre::VertexElementType positionType = Ogre::VET_FLOAT3;
            Ogre::VertexElementType normalType = Ogre::VET_FLOAT3;
            Ogre::VertexElementType tangentType = Ogre::VET_FLOAT4;
            Ogre::VertexElementType uvType = Ogre::VET_FLOAT2;

            if (false == findElement(vao, Ogre::VES_POSITION, positionType))
            {
                continue;
            }
            const bool hasNormal = findElement(vao, Ogre::VES_NORMAL, normalType);
            const bool isQTangent = hasNormal && Ogre::VET_SHORT4_SNORM == normalType;
            const bool hasSeparateTangent = false == isQTangent && findElement(vao, Ogre::VES_TANGENT, tangentType);
            const bool hasUv = findElement(vao, Ogre::VES_TEXTURE_COORDINATES, uvType);

            Ogre::VertexArrayObject::ReadRequestsVec requests;
            requests.push_back(Ogre::VertexArrayObject::ReadRequests(Ogre::VES_POSITION));
            const size_t normalRequest = hasNormal ? requests.size() : 0;
            if (true == hasNormal)
            {
                requests.push_back(Ogre::VertexArrayObject::ReadRequests(Ogre::VES_NORMAL));
            }
            const size_t tangentRequest = hasSeparateTangent ? requests.size() : 0;
            if (true == hasSeparateTangent)
            {
                requests.push_back(Ogre::VertexArrayObject::ReadRequests(Ogre::VES_TANGENT));
            }
            const size_t uvRequest = hasUv ? requests.size() : 0;
            if (true == hasUv)
            {
                requests.push_back(Ogre::VertexArrayObject::ReadRequests(Ogre::VES_TEXTURE_COORDINATES));
            }

            vao->readRequests(requests);
            vao->mapAsyncTickets(requests);

            const size_t subMeshVertexCount = requests[0].vertexBuffer->getNumElements();
            const size_t vertexOffset = this->restPositions.size();

            for (size_t i = 0; i < subMeshVertexCount; ++i)
            {
                Ogre::Vector3 position;
                if (Ogre::VET_HALF4 == requests[0].type)
                {
                    const Ogre::uint16* data = reinterpret_cast<const Ogre::uint16*>(requests[0].data);
                    position = Ogre::Vector3(Ogre::Bitwise::halfToFloat(data[0]), Ogre::Bitwise::halfToFloat(data[1]), Ogre::Bitwise::halfToFloat(data[2]));
                }
                else
                {
                    const float* data = reinterpret_cast<const float*>(requests[0].data);
                    position = Ogre::Vector3(data[0], data[1], data[2]);
                }

                Ogre::Vector3 normal = Ogre::Vector3::UNIT_Y;
                Ogre::Vector4 tangent(1.0f, 0.0f, 0.0f, 1.0f);
                if (true == hasNormal)
                {
                    if (true == isQTangent)
                    {
                        const Ogre::int16* data = reinterpret_cast<const Ogre::int16*>(requests[normalRequest].data);
                        Ogre::Quaternion qTangent(static_cast<Ogre::Real>(data[3]) / 32767.0f, static_cast<Ogre::Real>(data[0]) / 32767.0f, static_cast<Ogre::Real>(data[1]) / 32767.0f, static_cast<Ogre::Real>(data[2]) / 32767.0f);
                        const Ogre::Real reflection = (qTangent.w < 0.0f) ? -1.0f : 1.0f;
                        qTangent.normalise();
                        normal = qTangent.xAxis();
                        const Ogre::Vector3 tangentAxis = qTangent.yAxis();
                        tangent = Ogre::Vector4(tangentAxis.x, tangentAxis.y, tangentAxis.z, reflection);
                    }
                    else if (Ogre::VET_HALF4 == requests[normalRequest].type)
                    {
                        const Ogre::uint16* data = reinterpret_cast<const Ogre::uint16*>(requests[normalRequest].data);
                        normal = Ogre::Vector3(Ogre::Bitwise::halfToFloat(data[0]), Ogre::Bitwise::halfToFloat(data[1]), Ogre::Bitwise::halfToFloat(data[2]));
                    }
                    else
                    {
                        const float* data = reinterpret_cast<const float*>(requests[normalRequest].data);
                        normal = Ogre::Vector3(data[0], data[1], data[2]);
                    }
                }

                if (true == hasSeparateTangent)
                {
                    if (Ogre::VET_HALF4 == requests[tangentRequest].type)
                    {
                        const Ogre::uint16* data = reinterpret_cast<const Ogre::uint16*>(requests[tangentRequest].data);
                        tangent = Ogre::Vector4(Ogre::Bitwise::halfToFloat(data[0]), Ogre::Bitwise::halfToFloat(data[1]), Ogre::Bitwise::halfToFloat(data[2]), Ogre::Bitwise::halfToFloat(data[3]));
                    }
                    else if (Ogre::VET_FLOAT4 == requests[tangentRequest].type)
                    {
                        const float* data = reinterpret_cast<const float*>(requests[tangentRequest].data);
                        tangent = Ogre::Vector4(data[0], data[1], data[2], data[3]);
                    }
                    else
                    {
                        const float* data = reinterpret_cast<const float*>(requests[tangentRequest].data);
                        tangent = Ogre::Vector4(data[0], data[1], data[2], 1.0f);
                    }
                }

                Ogre::Vector2 uv = Ogre::Vector2::ZERO;
                if (true == hasUv)
                {
                    if (Ogre::VET_HALF2 == requests[uvRequest].type)
                    {
                        const Ogre::uint16* data = reinterpret_cast<const Ogre::uint16*>(requests[uvRequest].data);
                        uv = Ogre::Vector2(Ogre::Bitwise::halfToFloat(data[0]), Ogre::Bitwise::halfToFloat(data[1]));
                    }
                    else
                    {
                        const float* data = reinterpret_cast<const float*>(requests[uvRequest].data);
                        uv = Ogre::Vector2(data[0], data[1]);
                    }
                }

                this->restPositions.emplace_back(position);
                this->restNormals.emplace_back(normal.normalisedCopy());
                this->restTangents.emplace_back(tangent);
                this->uvCoordinates.emplace_back(uv);

                for (Ogre::VertexArrayObject::ReadRequests& request : requests)
                {
                    request.data += request.vertexBuffer->getBytesPerElement();
                }
            }

            vao->unmapAsyncTickets(requests);

            SubMeshData subMeshData;
            subMeshData.originalSubMeshIndex = subMeshIndex;
            subMeshData.vertexOffset = vertexOffset;
            subMeshData.vertexCount = subMeshVertexCount;
            subMeshData.hasTangent = isQTangent || hasSeparateTangent;

            // Indices stay local to the submesh
            const size_t indexCount = indexBuffer->getNumElements();
            const bool indices32 = Ogre::IndexBufferPacked::IT_32BIT == indexBuffer->getIndexType();
            subMeshData.localIndices.resize(indexCount);

            const void* shadowData = indexBuffer->getShadowCopy();
            Ogre::AsyncTicketPtr asyncTicket;
            const bool useAsyncTicket = nullptr == shadowData;
            if (true == useAsyncTicket)
            {
                asyncTicket = indexBuffer->readRequest(0, indexCount);
                shadowData = asyncTicket->map();
            }

            if (true == indices32)
            {
                const Ogre::uint32* indexData = reinterpret_cast<const Ogre::uint32*>(shadowData);
                for (size_t i = 0; i < indexCount; ++i)
                {
                    subMeshData.localIndices[i] = indexData[i];
                }
            }
            else
            {
                const Ogre::uint16* indexData = reinterpret_cast<const Ogre::uint16*>(shadowData);
                for (size_t i = 0; i < indexCount; ++i)
                {
                    subMeshData.localIndices[i] = static_cast<Ogre::uint32>(indexData[i]);
                }
            }

            if (true == useAsyncTicket)
            {
                asyncTicket->unmap();
            }

            this->subMeshDataList.emplace_back(std::move(subMeshData));
        }

        if (true == this->restPositions.empty())
        {
            return false;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CrashDeformComponent] Extracted " + Ogre::StringConverter::toString(this->restPositions.size()) + " vertices in " +
                                                                               Ogre::StringConverter::toString(this->subMeshDataList.size()) + " submesh(es) for game object: " + this->gameObjectPtr->getName());

        return true;
    }

    void CrashDeformComponent::generateTangents(const SubMeshData& subMeshData)
    {
        const size_t vertexOffset = subMeshData.vertexOffset;
        std::vector<Ogre::Vector3> tangentSum(subMeshData.vertexCount, Ogre::Vector3::ZERO);
        std::vector<Ogre::Vector3> bitangentSum(subMeshData.vertexCount, Ogre::Vector3::ZERO);

        for (size_t i = 0; i + 2 < subMeshData.localIndices.size(); i += 3)
        {
            const Ogre::uint32 i0 = subMeshData.localIndices[i];
            const Ogre::uint32 i1 = subMeshData.localIndices[i + 1];
            const Ogre::uint32 i2 = subMeshData.localIndices[i + 2];
            if (i0 >= subMeshData.vertexCount || i1 >= subMeshData.vertexCount || i2 >= subMeshData.vertexCount)
            {
                continue;
            }

            const Ogre::Vector3 edge1 = this->restPositions[vertexOffset + i1] - this->restPositions[vertexOffset + i0];
            const Ogre::Vector3 edge2 = this->restPositions[vertexOffset + i2] - this->restPositions[vertexOffset + i0];
            const Ogre::Vector2 deltaUv1 = this->uvCoordinates[vertexOffset + i1] - this->uvCoordinates[vertexOffset + i0];
            const Ogre::Vector2 deltaUv2 = this->uvCoordinates[vertexOffset + i2] - this->uvCoordinates[vertexOffset + i0];

            const Ogre::Real determinant = deltaUv1.x * deltaUv2.y - deltaUv2.x * deltaUv1.y;
            if (Ogre::Math::Abs(determinant) < 0.0000001f)
            {
                continue;
            }
            const Ogre::Real inverse = 1.0f / determinant;
            const Ogre::Vector3 tangent = (edge1 * deltaUv2.y - edge2 * deltaUv1.y) * inverse;
            const Ogre::Vector3 bitangent = (edge2 * deltaUv1.x - edge1 * deltaUv2.x) * inverse;

            tangentSum[i0] += tangent;
            tangentSum[i1] += tangent;
            tangentSum[i2] += tangent;
            bitangentSum[i0] += bitangent;
            bitangentSum[i1] += bitangent;
            bitangentSum[i2] += bitangent;
        }

        for (size_t i = 0; i < subMeshData.vertexCount; ++i)
        {
            const Ogre::Vector3& normal = this->restNormals[vertexOffset + i];
            Ogre::Vector3 tangent = tangentSum[i] - normal * normal.dotProduct(tangentSum[i]);
            if (tangent.squaredLength() < 0.0000001f)
            {
                tangent = normal.perpendicular();
            }
            tangent.normalise();
            const Ogre::Real handedness = (normal.crossProduct(tangent).dotProduct(bitangentSum[i]) < 0.0f) ? -1.0f : 1.0f;
            this->restTangents[vertexOffset + i] = Ogre::Vector4(tangent.x, tangent.y, tangent.z, handedness);
        }
    }

    bool CrashDeformComponent::createBuffers(Ogre::Item* item)
    {
        Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

        const Ogre::String meshName = this->gameObjectPtr->getName() + "_CrashDeform_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());

        // A mesh with that name can be left over, if a former creation failed
        Ogre::ResourcePtr existingMesh = Ogre::MeshManager::getSingleton().getByName(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
        if (false == existingMesh.isNull())
        {
            Ogre::MeshManager::getSingleton().remove(existingMesh->getHandle());
        }

        this->deformMesh = Ogre::MeshManager::getSingleton().createManual(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, &NOWA::gDummyMeshLoader);
        this->deformMesh->_setVaoManager(vaoManager);

        for (SubMeshData& subMeshData : this->subMeshDataList)
        {
            // A normal map needs tangents, generate them if the mesh has none
            bool needsTangents = subMeshData.hasTangent;
            if (subMeshData.originalSubMeshIndex < item->getNumSubItems())
            {
                Ogre::HlmsPbsDatablock* pbsDatablock = dynamic_cast<Ogre::HlmsPbsDatablock*>(item->getSubItem(subMeshData.originalSubMeshIndex)->getDatablock());
                if (nullptr != pbsDatablock && nullptr != pbsDatablock->getTexture(Ogre::PBSM_NORMAL))
                {
                    needsTangents = true;
                }
            }
            if (true == needsTangents && false == subMeshData.hasTangent)
            {
                this->generateTangents(subMeshData);
            }
            subMeshData.hasTangent = needsTangents;
            subMeshData.floatsPerVertex = needsTangents ? 12 : 8;

            Ogre::VertexElement2Vec vertexElements;
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
            if (true == needsTangents)
            {
                vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
            }
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

            const size_t floatsPerVertex = subMeshData.floatsPerVertex;
            const size_t vertexDataSize = subMeshData.vertexCount * floatsPerVertex * sizeof(float);
            float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertexDataSize, Ogre::MEMCATEGORY_GEOMETRY));

            for (size_t i = 0; i < subMeshData.vertexCount; ++i)
            {
                const size_t globalIndex = subMeshData.vertexOffset + i;
                float* vertex = vertexData + i * floatsPerVertex;
                vertex[0] = this->restPositions[globalIndex].x;
                vertex[1] = this->restPositions[globalIndex].y;
                vertex[2] = this->restPositions[globalIndex].z;
                vertex[3] = this->restNormals[globalIndex].x;
                vertex[4] = this->restNormals[globalIndex].y;
                vertex[5] = this->restNormals[globalIndex].z;
                size_t next = 6;
                if (true == needsTangents)
                {
                    vertex[6] = this->restTangents[globalIndex].x;
                    vertex[7] = this->restTangents[globalIndex].y;
                    vertex[8] = this->restTangents[globalIndex].z;
                    vertex[9] = this->restTangents[globalIndex].w;
                    next = 10;
                }
                vertex[next] = this->uvCoordinates[globalIndex].x;
                vertex[next + 1] = this->uvCoordinates[globalIndex].y;
            }

            try
            {
                subMeshData.vertexBuffer = vaoManager->createVertexBuffer(vertexElements, subMeshData.vertexCount, Ogre::BT_DYNAMIC_DEFAULT, vertexData, false);
            }
            catch (const Ogre::Exception&)
            {
                OGRE_FREE_SIMD(vertexData, Ogre::MEMCATEGORY_GEOMETRY);
                throw;
            }
            OGRE_FREE_SIMD(vertexData, Ogre::MEMCATEGORY_GEOMETRY);

            // 16 bit indices where possible, 32 bit for big submeshes
            const size_t indexCount = subMeshData.localIndices.size();
            const bool use32BitIndices = subMeshData.vertexCount > 65535;
            Ogre::IndexBufferPacked* indexBuffer = nullptr;
            if (true == use32BitIndices)
            {
                Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(indexCount * sizeof(Ogre::uint32), Ogre::MEMCATEGORY_GEOMETRY));
                memcpy(indexData, subMeshData.localIndices.data(), indexCount * sizeof(Ogre::uint32));
                try
                {
                    indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, indexCount, Ogre::BT_IMMUTABLE, indexData, false);
                }
                catch (const Ogre::Exception&)
                {
                    OGRE_FREE_SIMD(indexData, Ogre::MEMCATEGORY_GEOMETRY);
                    throw;
                }
                OGRE_FREE_SIMD(indexData, Ogre::MEMCATEGORY_GEOMETRY);
            }
            else
            {
                Ogre::uint16* indexData = reinterpret_cast<Ogre::uint16*>(OGRE_MALLOC_SIMD(indexCount * sizeof(Ogre::uint16), Ogre::MEMCATEGORY_GEOMETRY));
                for (size_t i = 0; i < indexCount; ++i)
                {
                    indexData[i] = static_cast<Ogre::uint16>(subMeshData.localIndices[i]);
                }
                try
                {
                    indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_16BIT, indexCount, Ogre::BT_IMMUTABLE, indexData, false);
                }
                catch (const Ogre::Exception&)
                {
                    OGRE_FREE_SIMD(indexData, Ogre::MEMCATEGORY_GEOMETRY);
                    throw;
                }
                OGRE_FREE_SIMD(indexData, Ogre::MEMCATEGORY_GEOMETRY);
            }

            Ogre::VertexBufferPackedVec vertexBuffers;
            vertexBuffers.push_back(subMeshData.vertexBuffer);
            Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

            Ogre::SubMesh* subMesh = this->deformMesh->createSubMesh();
            subMesh->mVao[Ogre::VpNormal].push_back(vao);
            subMesh->mVao[Ogre::VpShadow].push_back(vao);
        }

        // Dents and crushes go inwards, so the original bounds still contain the deformed mesh. The bounds stay exactly the original ones,
        // because swapMovableObject derives the game object size and center offset from them.
        Ogre::Aabb bounds = item->getMesh()->getAabb();
        this->deformMesh->_setBounds(bounds, false);
        this->deformMesh->_setBoundingSphereRadius(bounds.getRadius());

        this->deformItem = this->gameObjectPtr->getSceneManager()->createItem(this->deformMesh, Ogre::SCENE_DYNAMIC);
        this->deformItem->setName(this->gameObjectPtr->getName() + "_CrashDeform");

        for (size_t i = 0; i < this->subMeshDataList.size() && i < this->deformItem->getNumSubItems(); ++i)
        {
            const unsigned int originalSubMeshIndex = this->subMeshDataList[i].originalSubMeshIndex;
            if (originalSubMeshIndex < item->getNumSubItems())
            {
                Ogre::HlmsDatablock* datablock = item->getSubItem(originalSubMeshIndex)->getDatablock();
                if (nullptr != datablock)
                {
                    this->deformItem->getSubItem(i)->setDatablock(datablock);
                }
            }
        }

        return true;
    }

    void CrashDeformComponent::buildLattice(void)
    {
        Ogre::Vector3 minimum(std::numeric_limits<Ogre::Real>::max());
        Ogre::Vector3 maximum(-std::numeric_limits<Ogre::Real>::max());
        for (const Ogre::Vector3& position : this->restPositions)
        {
            minimum.makeFloor(position);
            maximum.makeCeil(position);
        }

        this->meshCenter = (minimum + maximum) * 0.5f;
        this->meshHalfSize = (maximum - minimum) * 0.5f;
        this->meshHalfSize.makeCeil(Ogre::Vector3(0.001f, 0.001f, 0.001f));

        // A small margin, so that no vertex lies exactly on the outer lattice faces
        const Ogre::Vector3 margin = this->meshHalfSize * 0.02f;
        this->latticeMin = minimum - margin;
        const Ogre::Vector3 latticeSize = (maximum + margin) - this->latticeMin;

        const Ogre::Vector3 resolution = this->latticeResolution->getVector3();
        this->latticeCountX = std::max(2, static_cast<int>(resolution.x));
        this->latticeCountY = std::max(2, static_cast<int>(resolution.y));
        this->latticeCountZ = std::max(2, static_cast<int>(resolution.z));

        this->latticeCellSize = Ogre::Vector3(latticeSize.x / static_cast<Ogre::Real>(this->latticeCountX - 1), latticeSize.y / static_cast<Ogre::Real>(this->latticeCountY - 1), latticeSize.z / static_cast<Ogre::Real>(this->latticeCountZ - 1));

        // Forward and left of the body in mesh space, for the zones
        this->localForward = this->gameObjectPtr->getDefaultDirection();
        if (this->localForward.squaredLength() < 0.0001f)
        {
            this->localForward = Ogre::Vector3::UNIT_Z;
        }
        this->localForward.normalise();
        this->localLeft = Ogre::Vector3::UNIT_Y.crossProduct(this->localForward);
        if (this->localLeft.squaredLength() < 0.0001f)
        {
            this->localLeft = Ogre::Vector3::UNIT_X;
        }
        this->localLeft.normalise();

        const size_t latticePointCount = static_cast<size_t>(this->latticeCountX) * static_cast<size_t>(this->latticeCountY) * static_cast<size_t>(this->latticeCountZ);
        this->dentOffsets.assign(latticePointCount, Ogre::Vector3::ZERO);
        this->crushOffsets.assign(latticePointCount, Ogre::Vector3::ZERO);
        this->latticeZones.assign(latticePointCount, Zone::FRONT);

        for (int iz = 0; iz < this->latticeCountZ; ++iz)
        {
            for (int iy = 0; iy < this->latticeCountY; ++iy)
            {
                for (int ix = 0; ix < this->latticeCountX; ++ix)
                {
                    this->latticeZones[this->getLatticeIndex(ix, iy, iz)] = this->getZone(this->getLatticeRestPosition(ix, iy, iz));
                }
            }
        }

        this->vertexBindings.resize(this->restPositions.size());
        for (size_t i = 0; i < this->restPositions.size(); ++i)
        {
            const Ogre::Vector3 cellPosition = (this->restPositions[i] - this->latticeMin) / this->latticeCellSize;

            VertexBinding& binding = this->vertexBindings[i];
            binding.ix = Ogre::Math::Clamp(static_cast<int>(Ogre::Math::Floor(cellPosition.x)), 0, this->latticeCountX - 2);
            binding.iy = Ogre::Math::Clamp(static_cast<int>(Ogre::Math::Floor(cellPosition.y)), 0, this->latticeCountY - 2);
            binding.iz = Ogre::Math::Clamp(static_cast<int>(Ogre::Math::Floor(cellPosition.z)), 0, this->latticeCountZ - 2);
            binding.u = Ogre::Math::Clamp(cellPosition.x - static_cast<Ogre::Real>(binding.ix), 0.0f, 1.0f);
            binding.v = Ogre::Math::Clamp(cellPosition.y - static_cast<Ogre::Real>(binding.iy), 0.0f, 1.0f);
            binding.w = Ogre::Math::Clamp(cellPosition.z - static_cast<Ogre::Real>(binding.iz), 0.0f, 1.0f);
        }

        this->positions = this->restPositions;
        this->normals = this->restNormals;
        this->tangents = this->restTangents;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CrashDeformComponent] Lattice " + Ogre::StringConverter::toString(this->latticeCountX) + "x" + Ogre::StringConverter::toString(this->latticeCountY) + "x" +
                                                                               Ogre::StringConverter::toString(this->latticeCountZ) + " for game object: " + this->gameObjectPtr->getName());
    }

    void CrashDeformComponent::processPendingImpacts(void)
    {
        // Swapped out first, because the lua callback below may add new impacts
        std::vector<PendingImpact> impacts;
        impacts.swap(this->pendingImpacts);

        const Ogre::Real averageScale = this->getAverageScale();
        const Ogre::Real radiusLocal = std::max(this->impactRadius->getReal() / averageScale, 0.0001f);
        const Ogre::Real maxDentLocal = std::max(this->maxDentDepth->getReal() / averageScale, 0.0001f);
        const Ogre::Real speedRange = std::max(this->fullDentSpeed->getReal() - this->minImpactSpeed->getReal(), 0.001f);

        Ogre::Real strongestHit = 0.0f;
        Zone strongestZone = Zone::FRONT;

        for (const PendingImpact& impact : impacts)
        {
            const Ogre::Real speedFactor = Ogre::Math::Clamp((impact.impactSpeed - this->minImpactSpeed->getReal()) / speedRange, 0.0f, 1.0f);
            if (speedFactor <= 0.0f)
            {
                continue;
            }

            const Zone zone = this->getZone(impact.localPosition);
            const Ogre::Real stiffness = std::max(this->getZoneStiffness(zone), 0.05f);
            const Ogre::Real dentAmount = maxDentLocal * speedFactor / stiffness;

            // The dent goes into the body, whatever direction the contact normal has
            Ogre::Vector3 dentDirection = impact.localNormal;
            if (dentDirection.dotProduct(this->meshCenter - impact.localPosition) < 0.0f)
            {
                dentDirection = -dentDirection;
            }

            bool dented = false;
            for (int iz = 0; iz < this->latticeCountZ; ++iz)
            {
                for (int iy = 0; iy < this->latticeCountY; ++iy)
                {
                    for (int ix = 0; ix < this->latticeCountX; ++ix)
                    {
                        const size_t index = this->getLatticeIndex(ix, iy, iz);
                        const Ogre::Vector3 currentPosition = this->getLatticeRestPosition(ix, iy, iz) + this->dentOffsets[index] + this->crushOffsets[index];
                        const Ogre::Real distance = currentPosition.distance(impact.localPosition);
                        if (distance >= radiusLocal)
                        {
                            continue;
                        }

                        // Smooth falloff from the contact point to the impact radius
                        const Ogre::Real x = 1.0f - distance / radiusLocal;
                        const Ogre::Real weight = x * x * (3.0f - 2.0f * x);

                        Ogre::Vector3& dentOffset = this->dentOffsets[index];
                        dentOffset += dentDirection * (dentAmount * weight);
                        const Ogre::Real dentLength = dentOffset.length();
                        if (dentLength > maxDentLocal)
                        {
                            dentOffset *= maxDentLocal / dentLength;
                        }
                        dented = true;
                    }
                }
            }

            if (true == dented)
            {
                this->latticeDirty = true;
                const Ogre::Real hit = std::min(1.0f, speedFactor / stiffness);
                if (hit > strongestHit)
                {
                    strongestHit = hit;
                    strongestZone = zone;
                }
            }
        }

        if (strongestHit > 0.0f && false == this->onDamageFunctionName->getString().empty() && nullptr != this->gameObjectPtr->getLuaScript())
        {
            this->gameObjectPtr->getLuaScript()->callTableFunction(this->onDamageFunctionName->getString(), this->getZoneName(strongestZone), strongestHit, this->getDamage());
        }
    }

    void CrashDeformComponent::deformVertices(void)
    {
        // Total displacement per lattice point
        std::vector<Ogre::Vector3> offsets(this->dentOffsets.size());
        for (size_t i = 0; i < offsets.size(); ++i)
        {
            offsets[i] = this->dentOffsets[i] + this->crushOffsets[i];
        }

        const Ogre::Vector3 inverseCellSize(1.0f / this->latticeCellSize.x, 1.0f / this->latticeCellSize.y, 1.0f / this->latticeCellSize.z);

        for (size_t i = 0; i < this->restPositions.size(); ++i)
        {
            const VertexBinding& binding = this->vertexBindings[i];
            const Ogre::Real u = binding.u;
            const Ogre::Real v = binding.v;
            const Ogre::Real w = binding.w;

            const Ogre::Vector3& c000 = offsets[this->getLatticeIndex(binding.ix, binding.iy, binding.iz)];
            const Ogre::Vector3& c100 = offsets[this->getLatticeIndex(binding.ix + 1, binding.iy, binding.iz)];
            const Ogre::Vector3& c010 = offsets[this->getLatticeIndex(binding.ix, binding.iy + 1, binding.iz)];
            const Ogre::Vector3& c110 = offsets[this->getLatticeIndex(binding.ix + 1, binding.iy + 1, binding.iz)];
            const Ogre::Vector3& c001 = offsets[this->getLatticeIndex(binding.ix, binding.iy, binding.iz + 1)];
            const Ogre::Vector3& c101 = offsets[this->getLatticeIndex(binding.ix + 1, binding.iy, binding.iz + 1)];
            const Ogre::Vector3& c011 = offsets[this->getLatticeIndex(binding.ix, binding.iy + 1, binding.iz + 1)];
            const Ogre::Vector3& c111 = offsets[this->getLatticeIndex(binding.ix + 1, binding.iy + 1, binding.iz + 1)];

            const Ogre::Real u0 = 1.0f - u;
            const Ogre::Real v0 = 1.0f - v;
            const Ogre::Real w0 = 1.0f - w;

            // Trilinear displacement
            const Ogre::Vector3 displacement = c000 * (u0 * v0 * w0) + c100 * (u * v0 * w0) + c010 * (u0 * v * w0) + c110 * (u * v * w0) + c001 * (u0 * v0 * w) + c101 * (u * v0 * w) + c011 * (u0 * v * w) + c111 * (u * v * w);

            this->positions[i] = this->restPositions[i] + displacement;

            // Derivatives of the displacement in cell coordinates, giving the Jacobian of the deformation
            const Ogre::Vector3 dDu = (c100 - c000) * (v0 * w0) + (c110 - c010) * (v * w0) + (c101 - c001) * (v0 * w) + (c111 - c011) * (v * w);
            const Ogre::Vector3 dDv = (c010 - c000) * (u0 * w0) + (c110 - c100) * (u * w0) + (c011 - c001) * (u0 * w) + (c111 - c101) * (u * w);
            const Ogre::Vector3 dDw = (c001 - c000) * (u0 * v0) + (c101 - c100) * (u * v0) + (c011 - c010) * (u0 * v) + (c111 - c110) * (u * v);

            const Ogre::Vector3 axisX = Ogre::Vector3::UNIT_X + dDu * inverseCellSize.x;
            const Ogre::Vector3 axisY = Ogre::Vector3::UNIT_Y + dDv * inverseCellSize.y;
            const Ogre::Vector3 axisZ = Ogre::Vector3::UNIT_Z + dDw * inverseCellSize.z;

            // Normals transform with the inverse transpose of the Jacobian: proportional to the cofactor matrix
            const Ogre::Vector3 yz = axisY.crossProduct(axisZ);
            const Ogre::Vector3 zx = axisZ.crossProduct(axisX);
            const Ogre::Vector3 xy = axisX.crossProduct(axisY);
            const Ogre::Vector3& restNormal = this->restNormals[i];
            Ogre::Vector3 normal = yz * restNormal.x + zx * restNormal.y + xy * restNormal.z;
            if (axisX.dotProduct(yz) < 0.0f)
            {
                normal = -normal;
            }
            if (normal.squaredLength() > 0.00000001f)
            {
                normal.normalise();
            }
            else
            {
                normal = restNormal;
            }
            this->normals[i] = normal;

            // Tangents transform with the Jacobian, then are made perpendicular to the new normal
            const Ogre::Vector4& restTangent = this->restTangents[i];
            Ogre::Vector3 tangent = axisX * restTangent.x + axisY * restTangent.y + axisZ * restTangent.z;
            tangent -= normal * normal.dotProduct(tangent);
            if (tangent.squaredLength() > 0.00000001f)
            {
                tangent.normalise();
            }
            else
            {
                tangent = normal.perpendicular();
            }
            this->tangents[i] = Ogre::Vector4(tangent.x, tangent.y, tangent.z, restTangent.w);
        }
    }

    void CrashDeformComponent::uploadVertices(void)
    {
        for (const SubMeshData& subMeshData : this->subMeshDataList)
        {
            if (nullptr == subMeshData.vertexBuffer)
            {
                continue;
            }

            const size_t floatsPerVertex = subMeshData.floatsPerVertex;
            const size_t vertexCount = subMeshData.vertexCount;
            const bool hasTangent = subMeshData.hasTangent;

            // Copy of the data, so that the main thread can go on deforming while the render thread uploads
            auto vertexData = std::make_shared<std::vector<float>>(vertexCount * floatsPerVertex);
            float* destination = vertexData->data();

            for (size_t i = 0; i < vertexCount; ++i)
            {
                const size_t globalIndex = subMeshData.vertexOffset + i;
                float* vertex = destination + i * floatsPerVertex;
                vertex[0] = this->positions[globalIndex].x;
                vertex[1] = this->positions[globalIndex].y;
                vertex[2] = this->positions[globalIndex].z;
                vertex[3] = this->normals[globalIndex].x;
                vertex[4] = this->normals[globalIndex].y;
                vertex[5] = this->normals[globalIndex].z;
                size_t next = 6;
                if (true == hasTangent)
                {
                    vertex[6] = this->tangents[globalIndex].x;
                    vertex[7] = this->tangents[globalIndex].y;
                    vertex[8] = this->tangents[globalIndex].z;
                    vertex[9] = this->tangents[globalIndex].w;
                    next = 10;
                }
                vertex[next] = this->uvCoordinates[globalIndex].x;
                vertex[next + 1] = this->uvCoordinates[globalIndex].y;
            }

            Ogre::VertexBufferPacked* vertexBuffer = subMeshData.vertexBuffer;
            GraphicsModule::RenderCommand renderCommand = [vertexBuffer, vertexData, vertexCount]()
            {
                try
                {
                    vertexBuffer->upload(vertexData->data(), 0, vertexCount);
                }
                catch (const Ogre::Exception& e)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CrashDeformComponent] Vertex upload failed: " + e.getDescription());
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "CrashDeformComponent::uploadVertices");
        }
    }

    CrashDeformComponent::Zone CrashDeformComponent::getZone(const Ogre::Vector3& localPosition) const
    {
        const Ogre::Vector3 relative = localPosition - this->meshCenter;

        const Ogre::Vector3 absoluteForward(Ogre::Math::Abs(this->localForward.x), Ogre::Math::Abs(this->localForward.y), Ogre::Math::Abs(this->localForward.z));
        const Ogre::Vector3 absoluteLeft(Ogre::Math::Abs(this->localLeft.x), Ogre::Math::Abs(this->localLeft.y), Ogre::Math::Abs(this->localLeft.z));
        const Ogre::Real halfForward = std::max(absoluteForward.dotProduct(this->meshHalfSize), 0.001f);
        const Ogre::Real halfLeft = std::max(absoluteLeft.dotProduct(this->meshHalfSize), 0.001f);

        const Ogre::Real forward = relative.dotProduct(this->localForward) / halfForward;
        const Ogre::Real left = relative.dotProduct(this->localLeft) / halfLeft;
        const Ogre::Real up = relative.y / this->meshHalfSize.y;

        if (up > 0.5f && up > Ogre::Math::Abs(forward) && up > Ogre::Math::Abs(left))
        {
            return Zone::ROOF;
        }
        if (Ogre::Math::Abs(forward) >= Ogre::Math::Abs(left))
        {
            return (forward >= 0.0f) ? Zone::FRONT : Zone::REAR;
        }
        return (left >= 0.0f) ? Zone::LEFT : Zone::RIGHT;
    }

    Ogre::Real CrashDeformComponent::getZoneStiffness(Zone zone) const
    {
        switch (zone)
        {
        case Zone::FRONT:
            return this->stiffnessFront->getReal();
        case Zone::REAR:
            return this->stiffnessRear->getReal();
        case Zone::LEFT:
        case Zone::RIGHT:
            return this->stiffnessSide->getReal();
        case Zone::ROOF:
            return this->stiffnessRoof->getReal();
        default:
            return 1.0f;
        }
    }

    Ogre::String CrashDeformComponent::getZoneName(Zone zone) const
    {
        switch (zone)
        {
        case Zone::FRONT:
            return "Front";
        case Zone::REAR:
            return "Rear";
        case Zone::LEFT:
            return "Left";
        case Zone::RIGHT:
            return "Right";
        case Zone::ROOF:
            return "Roof";
        default:
            return "";
        }
    }

    size_t CrashDeformComponent::getLatticeIndex(int ix, int iy, int iz) const
    {
        return static_cast<size_t>(ix) + static_cast<size_t>(this->latticeCountX) * (static_cast<size_t>(iy) + static_cast<size_t>(this->latticeCountY) * static_cast<size_t>(iz));
    }

    Ogre::Vector3 CrashDeformComponent::getLatticeRestPosition(int ix, int iy, int iz) const
    {
        return this->latticeMin + Ogre::Vector3(static_cast<Ogre::Real>(ix), static_cast<Ogre::Real>(iy), static_cast<Ogre::Real>(iz)) * this->latticeCellSize;
    }

    Ogre::Vector3 CrashDeformComponent::worldToLocalPosition(const Ogre::Vector3& worldPosition) const
    {
        const Ogre::Vector3 scale = this->gameObjectPtr->getScale();
        return (this->gameObjectPtr->getOrientation().Inverse() * (worldPosition - this->gameObjectPtr->getPosition())) / scale;
    }

    Ogre::Vector3 CrashDeformComponent::worldToLocalNormal(const Ogre::Vector3& worldNormal) const
    {
        // Normals scale with the inverse of the inverse scale, i.e. with the scale itself
        Ogre::Vector3 localNormal = (this->gameObjectPtr->getOrientation().Inverse() * worldNormal) * this->gameObjectPtr->getScale();
        if (localNormal.squaredLength() < 0.00000001f)
        {
            return Ogre::Vector3::UNIT_Y;
        }
        localNormal.normalise();
        return localNormal;
    }

    Ogre::Real CrashDeformComponent::getAverageScale(void) const
    {
        const Ogre::Vector3 scale = this->gameObjectPtr->getScale();
        return std::max((Ogre::Math::Abs(scale.x) + Ogre::Math::Abs(scale.y) + Ogre::Math::Abs(scale.z)) / 3.0f, 0.0001f);
    }

    bool CrashDeformComponent::canStaticAddComponent(GameObject* gameObject)
    {
        if (nullptr != gameObject->getMovableObjectUnsafe<Ogre::Item>() && gameObject->getComponentCount<CrashDeformComponent>() == 0)
        {
            return true;
        }
        return false;
    }

    // ==================== LUA API ====================

    CrashDeformComponent* getCrashDeformComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CrashDeformComponent>(gameObject->getComponent<CrashDeformComponent>()).get();
    }

    CrashDeformComponent* getCrashDeformComponentFromIndex(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<CrashDeformComponent>(gameObject->getComponentWithOccurrence<CrashDeformComponent>(occurrenceIndex)).get();
    }

    CrashDeformComponent* getCrashDeformComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CrashDeformComponent>(gameObject->getComponentFromName<CrashDeformComponent>(name)).get();
    }

    void CrashDeformComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[luabind::class_<CrashDeformComponent, GameObjectComponent>("CrashDeformComponent")
                .def("setActivated", &CrashDeformComponent::setActivated)
                .def("isActivated", &CrashDeformComponent::isActivated)
                .def("setImpactRadius", &CrashDeformComponent::setImpactRadius)
                .def("getImpactRadius", &CrashDeformComponent::getImpactRadius)
                .def("setMaxDentDepth", &CrashDeformComponent::setMaxDentDepth)
                .def("getMaxDentDepth", &CrashDeformComponent::getMaxDentDepth)
                .def("setMinImpactSpeed", &CrashDeformComponent::setMinImpactSpeed)
                .def("getMinImpactSpeed", &CrashDeformComponent::getMinImpactSpeed)
                .def("setFullDentSpeed", &CrashDeformComponent::setFullDentSpeed)
                .def("getFullDentSpeed", &CrashDeformComponent::getFullDentSpeed)
                .def("setStiffnessFront", &CrashDeformComponent::setStiffnessFront)
                .def("getStiffnessFront", &CrashDeformComponent::getStiffnessFront)
                .def("setStiffnessRear", &CrashDeformComponent::setStiffnessRear)
                .def("getStiffnessRear", &CrashDeformComponent::getStiffnessRear)
                .def("setStiffnessSide", &CrashDeformComponent::setStiffnessSide)
                .def("getStiffnessSide", &CrashDeformComponent::getStiffnessSide)
                .def("setStiffnessRoof", &CrashDeformComponent::setStiffnessRoof)
                .def("getStiffnessRoof", &CrashDeformComponent::getStiffnessRoof)
                .def("applyImpact", &CrashDeformComponent::applyImpact)
                .def("crushWithPlane", &CrashDeformComponent::crushWithPlane)
                .def("crushWithGameObject", &CrashDeformComponent::crushWithGameObject)
                .def("getDamage", &CrashDeformComponent::getDamage)
                .def("getZoneDamage", &CrashDeformComponent::getZoneDamage)
                .def("repair", &CrashDeformComponent::repair)];

        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "class inherits GameObjectComponent", CrashDeformComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void setActivated(bool activated)", "Sets whether the body can be deformed.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "bool isActivated()", "Gets whether the body can be deformed.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void setImpactRadius(float radius)", "Sets the radius in meters around the contact point, in which the body is dented.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "float getImpactRadius()", "Gets the impact radius in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void setMaxDentDepth(float depth)", "Sets the maximum dent depth in meters. Pressing is not limited by this.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "float getMaxDentDepth()", "Gets the maximum dent depth in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void setMinImpactSpeed(float speed)", "Sets the contact speed below which impacts do not dent the body.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "float getMinImpactSpeed()", "Gets the minimum impact speed.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void setFullDentSpeed(float speed)", "Sets the contact speed at which a dent gets the full depth.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "float getFullDentSpeed()", "Gets the full dent speed.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void setStiffnessFront(float stiffness)", "Sets the stiffness of the front zone. Higher = smaller dents.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "float getStiffnessFront()", "Gets the stiffness of the front zone.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void setStiffnessRear(float stiffness)", "Sets the stiffness of the rear zone. Higher = smaller dents.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "float getStiffnessRear()", "Gets the stiffness of the rear zone.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void setStiffnessSide(float stiffness)", "Sets the stiffness of the left and right zone. Higher = smaller dents.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "float getStiffnessSide()", "Gets the stiffness of the side zones.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void setStiffnessRoof(float stiffness)", "Sets the stiffness of the roof zone. Higher = smaller dents.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "float getStiffnessRoof()", "Gets the stiffness of the roof zone.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void applyImpact(Vector3 worldPosition, Vector3 worldNormal, float impactSpeed)",
            "Dents the body at a world contact point, into the body. The depth depends on the impact speed, the stiffness of the hit zone and Max Dent Depth. "
            "Usage in a contact once function: local data = contact:getPositionAndNormal(); crashDeform:applyImpact(data[0], data[1], contact:getNormalSpeed());");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void crushWithPlane(Vector3 worldPoint, Vector3 worldNormal)",
            "Presses the body against a plane: every part behind the plane is moved onto it. The normal is turned so that it points into the body.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void crushWithGameObject(GameObject otherGameObject)",
            "Presses the body against the face of another game object (e.g. a scrap press wall), which faces this body. Call it every frame while pressing.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "float getDamage()", "Gets the overall damage 0 .. 1.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "float getZoneDamage(string zoneName)", "Gets the damage 0 .. 1 of a zone: 'Front', 'Rear', 'Left', 'Right' or 'Roof'.");
        LuaScriptApi::getInstance()->addClassToCollection("CrashDeformComponent", "void repair()", "Removes all dents and crushes.");

        gameObjectClass.def("getCrashDeformComponent", (CrashDeformComponent * (*)(GameObject*)) & getCrashDeformComponent);
        gameObjectClass.def("getCrashDeformComponentFromIndex", (CrashDeformComponent * (*)(GameObject*, unsigned int)) & getCrashDeformComponentFromIndex);
        gameObjectClass.def("getCrashDeformComponentFromName", &getCrashDeformComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CrashDeformComponent getCrashDeformComponent()", "Gets the component.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CrashDeformComponent getCrashDeformComponentFromIndex(unsigned int occurrenceIndex)", "Gets the component by occurrence index.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CrashDeformComponent getCrashDeformComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castCrashDeformComponent", &GameObjectController::cast<CrashDeformComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CrashDeformComponent castCrashDeformComponent(CrashDeformComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

}; // namespace end
