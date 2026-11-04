#include "NOWAPrecompiled.h"
#include "PhysicsCrumbleComponent.h"
#include "RenderQueueEnums.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsComponent.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/Events.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "modules/OgreNewtModule.h"
#include "utilities/Helper.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"
#include "OgreHlmsManager.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreItem.h"
#include "OgreMesh2.h"
#include "OgreMeshManager2.h"
#include "OgreRenderSystem.h"
#include "OgreRoot.h"
#include "OgreSubMesh2.h"
#include "OgreTextureFilters.h"
#include "OgreTextureGpuManager.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    namespace
    {
        // Points closer than this count as the same point (meters).
        const Ogre::Real CRUMBLE_EPSILON = 0.0001f;
        // A piece smaller than this volume (cubic meters) is left out, it would be a sliver.
        const Ogre::Real CRUMBLE_MIN_VOLUME = 0.0005f;
        // A piece never weighs less than this (kg), else it would jitter on everything.
        const Ogre::Real CRUMBLE_MIN_MASS = 0.5f;
        // The pieces fly a little less in depth than sideways: it is a 2.5D game, they should stay in sight.
        const Ogre::Real CRUMBLE_DEPTH_FACTOR = 0.3f;
        // Random spin of a piece, radians per second at most.
        const Ogre::Real CRUMBLE_MAX_SPIN = 4.0f;
        // Floats per vertex: position (3), normal (3), tangent (4), uv (2), like ProceduralBlockComponent.
        const size_t CRUMBLE_FLOATS_PER_VERTEX = 12u;

        void addUniquePoint(std::vector<Ogre::Vector3>& points, const Ogre::Vector3& point)
        {
            for (const Ogre::Vector3& existing : points)
            {
                if (existing.squaredDistance(point) < CRUMBLE_EPSILON * CRUMBLE_EPSILON)
                {
                    return;
                }
            }
            points.push_back(point);
        }
    }

    PhysicsCrumbleComponent::PhysicsCrumbleComponent() :
        GameObjectComponent(),
        name("PhysicsCrumbleComponent"),
        isSimulating(false),
        crumbled(false),
        remainingEnergy(3.0f),
        meshCounter(0),
        ownerWasVisible(true),
        ownerWasCollidable(true),
        ownerBodyMoved(false),
        ownerBodyPosition(Ogre::Vector3::ZERO),
        ownerBodyOrientation(Ogre::Quaternion::IDENTITY),
        damageStage(0),
        damageItem(nullptr),
        activated(new Variant(PhysicsCrumbleComponent::AttrActivated(), true, this->attributes)),
        energy(new Variant(PhysicsCrumbleComponent::AttrEnergy(), 3.0f, this->attributes)),
        pieceCount(new Variant(PhysicsCrumbleComponent::AttrPieceCount(), static_cast<unsigned int>(8), this->attributes)),
        pieceDensity(new Variant(PhysicsCrumbleComponent::AttrPieceDensity(), 300.0f, this->attributes)),
        burstSpeed(new Variant(PhysicsCrumbleComponent::AttrBurstSpeed(), 3.0f, this->attributes)),
        pieceLifeTime(new Variant(PhysicsCrumbleComponent::AttrPieceLifeTime(), 6.0f, this->attributes)),
        fadeTime(new Variant(PhysicsCrumbleComponent::AttrFadeTime(), 1.0f, this->attributes)),
        gravity(new Variant(PhysicsCrumbleComponent::AttrGravity(), Ogre::Vector3(0.0f, -19.8f, 0.0f), this->attributes)),
        innerDatablock(new Variant(PhysicsCrumbleComponent::AttrInnerDatablock(), Ogre::String(""), this->attributes)),
        damageTextures(new Variant(PhysicsCrumbleComponent::AttrDamageTextures(), Ogre::String(""), this->attributes)),
        seed(new Variant(PhysicsCrumbleComponent::AttrSeed(), static_cast<unsigned int>(0), this->attributes))
    {
        this->activated->setDescription("A deactivated component ignores hits (hit, hitFrom), crumble() from lua still works.");
        this->energy->setDescription("What the hits must take away until the object crumbles. E.g. 3 with hit(1): the third blow breaks it.");
        this->pieceCount->setDescription("Into how many pieces the object breaks (2 - 64). The pieces are random convex cells (Voronoi) of its bounding box.");
        this->pieceDensity->setDescription("kg per cubic meter of a piece, its mass is its volume times this. Light pieces (e.g. 300) fly far and the player pushes them away.");
        this->burstSpeed->setDescription("m/s, how fast the pieces fly apart from the middle. The direction of the blow (hitFrom) is added on top.");
        this->pieceLifeTime->setDescription("Seconds until a piece is gone (it shrinks away during the 'Fade Time' before). 0: the pieces stay.");
        this->fadeTime->setDescription("Seconds the pieces shrink at the end of their 'Piece Life Time'.");
        this->gravity->setDescription("The gravity of the pieces.");
        this->innerDatablock->setDescription("The datablock of the broken faces inside the object. Empty: the datablock of the object (its first sub item).");
        this->damageTextures->setDescription("Textures (diffuse) the object gets while it loses energy, separated by ';', e.g. 'BlockDesertStrataCracked2_D.png' or 'Cracked2_D.png;Cracked3_D.png'. "
                                             "With n textures the energy is split into n + 1 equal parts: e.g. 1 texture and energy 3: after the second blow. Only the sub items with the datablock of the first sub item get it "
                                             "(e.g. not the top of a block with an own 'Top Datablock'). The pieces get it too. Empty: the object keeps its own texture of the level.");
        this->seed->setDescription("The random seed of the split. 0: different every time, else always the same pieces.");
        this->pieceCount->setConstraints(2, 64);
    }

    PhysicsCrumbleComponent::~PhysicsCrumbleComponent()
    {
    }

    bool PhysicsCrumbleComponent::isLuaFunction(const luabind::object& closureFunction)
    {
        // Attention: A luabind::object which was never assigned has no interpreter (m_interpreter == nullptr). luabind::type() would push it onto a null lua state and crash.
        if (false == closureFunction.is_valid())
        {
            return false;
        }
        return LUA_TFUNCTION == luabind::type(closureFunction);
    }

    void PhysicsCrumbleComponent::initialise()
    {
    }

    const Ogre::String& PhysicsCrumbleComponent::getName() const
    {
        return this->name;
    }

    void PhysicsCrumbleComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<PhysicsCrumbleComponent>(PhysicsCrumbleComponent::getStaticClassId(), PhysicsCrumbleComponent::getStaticClassName());
    }

    void PhysicsCrumbleComponent::shutdown()
    {
    }

    void PhysicsCrumbleComponent::uninstall()
    {
    }

    void PhysicsCrumbleComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool PhysicsCrumbleComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Energy")
        {
            this->energy->setValue(XMLConverter::getAttribReal(propertyElement, "data", 3.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PieceCount")
        {
            this->pieceCount->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 8));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PieceDensity")
        {
            this->pieceDensity->setValue(XMLConverter::getAttribReal(propertyElement, "data", 300.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BurstSpeed")
        {
            this->burstSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 3.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PieceLifeTime")
        {
            this->pieceLifeTime->setValue(XMLConverter::getAttribReal(propertyElement, "data", 6.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FadeTime")
        {
            this->fadeTime->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Gravity")
        {
            this->gravity->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3(0.0f, -19.8f, 0.0f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "InnerDatablock")
        {
            this->innerDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DamageTextures")
        {
            this->damageTextures->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Seed")
        {
            this->seed->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 0));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr PhysicsCrumbleComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PhysicsCrumbleComponentPtr clonedCompPtr(boost::make_shared<PhysicsCrumbleComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setEnergy(this->energy->getReal());
        clonedCompPtr->setPieceCount(this->pieceCount->getUInt());
        clonedCompPtr->setPieceDensity(this->pieceDensity->getReal());
        clonedCompPtr->setBurstSpeed(this->burstSpeed->getReal());
        clonedCompPtr->setPieceLifeTime(this->pieceLifeTime->getReal());
        clonedCompPtr->setFadeTime(this->fadeTime->getReal());
        clonedCompPtr->setGravity(this->gravity->getVector3());
        clonedCompPtr->setInnerDatablock(this->innerDatablock->getString());
        clonedCompPtr->setDamageTextures(this->damageTextures->getString());
        clonedCompPtr->setSeed(this->seed->getUInt());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool PhysicsCrumbleComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsCrumbleComponent] Init component for game object: " + this->gameObjectPtr->getName());

        return true;
    }

    bool PhysicsCrumbleComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->isSimulating = true;
        this->crumbled = false;
        this->remainingEnergy = this->energy->getReal();
        this->damageStage = 0;

        this->preloadDamageTextures();

        return true;
    }

    bool PhysicsCrumbleComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->destroyPieces();
        this->restoreOwner();
        this->restoreDamageLook();

        this->isSimulating = false;
        this->remainingEnergy = this->energy->getReal();

        // The lua closure belongs to the lua state of this simulation run. Keeping it would leave a dangling reference, when the state is destroyed.
        this->crumbledClosureFunction = luabind::object();

        return true;
    }

    bool PhysicsCrumbleComponent::onCloned(void)
    {
        return true;
    }

    void PhysicsCrumbleComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->destroyPieces();
        this->restoreOwner();
        this->restoreDamageLook();

        this->crumbledClosureFunction = luabind::object();
    }

    Ogre::String PhysicsCrumbleComponent::getClassName(void) const
    {
        return "PhysicsCrumbleComponent";
    }

    Ogre::String PhysicsCrumbleComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void PhysicsCrumbleComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || true == this->pieces.empty())
        {
            return;
        }

        const Ogre::Real lifeTime = this->pieceLifeTime->getReal();
        if (lifeTime <= 0.0f)
        {
            return;
        }

        const Ogre::Real fade = std::min(std::max(this->fadeTime->getReal(), 0.0f), lifeTime);

        bool allGone = true;
        for (Piece& piece : this->pieces)
        {
            piece.age += dt;
            if (piece.age < lifeTime)
            {
                allGone = false;
            }

            // Shrinks away at the end of its life. Only the look, the body keeps its size: it is gone a moment later anyway.
            if (fade > 0.0f && piece.age > lifeTime - fade && nullptr != piece.sceneNode)
            {
                const Ogre::Real factor = std::max(0.01f, (lifeTime - piece.age) / fade);
                NOWA::GraphicsModule::getInstance()->updateNodeScale(piece.sceneNode, Ogre::Vector3(factor, factor, factor));
            }
        }

        // All pieces of one crumble live equally long, they are removed together.
        if (true == allGone)
        {
            this->destroyPieces();
        }
    }

    void PhysicsCrumbleComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (PhysicsCrumbleComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (PhysicsCrumbleComponent::AttrEnergy() == attribute->getName())
        {
            this->setEnergy(attribute->getReal());
        }
        else if (PhysicsCrumbleComponent::AttrPieceCount() == attribute->getName())
        {
            this->setPieceCount(attribute->getUInt());
        }
        else if (PhysicsCrumbleComponent::AttrPieceDensity() == attribute->getName())
        {
            this->setPieceDensity(attribute->getReal());
        }
        else if (PhysicsCrumbleComponent::AttrBurstSpeed() == attribute->getName())
        {
            this->setBurstSpeed(attribute->getReal());
        }
        else if (PhysicsCrumbleComponent::AttrPieceLifeTime() == attribute->getName())
        {
            this->setPieceLifeTime(attribute->getReal());
        }
        else if (PhysicsCrumbleComponent::AttrFadeTime() == attribute->getName())
        {
            this->setFadeTime(attribute->getReal());
        }
        else if (PhysicsCrumbleComponent::AttrGravity() == attribute->getName())
        {
            this->setGravity(attribute->getVector3());
        }
        else if (PhysicsCrumbleComponent::AttrInnerDatablock() == attribute->getName())
        {
            this->setInnerDatablock(attribute->getString());
        }
        else if (PhysicsCrumbleComponent::AttrDamageTextures() == attribute->getName())
        {
            this->setDamageTextures(attribute->getString());
        }
        else if (PhysicsCrumbleComponent::AttrSeed() == attribute->getName())
        {
            this->setSeed(attribute->getUInt());
        }
    }

    void PhysicsCrumbleComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 9 = vector3
        // 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Energy"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->energy->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "PieceCount"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->pieceCount->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "PieceDensity"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->pieceDensity->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BurstSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->burstSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "PieceLifeTime"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->pieceLifeTime->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FadeTime"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fadeTime->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Gravity"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->gravity->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "InnerDatablock"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->innerDatablock->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DamageTextures"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->damageTextures->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Seed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->seed->getUInt())));
        propertiesXML->append_node(propertyXML);
    }

    void PhysicsCrumbleComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
    }

    bool PhysicsCrumbleComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    // =============================================================================
    // Hits
    // =============================================================================

    bool PhysicsCrumbleComponent::hit(Ogre::Real damage)
    {
        return this->applyHit(damage, Ogre::Vector3::ZERO);
    }

    bool PhysicsCrumbleComponent::hitFrom(Ogre::Real damage, const Ogre::Vector3& direction)
    {
        return this->applyHit(damage, direction);
    }

    bool PhysicsCrumbleComponent::applyHit(Ogre::Real damage, const Ogre::Vector3& direction)
    {
        if (false == this->isSimulating || true == this->crumbled || false == this->activated->getBool())
        {
            return false;
        }

        this->remainingEnergy -= damage;
        if (this->remainingEnergy > 0.0f)
        {
            this->updateDamageLook(false);
            return false;
        }

        this->remainingEnergy = 0.0f;
        this->crumbleInternal(direction);
        return true;
    }

    void PhysicsCrumbleComponent::crumble(void)
    {
        if (false == this->isSimulating || true == this->crumbled)
        {
            return;
        }

        this->remainingEnergy = 0.0f;
        this->crumbleInternal(Ogre::Vector3::ZERO);
    }

    bool PhysicsCrumbleComponent::isCrumbled(void) const
    {
        return this->crumbled;
    }

    // =============================================================================
    // The split
    // =============================================================================

    void PhysicsCrumbleComponent::sortCounterClockwise(std::vector<Ogre::Vector3>& points, const Ogre::Vector3& normal)
    {
        if (points.size() < 3)
        {
            return;
        }

        Ogre::Vector3 center = Ogre::Vector3::ZERO;
        for (const Ogre::Vector3& point : points)
        {
            center += point;
        }
        center /= static_cast<Ogre::Real>(points.size());

        // u x v = normal, so ascending angles run counter clockwise seen from the side the normal points to.
        const Ogre::Vector3 u = normal.perpendicular();
        const Ogre::Vector3 v = normal.crossProduct(u);

        std::sort(points.begin(), points.end(),
            [&center, &u, &v](const Ogre::Vector3& a, const Ogre::Vector3& b)
            {
                const Ogre::Vector3 da = a - center;
                const Ogre::Vector3 db = b - center;
                return std::atan2(da.dotProduct(v), da.dotProduct(u)) < std::atan2(db.dotProduct(v), db.dotProduct(u));
            });
    }

    void PhysicsCrumbleComponent::clipPolyhedron(std::vector<PieceFace>& faces, const Ogre::Vector3& normal, Ogre::Real distance)
    {
        std::vector<PieceFace> result;
        std::vector<Ogre::Vector3> capPoints;

        for (const PieceFace& face : faces)
        {
            PieceFace clipped;
            clipped.inner = face.inner;

            const size_t count = face.points.size();
            for (size_t i = 0; i < count; ++i)
            {
                const Ogre::Vector3& a = face.points[i];
                const Ogre::Vector3& b = face.points[(i + 1) % count];
                const Ogre::Real da = normal.dotProduct(a) - distance;
                const Ogre::Real db = normal.dotProduct(b) - distance;

                if (da <= CRUMBLE_EPSILON)
                {
                    clipped.points.push_back(a);
                    if (da >= -CRUMBLE_EPSILON)
                    {
                        // Lies on the plane: a corner of the new face.
                        addUniquePoint(capPoints, a);
                    }
                }

                // The edge crosses the plane: the crossing point is a corner of both faces.
                if ((da < -CRUMBLE_EPSILON && db > CRUMBLE_EPSILON) || (da > CRUMBLE_EPSILON && db < -CRUMBLE_EPSILON))
                {
                    const Ogre::Real t = da / (da - db);
                    const Ogre::Vector3 crossing = a + (b - a) * t;
                    clipped.points.push_back(crossing);
                    addUniquePoint(capPoints, crossing);
                }
            }

            // Points that fell together (an edge that only touched the plane) are removed.
            std::vector<Ogre::Vector3> unique;
            for (const Ogre::Vector3& point : clipped.points)
            {
                if (true == unique.empty() || unique.back().squaredDistance(point) >= CRUMBLE_EPSILON * CRUMBLE_EPSILON)
                {
                    unique.push_back(point);
                }
            }
            if (unique.size() > 1 && unique.front().squaredDistance(unique.back()) < CRUMBLE_EPSILON * CRUMBLE_EPSILON)
            {
                unique.pop_back();
            }

            if (unique.size() >= 3)
            {
                clipped.points = unique;
                result.push_back(clipped);
            }
        }

        // The new face on the cutting plane, its outside is the side the normal points to.
        if (capPoints.size() >= 3)
        {
            PieceFace cap;
            cap.points = capPoints;
            cap.inner = true;
            sortCounterClockwise(cap.points, normal);
            result.push_back(cap);
        }

        faces = result;
    }

    void PhysicsCrumbleComponent::addFaceToMesh(PieceMeshData& meshData, const PieceFace& face, const Ogre::Vector3& pieceCenter, const Ogre::Vector3& uvOffset, const Ogre::Quaternion& ownerOrientation, Ogre::Vector3& outMin, Ogre::Vector3& outMax)
    {
        const size_t count = face.points.size();
        if (count < 3)
        {
            return;
        }

        // Newell normal: robust for every convex polygon.
        Ogre::Vector3 normal = Ogre::Vector3::ZERO;
        for (size_t i = 0; i < count; ++i)
        {
            const Ogre::Vector3& a = face.points[i];
            const Ogre::Vector3& b = face.points[(i + 1) % count];
            normal.x += (a.y - b.y) * (a.z + b.z);
            normal.y += (a.z - b.z) * (a.x + b.x);
            normal.z += (a.x - b.x) * (a.y + b.y);
        }
        if (normal.squaredLength() < 1e-12f)
        {
            return;
        }
        normal.normalise();

        // Box mapping in world axes like the blocks (front / back: u = x, v = y), so the texture runs on seamlessly over the edge of the
        // object: the uv of a point is its position in the world.
        const Ogre::Vector3 worldNormal = ownerOrientation * normal;
        const Ogre::Real ax = Ogre::Math::Abs(worldNormal.x);
        const Ogre::Real ay = Ogre::Math::Abs(worldNormal.y);
        const Ogre::Real az = Ogre::Math::Abs(worldNormal.z);
        int uAxis = 0;
        int vAxis = 1;
        if (ax >= ay && ax >= az)
        {
            uAxis = 2;
            vAxis = 1;
        }
        else if (ay >= az)
        {
            uAxis = 0;
            vAxis = 2;
        }

        Ogre::Vector3 uDirectionWorld = Ogre::Vector3::ZERO;
        uDirectionWorld[uAxis] = 1.0f;
        // Tangent: the u direction in the local frame of the piece, made orthogonal to the normal.
        Ogre::Vector3 tangent = ownerOrientation.Inverse() * uDirectionWorld;
        tangent = tangent - normal * normal.dotProduct(tangent);
        if (tangent.squaredLength() < 1e-8f)
        {
            tangent = normal.perpendicular();
        }
        tangent.normalise();

        const int partIndex = (true == face.inner) ? 1 : 0;
        std::vector<float>& vertices = meshData.vertices[partIndex];
        std::vector<Ogre::uint32>& indices = meshData.indices[partIndex];
        const Ogre::uint32 firstIndex = static_cast<Ogre::uint32>(vertices.size() / CRUMBLE_FLOATS_PER_VERTEX);

        for (const Ogre::Vector3& point : face.points)
        {
            const Ogre::Vector3 local = point - pieceCenter;
            outMin.makeFloor(local);
            outMax.makeCeil(local);

            const Ogre::Vector3 worldPoint = ownerOrientation * point + uvOffset;

            vertices.push_back(local.x);
            vertices.push_back(local.y);
            vertices.push_back(local.z);
            vertices.push_back(normal.x);
            vertices.push_back(normal.y);
            vertices.push_back(normal.z);
            vertices.push_back(tangent.x);
            vertices.push_back(tangent.y);
            vertices.push_back(tangent.z);
            vertices.push_back(1.0f);
            vertices.push_back(worldPoint[uAxis]);
            // v runs downwards in the texture.
            vertices.push_back(-worldPoint[vAxis]);
        }

        // A fan: the polygon is convex.
        for (size_t i = 1; i + 1 < count; ++i)
        {
            indices.push_back(firstIndex);
            indices.push_back(firstIndex + static_cast<Ogre::uint32>(i));
            indices.push_back(firstIndex + static_cast<Ogre::uint32>(i + 1));
        }
    }

    void PhysicsCrumbleComponent::crumbleInternal(const Ogre::Vector3& direction)
    {
        Ogre::Item* ownerItem = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr == ownerItem)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsCrumbleComponent] Cannot crumble, because the game object has no Ogre::Item: " + this->gameObjectPtr->getName());
            return;
        }

        OgreNewt::World* ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();
        if (nullptr == ogreNewt)
        {
            return;
        }

        this->crumbled = true;

        // ---------------------------------------------------------------- the box, in meters, in the frame of the object (scaled, not rotated)
        // Mesh metadata only (no GPU access), safe on the logic thread.
        const Ogre::Aabb localAabb = ownerItem->getMesh()->getAabb();
        const Ogre::Vector3 ownerScale = this->gameObjectPtr->getScale();
        const Ogre::Vector3 boxMin = localAabb.getMinimum() * ownerScale;
        const Ogre::Vector3 boxMax = localAabb.getMaximum() * ownerScale;
        const Ogre::Vector3 boxSize = boxMax - boxMin;
        const Ogre::Vector3 boxCenter = (boxMin + boxMax) * 0.5f;

        const Ogre::Vector3 ownerPosition = this->gameObjectPtr->getPosition();
        const Ogre::Quaternion ownerOrientation = this->gameObjectPtr->getOrientation();

        if (boxSize.x <= CRUMBLE_EPSILON || boxSize.y <= CRUMBLE_EPSILON || boxSize.z <= CRUMBLE_EPSILON)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsCrumbleComponent] Cannot crumble, because the bounding box is flat: " + this->gameObjectPtr->getName());
            return;
        }

        // ---------------------------------------------------------------- random seed points
        std::mt19937 random;
        if (0 == this->seed->getUInt())
        {
            random.seed(std::random_device()());
        }
        else
        {
            random.seed(this->seed->getUInt());
        }
        std::uniform_real_distribution<float> unit(0.0f, 1.0f);

        const unsigned int count = std::max(2u, std::min(64u, this->pieceCount->getUInt()));
        std::vector<Ogre::Vector3> seeds;
        seeds.reserve(count);
        for (unsigned int i = 0; i < count; ++i)
        {
            // A little away from the outer faces, else there are many thin pieces at the border.
            seeds.emplace_back(boxMin.x + boxSize.x * (0.08f + 0.84f * unit(random)), boxMin.y + boxSize.y * (0.08f + 0.84f * unit(random)), boxMin.z + boxSize.z * (0.08f + 0.84f * unit(random)));
        }

        // ---------------------------------------------------------------- the cells: the box cut by the middle planes to all other seed points
        struct PieceData
        {
            Ogre::Vector3 center;
            Ogre::Real volume;
            std::vector<Ogre::Vector3> hullPoints;
            PieceMeshData meshData;
        };
        std::vector<PieceData> pieceDatas;

        const Ogre::Vector3 corners[8] = {Ogre::Vector3(boxMin.x, boxMin.y, boxMin.z), Ogre::Vector3(boxMax.x, boxMin.y, boxMin.z), Ogre::Vector3(boxMax.x, boxMax.y, boxMin.z), Ogre::Vector3(boxMin.x, boxMax.y, boxMin.z),
            Ogre::Vector3(boxMin.x, boxMin.y, boxMax.z), Ogre::Vector3(boxMax.x, boxMin.y, boxMax.z), Ogre::Vector3(boxMax.x, boxMax.y, boxMax.z), Ogre::Vector3(boxMin.x, boxMax.y, boxMax.z)};
        // The six faces of the box with their corner indices and outward normals.
        const int boxFaces[6][4] = {{1, 2, 6, 5}, {0, 4, 7, 3}, {3, 7, 6, 2}, {0, 1, 5, 4}, {4, 5, 6, 7}, {0, 3, 2, 1}};
        const Ogre::Vector3 boxNormals[6] = {Ogre::Vector3::UNIT_X, Ogre::Vector3::NEGATIVE_UNIT_X, Ogre::Vector3::UNIT_Y, Ogre::Vector3::NEGATIVE_UNIT_Y, Ogre::Vector3::UNIT_Z, Ogre::Vector3::NEGATIVE_UNIT_Z};

        // The uv of a point is its world position: ownerOrientation * local + uvOffset.
        const Ogre::Vector3 uvOffset = ownerPosition;

        for (unsigned int i = 0; i < count; ++i)
        {
            std::vector<PieceFace> faces;
            for (int f = 0; f < 6; ++f)
            {
                PieceFace face;
                face.inner = false;
                for (int c = 0; c < 4; ++c)
                {
                    face.points.push_back(corners[boxFaces[f][c]]);
                }
                sortCounterClockwise(face.points, boxNormals[f]);
                faces.push_back(face);
            }

            for (unsigned int j = 0; j < count && false == faces.empty(); ++j)
            {
                if (i == j)
                {
                    continue;
                }
                Ogre::Vector3 normal = seeds[j] - seeds[i];
                if (normal.squaredLength() < CRUMBLE_EPSILON * CRUMBLE_EPSILON)
                {
                    continue;
                }
                normal.normalise();
                const Ogre::Real distance = normal.dotProduct((seeds[i] + seeds[j]) * 0.5f);
                clipPolyhedron(faces, normal, distance);
            }

            if (faces.size() < 4)
            {
                continue;
            }

            PieceData pieceData;
            for (const PieceFace& face : faces)
            {
                for (const Ogre::Vector3& point : face.points)
                {
                    addUniquePoint(pieceData.hullPoints, point);
                }
            }
            if (pieceData.hullPoints.size() < 4)
            {
                continue;
            }

            pieceData.center = Ogre::Vector3::ZERO;
            for (const Ogre::Vector3& point : pieceData.hullPoints)
            {
                pieceData.center += point;
            }
            pieceData.center /= static_cast<Ogre::Real>(pieceData.hullPoints.size());

            // The volume: tetrahedrons from the center to every triangle of the faces.
            pieceData.volume = 0.0f;
            for (const PieceFace& face : faces)
            {
                for (size_t k = 1; k + 1 < face.points.size(); ++k)
                {
                    const Ogre::Vector3 a = face.points[0] - pieceData.center;
                    const Ogre::Vector3 b = face.points[k] - pieceData.center;
                    const Ogre::Vector3 c = face.points[k + 1] - pieceData.center;
                    pieceData.volume += Ogre::Math::Abs(a.dotProduct(b.crossProduct(c))) / 6.0f;
                }
            }
            if (pieceData.volume < CRUMBLE_MIN_VOLUME)
            {
                continue;
            }

            pieceData.meshData.meshName = "Crumble_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(this->meshCounter++);
            Ogre::Vector3 aabbMin(std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
            Ogre::Vector3 aabbMax(-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max());
            for (const PieceFace& face : faces)
            {
                this->addFaceToMesh(pieceData.meshData, face, pieceData.center, uvOffset, ownerOrientation, aabbMin, aabbMax);
            }
            pieceData.meshData.aabbMin = aabbMin;
            pieceData.meshData.aabbMax = aabbMax;
            pieceData.meshData.worldPosition = ownerPosition + ownerOrientation * pieceData.center;
            pieceData.meshData.worldOrientation = ownerOrientation;

            // The hull points relative to the center of the piece, the body sits there.
            for (Ogre::Vector3& point : pieceData.hullPoints)
            {
                point -= pieceData.center;
            }

            pieceDatas.push_back(std::move(pieceData));
        }

        if (true == pieceDatas.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsCrumbleComponent] No pieces could be built for: " + this->gameObjectPtr->getName());
            return;
        }

        // ---------------------------------------------------------------- the object itself is gone: hidden and without collision
        this->ownerWasVisible = this->gameObjectPtr->isVisible();
        this->gameObjectPtr->setVisible(false);

        PhysicsComponent* ownerPhysicsComponent = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsComponent>()).get();
        if (nullptr != ownerPhysicsComponent)
        {
            this->ownerWasCollidable = ownerPhysicsComponent->getCollidable();
            ownerPhysicsComponent->setCollidable(false);

            // Attention: setCollidable(false) is not enough for a TreeCollision (static mesh shape, e.g. a block with a PhysicsArtifactComponent):
            // Newton 4 checks the collision mode only for convex pairs, the polygons of a static mesh still made contacts, so the player
            // could not walk through the hole of a smashed wall. The body is moved far away instead and put back in restoreOwner.
            OgreNewt::Body* ownerBody = ownerPhysicsComponent->getBody();
            if (nullptr != ownerBody)
            {
                ownerBody->getPositionOrientation(this->ownerBodyPosition, this->ownerBodyOrientation);
                ownerBody->setPositionOrientation(this->ownerBodyPosition + Ogre::Vector3(0.0f, -100000.0f, 0.0f), this->ownerBodyOrientation);
                this->ownerBodyMoved = true;
            }
        }

        // ---------------------------------------------------------------- meshes, items and scene nodes on the render thread
        std::vector<PieceMeshData> meshDatas;
        meshDatas.reserve(pieceDatas.size());
        for (const PieceData& pieceData : pieceDatas)
        {
            meshDatas.push_back(pieceData.meshData);
        }

        const Ogre::String innerDatablockName = this->innerDatablock->getString();
        const bool castShadows = this->gameObjectPtr->getCastShadows();
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        std::vector<std::pair<Ogre::Item*, Ogre::SceneNode*>> created(meshDatas.size(), std::make_pair(nullptr, nullptr));

        GraphicsModule::RenderCommand renderCommand = [ownerItem, sceneManager, &meshDatas, &created, innerDatablockName, castShadows]()
        {
            //  RUNS ON RENDER THREAD!
            Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();
            Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();

            Ogre::HlmsDatablock* outerDatablock = nullptr;
            if (ownerItem->getNumSubItems() > 0)
            {
                outerDatablock = ownerItem->getSubItem(0)->getDatablock();
            }
            Ogre::HlmsDatablock* innerDatablock = innerDatablockName.empty() ? nullptr : hlmsManager->getDatablockNoDefault(innerDatablockName);
            if (nullptr == innerDatablock)
            {
                innerDatablock = outerDatablock;
            }

            Ogre::VertexElement2Vec elements;
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

            for (size_t p = 0; p < meshDatas.size(); ++p)
            {
                const PieceMeshData& meshData = meshDatas[p];

                Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().createManual(meshData.meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, &NOWA::gDummyMeshLoader);
                mesh->_setVaoManager(vaoManager);

                std::vector<Ogre::HlmsDatablock*> subMeshDatablocks;

                for (int part = 0; part < 2; ++part)
                {
                    const size_t numVertices = meshData.vertices[part].size() / CRUMBLE_FLOATS_PER_VERTEX;
                    if (0 == numVertices || true == meshData.indices[part].empty())
                    {
                        continue;
                    }

                    float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(meshData.vertices[part].size() * sizeof(float), Ogre::MEMCATEGORY_GEOMETRY));
                    memcpy(vertexData, meshData.vertices[part].data(), meshData.vertices[part].size() * sizeof(float));

                    Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(meshData.indices[part].size() * sizeof(Ogre::uint32), Ogre::MEMCATEGORY_GEOMETRY));
                    memcpy(indexData, meshData.indices[part].data(), meshData.indices[part].size() * sizeof(Ogre::uint32));

                    Ogre::VertexBufferPacked* vertexBuffer = nullptr;
                    Ogre::IndexBufferPacked* indexBuffer = nullptr;
                    try
                    {
                        vertexBuffer = vaoManager->createVertexBuffer(elements, numVertices, Ogre::BT_IMMUTABLE, vertexData, true);
                        indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, meshData.indices[part].size(), Ogre::BT_IMMUTABLE, indexData, true);
                    }
                    catch (const Ogre::Exception& e)
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsCrumbleComponent] Failed to create buffers: " + e.getDescription());
                        continue;
                    }

                    Ogre::VertexBufferPackedVec vertexBuffers;
                    vertexBuffers.push_back(vertexBuffer);
                    Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

                    Ogre::SubMesh* subMesh = mesh->createSubMesh();
                    subMesh->mVao[Ogre::VpNormal].push_back(vao);
                    subMesh->mVao[Ogre::VpShadow].push_back(vao);

                    subMeshDatablocks.push_back(0 == part ? outerDatablock : innerDatablock);
                }

                if (true == subMeshDatablocks.empty())
                {
                    Ogre::MeshManager::getSingleton().remove(mesh->getHandle());
                    continue;
                }

                Ogre::Aabb bounds;
                bounds.setExtents(meshData.aabbMin, meshData.aabbMax);
                mesh->_setBounds(bounds, false);
                mesh->_setBoundingSphereRadius(bounds.getRadius());
                if (false == mesh->hasValidShadowMappingVaos())
                {
                    mesh->prepareForShadowMapping(true);
                }

                Ogre::Item* item = sceneManager->createItem(mesh, Ogre::SCENE_DYNAMIC);
                item->setName(meshData.meshName);
                item->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                // The pieces are no game objects: they can not be picked.
                item->setQueryFlags(0);
                item->setCastShadows(castShadows);
                for (size_t i = 0; i < subMeshDatablocks.size() && i < item->getNumSubItems(); ++i)
                {
                    if (nullptr != subMeshDatablocks[i])
                    {
                        item->getSubItem(i)->setDatablock(subMeshDatablocks[i]);
                    }
                }

                Ogre::SceneNode* sceneNode = sceneManager->getRootSceneNode(Ogre::SCENE_DYNAMIC)->createChildSceneNode(Ogre::SCENE_DYNAMIC);
                sceneNode->setName(meshData.meshName);
                sceneNode->setPosition(meshData.worldPosition);
                sceneNode->setOrientation(meshData.worldOrientation);
                sceneNode->attachObject(item);

                created[p] = std::make_pair(item, sceneNode);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsCrumbleComponent::createPieces");

        // ---------------------------------------------------------------- one body per piece
        const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), ogreNewt);
        const unsigned int categoryId = this->gameObjectPtr->getCategoryId();

        Ogre::Vector3 blowDirection = direction;
        if (false == blowDirection.isZeroLength())
        {
            blowDirection.normalise();
        }
        std::uniform_real_distribution<float> signedUnit(-1.0f, 1.0f);

        for (size_t p = 0; p < pieceDatas.size(); ++p)
        {
            Ogre::Item* item = created[p].first;
            Ogre::SceneNode* sceneNode = created[p].second;
            if (nullptr == item || nullptr == sceneNode)
            {
                continue;
            }

            const PieceData& pieceData = pieceDatas[p];

            // Pure CPU math, no render thread needed (no item is read).
            OgreNewt::CollisionPrimitives::ConvexHull* convexHull =
                new OgreNewt::CollisionPrimitives::ConvexHull(ogreNewt, pieceData.hullPoints.data(), static_cast<int>(pieceData.hullPoints.size()), categoryId, Ogre::Quaternion::IDENTITY, Ogre::Vector3::ZERO, 0.001f);
            OgreNewt::CollisionPtr collisionPtr(convexHull);

            Ogre::Vector3 inertia = Ogre::Vector3::UNIT_SCALE;
            Ogre::Vector3 massOrigin = Ogre::Vector3::ZERO;
            convexHull->calculateInertialMatrix(inertia, massOrigin);

            OgreNewt::Body* body = new OgreNewt::Body(ogreNewt, sceneManager, collisionPtr, false, Ogre::SCENE_DYNAMIC);
            NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->registerRenderCallbackForBody(body);

            const Ogre::Real mass = std::max(CRUMBLE_MIN_MASS, pieceData.volume * this->pieceDensity->getReal());
            body->setMassMatrix(mass, inertia * mass);
            body->setCenterOfMass(massOrigin);
            body->setGravity(this->gravity->getVector3());
            body->setStandardForceCallback();

            // The pieces count as the object itself for the contacts (material pair of its category, contact callbacks find its game object).
            body->setUserData(OgreNewt::Any(ownerPhysicsComponent));
            body->setType(categoryId);
            body->setMaterialGroupID(materialId);

            body->attachNode(sceneNode);
            body->setPositionOrientation(pieceData.meshData.worldPosition, pieceData.meshData.worldOrientation);

            // Away from the middle, plus the direction of the blow, plus a little up. Less in depth, they should stay in sight.
            Ogre::Vector3 outward = ownerOrientation * (pieceData.center - boxCenter);
            if (false == outward.isZeroLength())
            {
                outward.normalise();
            }
            Ogre::Vector3 velocity = outward * this->burstSpeed->getReal() + blowDirection * this->burstSpeed->getReal() + Ogre::Vector3(0.0f, this->burstSpeed->getReal() * 0.3f, 0.0f);
            velocity.z *= CRUMBLE_DEPTH_FACTOR;
            // Applied by the physics thread in the force callback, once the body is in the world.
            body->setDesiredImpulseVelocity(velocity);
            body->setOmega(Ogre::Vector3(signedUnit(random), signedUnit(random), signedUnit(random)) * CRUMBLE_MAX_SPIN);

            Piece piece;
            piece.meshName = pieceData.meshData.meshName;
            piece.item = item;
            piece.sceneNode = sceneNode;
            piece.body = body;
            piece.age = 0.0f;
            this->pieces.push_back(piece);
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[PhysicsCrumbleComponent] " + this->gameObjectPtr->getName() + " crumbled into " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->pieces.size())) + " pieces.");

        if (true == PhysicsCrumbleComponent::isLuaFunction(this->crumbledClosureFunction))
        {
            try
            {
                luabind::call_function<void>(this->crumbledClosureFunction);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsCrumbleComponent] Caught error in 'reactOnCrumbled' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        }
    }

    void PhysicsCrumbleComponent::destroyPieces(void)
    {
        if (true == this->pieces.empty())
        {
            return;
        }

        // Like PhysicsComponent::destroyBody: wait for the running physics update, so no force callback of a piece can be entered while it is deleted.
        OgreNewt::World* ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();
        if (nullptr != ogreNewt && false == ogreNewt->isShuttingDown())
        {
            ogreNewt->Sync();
        }

        for (Piece& piece : this->pieces)
        {
            if (nullptr != piece.body)
            {
                boost::shared_ptr<EventDataDeleteBody> deleteBodyEvent(boost::make_shared<EventDataDeleteBody>(piece.body));
                AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(deleteBodyEvent);

                piece.body->setRenderUpdateCallback(nullptr);
                piece.body->removeForceAndTorqueCallback();
                piece.body->removeNodeUpdateNotify();
                piece.body->detachNode();
                piece.body->removeDestructorCallback();
                piece.body->setUserData(OgreNewt::Any(static_cast<PhysicsComponent*>(nullptr)));
                delete piece.body;
                piece.body = nullptr;
            }
            if (nullptr != piece.sceneNode)
            {
                GraphicsModule::getInstance()->removeTrackedNode(piece.sceneNode);
            }
        }

        std::vector<Piece> piecesToDestroy = this->pieces;
        this->pieces.clear();

        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        GraphicsModule::RenderCommand renderCommand = [sceneManager, piecesToDestroy]()
        {
            for (const Piece& piece : piecesToDestroy)
            {
                if (nullptr != piece.sceneNode)
                {
                    piece.sceneNode->detachAllObjects();
                }
                if (nullptr != piece.item)
                {
                    sceneManager->destroyItem(piece.item);
                }
                if (nullptr != piece.sceneNode)
                {
                    sceneManager->destroySceneNode(piece.sceneNode);
                }
                Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().getByName(piece.meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
                if (false == mesh.isNull())
                {
                    Ogre::MeshManager::getSingleton().remove(mesh->getHandle());
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsCrumbleComponent::destroyPieces");
    }

    // =============================================================================
    // Damage look
    // =============================================================================

    std::vector<Ogre::String> PhysicsCrumbleComponent::getDamageTextureList(void) const
    {
        std::vector<Ogre::String> result;
        const Ogre::StringVector parts = Ogre::StringUtil::split(this->damageTextures->getString(), ";");
        for (Ogre::String part : parts)
        {
            Ogre::StringUtil::trim(part);
            if (false == part.empty())
            {
                result.push_back(part);
            }
        }
        return result;
    }

    unsigned int PhysicsCrumbleComponent::computeDamageStage(void) const
    {
        const size_t textureCount = this->getDamageTextureList().size();
        const Ogre::Real startEnergy = this->energy->getReal();
        if (0 == textureCount || startEnergy <= 0.0f)
        {
            return 0;
        }

        // n textures: the energy in n + 1 equal parts, each part that is gone is one stage more. A small epsilon, so that e.g. 2 of 3 is not 1.9999 parts.
        const Ogre::Real lost = 1.0f - std::max(0.0f, this->remainingEnergy) / startEnergy;
        const int stage = static_cast<int>(std::floor(lost * static_cast<Ogre::Real>(textureCount + 1) + 0.0001f));
        return static_cast<unsigned int>(std::max(0, std::min(stage, static_cast<int>(textureCount))));
    }

    void PhysicsCrumbleComponent::updateDamageLook(bool force)
    {
        if (false == this->isSimulating || nullptr == this->gameObjectPtr)
        {
            return;
        }

        const unsigned int stage = this->computeDamageStage();
        if (false == force && stage == this->damageStage)
        {
            return;
        }
        this->damageStage = stage;

        Ogre::String textureName;
        if (stage > 0)
        {
            const std::vector<Ogre::String> textures = this->getDamageTextureList();
            textureName = textures[std::min(static_cast<size_t>(stage), textures.size()) - 1];
        }

        Ogre::Item* ownerItem = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        GraphicsModule::RenderCommand renderCommand = [this, ownerItem, textureName]()
        {
            this->applyDamageTextureInternal(ownerItem, textureName);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PhysicsCrumbleComponent::updateDamageLook");
    }

    void PhysicsCrumbleComponent::preloadDamageTextures(void)
    {
        const std::vector<Ogre::String> textures = this->getDamageTextureList();
        if (true == textures.empty())
        {
            return;
        }

        GraphicsModule::RenderCommand renderCommand = [textures]()
        {
            Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
            for (const Ogre::String& textureName : textures)
            {
                if (false == Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(textureName))
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsCrumbleComponent] Damage texture: '" + textureName + "' does not exist in any resource group!");
                    continue;
                }
                try
                {
                    Ogre::TextureGpu* texture = textureManager->createOrRetrieveTexture(textureName, Ogre::GpuPageOutStrategy::SaveToSystemRam, Ogre::TextureFlags::PrefersLoadingFromFileAsSRGB, Ogre::TextureTypes::Type2D,
                        Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, static_cast<Ogre::uint32>(Ogre::TextureFilter::FilterTypes::TypeGenerateDefaultMipmaps), 0u);
                    if (nullptr != texture)
                    {
                        texture->scheduleTransitionTo(Ogre::GpuResidency::Resident);
                    }
                }
                catch (const Ogre::Exception& exception)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsCrumbleComponent] Could not load damage texture: '" + textureName + "': " + exception.getDescription());
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PhysicsCrumbleComponent::preloadDamageTextures");
    }

    void PhysicsCrumbleComponent::applyDamageTextureInternal(Ogre::Item* ownerItem, const Ogre::String& textureName)
    {
        // RUNS ON RENDER THREAD!
        if (true == textureName.empty())
        {
            this->restoreDamageLookInternal();
            return;
        }

        if (nullptr == ownerItem || 0 == ownerItem->getNumSubItems())
        {
            return;
        }

        // Another item than the one with the clone (e.g. a rebuilt block mesh): start again.
        if (nullptr != this->damageItem && ownerItem != this->damageItem)
        {
            this->restoreDamageLookInternal();
        }

        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();

        // First time: an own clone of the datablock, the original is shared by many objects (all blocks with that look would crack else).
        if (true == this->damageCloneName.empty())
        {
            Ogre::HlmsDatablock* original = ownerItem->getSubItem(0)->getDatablock();
            Ogre::HlmsPbsDatablock* originalPbs = dynamic_cast<Ogre::HlmsPbsDatablock*>(original);
            if (nullptr == originalPbs)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsCrumbleComponent] Damage textures need a pbs datablock for game object: " + this->gameObjectPtr->getName());
                return;
            }

            const Ogre::String cloneName = "CrumbleDamage_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
            Ogre::HlmsDatablock* clone = hlmsManager->getDatablockNoDefault(cloneName);
            if (nullptr == clone)
            {
                clone = originalPbs->clone(cloneName);
            }

            // Only the sub items with the look of the first one (e.g. the sides of a block, not its own top datablock).
            const size_t subItemCount = ownerItem->getNumSubItems();
            this->damageOriginalDatablocks.assign(subItemCount, nullptr);
            for (size_t i = 0; i < subItemCount; ++i)
            {
                Ogre::SubItem* subItem = ownerItem->getSubItem(i);
                if (original == subItem->getDatablock())
                {
                    this->damageOriginalDatablocks[i] = original;
                    subItem->setDatablock(clone);
                }
            }

            this->damageItem = ownerItem;
            this->damageCloneName = cloneName;
        }

        Ogre::HlmsPbsDatablock* clone = dynamic_cast<Ogre::HlmsPbsDatablock*>(hlmsManager->getDatablockNoDefault(this->damageCloneName));
        if (nullptr == clone)
        {
            return;
        }

        if (false == Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(textureName))
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsCrumbleComponent] Damage texture: '" + textureName + "' does not exist in any resource group! Game object: " + this->gameObjectPtr->getName());
            return;
        }

        try
        {
            Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();

            Ogre::uint32 textureFlags = 0;
            if (true == clone->suggestUsingSRGB(Ogre::PBSM_DIFFUSE))
            {
                textureFlags |= Ogre::TextureFlags::PrefersLoadingFromFileAsSRGB;
            }
            Ogre::uint32 filters = Ogre::TextureFilter::FilterTypes::TypeGenerateDefaultMipmaps;
            filters |= clone->suggestFiltersForType(Ogre::PBSM_DIFFUSE);

            Ogre::TextureGpu* texture =
                textureManager->createOrRetrieveTexture(textureName, Ogre::GpuPageOutStrategy::SaveToSystemRam, textureFlags, Ogre::TextureTypes::Type2D, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, filters, 0u);
            if (nullptr == texture)
            {
                return;
            }
            texture->scheduleTransitionTo(Ogre::GpuResidency::Resident);

            // Same sampling (wrap, filter) as the texture before.
            Ogre::HlmsSamplerblock samplerblock;
            const Ogre::HlmsSamplerblock* oldSamplerblock = clone->getSamplerblock(Ogre::PBSM_DIFFUSE);
            if (nullptr != oldSamplerblock)
            {
                samplerblock = *oldSamplerblock;
            }
            else
            {
                samplerblock.mU = Ogre::TAM_WRAP;
                samplerblock.mV = Ogre::TAM_WRAP;
                samplerblock.mW = Ogre::TAM_WRAP;
                samplerblock.mMinFilter = Ogre::FO_ANISOTROPIC;
                samplerblock.mMagFilter = Ogre::FO_ANISOTROPIC;
                samplerblock.mMipFilter = Ogre::FO_ANISOTROPIC;
                samplerblock.mMaxAnisotropy = 1;
            }
            clone->setTexture(Ogre::PBSM_DIFFUSE, texture, &samplerblock);
        }
        catch (const Ogre::Exception& exception)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsCrumbleComponent] Could not set damage texture: '" + textureName + "': " + exception.getDescription());
        }
    }

    void PhysicsCrumbleComponent::restoreDamageLookInternal(void)
    {
        // RUNS ON RENDER THREAD!
        if (true == this->damageCloneName.empty())
        {
            return;
        }

        // Only when the item is still the one of the object (a rebuilt block mesh has its own datablocks again).
        Ogre::Item* currentItem = nullptr != this->gameObjectPtr ? this->gameObjectPtr->getMovableObject<Ogre::Item>() : nullptr;
        if (nullptr != this->damageItem && currentItem == this->damageItem)
        {
            const size_t subItemCount = std::min(this->damageItem->getNumSubItems(), this->damageOriginalDatablocks.size());
            for (size_t i = 0; i < subItemCount; ++i)
            {
                if (nullptr != this->damageOriginalDatablocks[i])
                {
                    this->damageItem->getSubItem(i)->setDatablock(this->damageOriginalDatablocks[i]);
                }
            }
        }

        // Pieces may still use the clone for their outer faces, then it stays (it is found again by its name).
        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();
        Ogre::HlmsDatablock* clone = hlmsManager->getDatablockNoDefault(this->damageCloneName);
        if (nullptr != clone && true == clone->getLinkedRenderables().empty())
        {
            clone->getCreator()->destroyDatablock(this->damageCloneName);
        }

        this->damageItem = nullptr;
        this->damageCloneName.clear();
        this->damageOriginalDatablocks.clear();
    }

    void PhysicsCrumbleComponent::restoreDamageLook(void)
    {
        this->damageStage = 0;

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->restoreDamageLookInternal();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsCrumbleComponent::restoreDamageLook");
    }

    void PhysicsCrumbleComponent::restoreOwner(void)
    {
        if (false == this->crumbled)
        {
            return;
        }
        this->crumbled = false;

        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        this->gameObjectPtr->setVisible(this->ownerWasVisible);

        PhysicsComponent* ownerPhysicsComponent = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsComponent>()).get();
        if (nullptr != ownerPhysicsComponent)
        {
            if (true == this->ownerBodyMoved && nullptr != ownerPhysicsComponent->getBody())
            {
                ownerPhysicsComponent->getBody()->setPositionOrientation(this->ownerBodyPosition, this->ownerBodyOrientation);
            }
            ownerPhysicsComponent->setCollidable(this->ownerWasCollidable);
        }
        this->ownerBodyMoved = false;
    }

    // =============================================================================
    // Setters and getters
    // =============================================================================

    void PhysicsCrumbleComponent::setEnergy(Ogre::Real energy)
    {
        this->energy->setValue(energy);
        this->remainingEnergy = energy;
        this->updateDamageLook(false);
    }

    Ogre::Real PhysicsCrumbleComponent::getEnergy(void) const
    {
        return this->energy->getReal();
    }

    Ogre::Real PhysicsCrumbleComponent::getRemainingEnergy(void) const
    {
        return this->remainingEnergy;
    }

    Ogre::Real PhysicsCrumbleComponent::getDistanceTo(const Ogre::Vector3& position) const
    {
        Ogre::Item* ownerItem = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr == ownerItem)
        {
            return this->gameObjectPtr->getPosition().distance(position);
        }

        // The point in the frame of the object, then the distance to its scaled bounding box.
        const Ogre::Aabb localAabb = ownerItem->getMesh()->getAabb();
        const Ogre::Vector3 ownerScale = this->gameObjectPtr->getScale();
        const Ogre::Vector3 boxMin = localAabb.getMinimum() * ownerScale;
        const Ogre::Vector3 boxMax = localAabb.getMaximum() * ownerScale;
        const Ogre::Vector3 local = this->gameObjectPtr->getOrientation().Inverse() * (position - this->gameObjectPtr->getPosition());

        Ogre::Vector3 outside = Ogre::Vector3::ZERO;
        for (size_t i = 0; i < 3; ++i)
        {
            if (local[i] < boxMin[i])
            {
                outside[i] = boxMin[i] - local[i];
            }
            else if (local[i] > boxMax[i])
            {
                outside[i] = local[i] - boxMax[i];
            }
        }
        return outside.length();
    }

    void PhysicsCrumbleComponent::setPieceCount(unsigned int pieceCount)
    {
        this->pieceCount->setValue(std::max(2u, std::min(64u, pieceCount)));
    }

    unsigned int PhysicsCrumbleComponent::getPieceCount(void) const
    {
        return this->pieceCount->getUInt();
    }

    void PhysicsCrumbleComponent::setPieceDensity(Ogre::Real pieceDensity)
    {
        this->pieceDensity->setValue(std::max(1.0f, pieceDensity));
    }

    Ogre::Real PhysicsCrumbleComponent::getPieceDensity(void) const
    {
        return this->pieceDensity->getReal();
    }

    void PhysicsCrumbleComponent::setBurstSpeed(Ogre::Real burstSpeed)
    {
        this->burstSpeed->setValue(burstSpeed);
    }

    Ogre::Real PhysicsCrumbleComponent::getBurstSpeed(void) const
    {
        return this->burstSpeed->getReal();
    }

    void PhysicsCrumbleComponent::setPieceLifeTime(Ogre::Real pieceLifeTime)
    {
        this->pieceLifeTime->setValue(std::max(0.0f, pieceLifeTime));
    }

    Ogre::Real PhysicsCrumbleComponent::getPieceLifeTime(void) const
    {
        return this->pieceLifeTime->getReal();
    }

    void PhysicsCrumbleComponent::setFadeTime(Ogre::Real fadeTime)
    {
        this->fadeTime->setValue(std::max(0.0f, fadeTime));
    }

    Ogre::Real PhysicsCrumbleComponent::getFadeTime(void) const
    {
        return this->fadeTime->getReal();
    }

    void PhysicsCrumbleComponent::setGravity(const Ogre::Vector3& gravity)
    {
        this->gravity->setValue(gravity);
    }

    Ogre::Vector3 PhysicsCrumbleComponent::getGravity(void) const
    {
        return this->gravity->getVector3();
    }

    void PhysicsCrumbleComponent::setInnerDatablock(const Ogre::String& innerDatablock)
    {
        this->innerDatablock->setValue(innerDatablock);
    }

    Ogre::String PhysicsCrumbleComponent::getInnerDatablock(void) const
    {
        return this->innerDatablock->getString();
    }

    void PhysicsCrumbleComponent::setDamageTextures(const Ogre::String& damageTextures)
    {
        this->damageTextures->setValue(damageTextures);

        // Changed while it runs (e.g. from lua): the look of the current energy with the new list.
        if (true == this->isSimulating)
        {
            this->preloadDamageTextures();
            this->updateDamageLook(true);
        }
    }

    Ogre::String PhysicsCrumbleComponent::getDamageTextures(void) const
    {
        return this->damageTextures->getString();
    }

    void PhysicsCrumbleComponent::setSeed(unsigned int seed)
    {
        this->seed->setValue(seed);
    }

    unsigned int PhysicsCrumbleComponent::getSeed(void) const
    {
        return this->seed->getUInt();
    }

    void PhysicsCrumbleComponent::reactOnCrumbled(luabind::object closureFunction)
    {
        if (false == PhysicsCrumbleComponent::isLuaFunction(closureFunction))
        {
            return;
        }

        this->crumbledClosureFunction = closureFunction;
    }

    bool PhysicsCrumbleComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // One crumble per game object, and it needs something to cut and something that collides.
        return 0 == gameObject->getComponentCount<PhysicsCrumbleComponent>() && gameObject->getComponentCount<PhysicsComponent>() > 0;
    }

    // =============================================================================
    // Lua registration part
    // =============================================================================

    PhysicsCrumbleComponent* getPhysicsCrumbleComponent(GameObject* gameObject)
    {
        return makeStrongPtr<PhysicsCrumbleComponent>(gameObject->getComponent<PhysicsCrumbleComponent>()).get();
    }

    PhysicsCrumbleComponent* getPhysicsCrumbleComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<PhysicsCrumbleComponent>(gameObject->getComponentFromName<PhysicsCrumbleComponent>(name)).get();
    }

    void PhysicsCrumbleComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<PhysicsCrumbleComponent, GameObjectComponent>("PhysicsCrumbleComponent")
                .def("setActivated", &PhysicsCrumbleComponent::setActivated)
                .def("isActivated", &PhysicsCrumbleComponent::isActivated)
                .def("hit", &PhysicsCrumbleComponent::hit)
                .def("hitFrom", &PhysicsCrumbleComponent::hitFrom)
                .def("crumble", &PhysicsCrumbleComponent::crumble)
                .def("isCrumbled", &PhysicsCrumbleComponent::isCrumbled)
                .def("setEnergy", &PhysicsCrumbleComponent::setEnergy)
                .def("getEnergy", &PhysicsCrumbleComponent::getEnergy)
                .def("getRemainingEnergy", &PhysicsCrumbleComponent::getRemainingEnergy)
                .def("getDistanceTo", &PhysicsCrumbleComponent::getDistanceTo)
                .def("setPieceCount", &PhysicsCrumbleComponent::setPieceCount)
                .def("getPieceCount", &PhysicsCrumbleComponent::getPieceCount)
                .def("setBurstSpeed", &PhysicsCrumbleComponent::setBurstSpeed)
                .def("getBurstSpeed", &PhysicsCrumbleComponent::getBurstSpeed)
                .def("setDamageTextures", &PhysicsCrumbleComponent::setDamageTextures)
                .def("getDamageTextures", &PhysicsCrumbleComponent::getDamageTextures)
                .def("reactOnCrumbled", &PhysicsCrumbleComponent::reactOnCrumbled)];

        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "class inherits GameObjectComponent", PhysicsCrumbleComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "void setActivated(bool activated)", "A deactivated component ignores hits, crumble() still works.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "bool isActivated()", "Gets whether hits count.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "bool hit(number damage)", "A hit: costs the given energy. At 0 energy the object crumbles. Returns true, if it crumbled with this hit.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "bool hitFrom(number damage, Vector3 direction)",
            "Like hit, the pieces also fly in the direction of the blow (e.g. Vector3(attackDirectionX, 0, 0)). Returns true, if it crumbled with this hit.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "void crumble()", "Lets the object crumble at once.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "bool isCrumbled()", "Gets whether the object has crumbled.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "void setEnergy(number energy)", "Sets the energy (also what is left).");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "number getEnergy()", "Gets the energy it starts with.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "number getRemainingEnergy()", "Gets the energy it has left.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "number getDistanceTo(Vector3 position)",
            "Gets the distance of the world position to the object (its bounding box). 0 = inside or on its surface. E.g. whether a blow reaches it.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "void setPieceCount(unsigned int count)", "Sets into how many pieces it breaks (2 - 64).");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "unsigned int getPieceCount()", "Gets into how many pieces it breaks.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "void setBurstSpeed(number speed)", "Sets how fast (m/s) the pieces fly apart.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "number getBurstSpeed()", "Gets how fast the pieces fly apart.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "void setDamageTextures(string textures)",
            "Sets the textures the object gets while it loses energy, separated by ';', e.g. 'BlockDesertStrataCracked2_D.png'. Empty: it keeps its own texture.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "string getDamageTextures()", "Gets the damage textures, separated by ';'.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsCrumbleComponent", "void reactOnCrumbled(func closureFunction)",
            "Sets the function which is called when the object crumbles, e.g. for a sound. E.g. getPhysicsCrumbleComponent():reactOnCrumbled(function() ... end)");

        gameObjectClass.def("getPhysicsCrumbleComponentFromName", &getPhysicsCrumbleComponentFromName);
        gameObjectClass.def("getPhysicsCrumbleComponent", (PhysicsCrumbleComponent * (*)(GameObject*)) & getPhysicsCrumbleComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PhysicsCrumbleComponent getPhysicsCrumbleComponent()", "Gets the physics crumble component.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PhysicsCrumbleComponent getPhysicsCrumbleComponentFromName(string name)", "Gets the physics crumble component by name.");

        gameObjectControllerClass.def("castPhysicsCrumbleComponent", &GameObjectController::cast<PhysicsCrumbleComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "PhysicsCrumbleComponent castPhysicsCrumbleComponent(PhysicsCrumbleComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

}; // namespace end
