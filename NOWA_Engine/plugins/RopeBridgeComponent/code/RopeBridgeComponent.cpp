/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#include "NOWAPrecompiled.h"
#include "RopeBridgeComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/Events.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "modules/OgreNewtModule.h"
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

#include "OgreAbiUtils.h"

#include "OgreNewt_BasicJoints.h"
#include "OgreNewt_Body.h"
#include "OgreNewt_CollisionPrimitives.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    namespace
    {
        const size_t FLOATS_PER_VERTEX = 12u;
        // Segments around a rope and around a post
        const int ROPE_SEGMENTS = 6;
        const int POST_SEGMENTS = 10;
        // How deep the posts reach into the ground below the anchor
        const Ogre::Real POST_GROUND_DEPTH = 0.6f;
        // A rope texture repeats every this many meters along the rope
        const Ogre::Real ROPE_UV_LENGTH = 0.25f;
        // The narrowest bridge that is built
        const Ogre::Real MIN_SPAN = 0.5f;

        void addVertex(RopeBridgeComponent::MeshPart& part, const Ogre::Vector3& position, const Ogre::Vector3& normal, const Ogre::Vector3& tangent, Ogre::Real handedness, Ogre::Real u, Ogre::Real v)
        {
            part.vertices.push_back(position.x);
            part.vertices.push_back(position.y);
            part.vertices.push_back(position.z);
            part.vertices.push_back(normal.x);
            part.vertices.push_back(normal.y);
            part.vertices.push_back(normal.z);
            part.vertices.push_back(tangent.x);
            part.vertices.push_back(tangent.y);
            part.vertices.push_back(tangent.z);
            part.vertices.push_back(handedness);
            part.vertices.push_back(u);
            part.vertices.push_back(v);
        }

        Ogre::uint32 vertexCount(const RopeBridgeComponent::MeshPart& part)
        {
            return static_cast<Ogre::uint32>(part.vertices.size() / FLOATS_PER_VERTEX);
        }

        // One rectangle with the outward normal 'normal'. u runs along uAxis over uSize meters (mapped to 0 .. uRange), v along vAxis.
        void addQuad(RopeBridgeComponent::MeshPart& part, const Ogre::Vector3& centre, const Ogre::Vector3& normal, const Ogre::Vector3& uAxis, const Ogre::Vector3& vAxis, Ogre::Real uHalf, Ogre::Real vHalf, Ogre::Real uRange, Ogre::Real vRange)
        {
            const Ogre::uint32 base = vertexCount(part);
            // Handedness: the bitangent cross(normal, tangent) * w must point along increasing v
            const Ogre::Real handedness = (normal.crossProduct(uAxis).dotProduct(vAxis) >= 0.0f) ? 1.0f : -1.0f;

            addVertex(part, centre - uAxis * uHalf - vAxis * vHalf, normal, uAxis, handedness, 0.0f, 0.0f);
            addVertex(part, centre + uAxis * uHalf - vAxis * vHalf, normal, uAxis, handedness, uRange, 0.0f);
            addVertex(part, centre + uAxis * uHalf + vAxis * vHalf, normal, uAxis, handedness, uRange, vRange);
            addVertex(part, centre - uAxis * uHalf + vAxis * vHalf, normal, uAxis, handedness, 0.0f, vRange);

            // Counter clockwise seen from outside
            if (uAxis.crossProduct(vAxis).dotProduct(normal) >= 0.0f)
            {
                part.indices.insert(part.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
            }
            else
            {
                part.indices.insert(part.indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
            }
        }

        // A plank: x across (along the bridge), y up, z along the board. The wood grain of the texture runs along u, so u follows z on every long face.
        void addPlankBox(RopeBridgeComponent::MeshPart& part, const Ogre::Vector3& halfSize)
        {
            const Ogre::Real woodWidthRange = halfSize.x * 2.0f / 0.3f;
            const Ogre::Real edgeRange = halfSize.y * 2.0f / 0.3f;
            // Top and bottom
            addQuad(part, Ogre::Vector3(0.0f, halfSize.y, 0.0f), Ogre::Vector3::UNIT_Y, Ogre::Vector3::UNIT_Z, Ogre::Vector3::UNIT_X, halfSize.z, halfSize.x, 1.0f, woodWidthRange);
            addQuad(part, Ogre::Vector3(0.0f, -halfSize.y, 0.0f), Ogre::Vector3::NEGATIVE_UNIT_Y, Ogre::Vector3::UNIT_Z, Ogre::Vector3::UNIT_X, halfSize.z, halfSize.x, 1.0f, woodWidthRange);
            // Long sides (the faces the camera sees)
            addQuad(part, Ogre::Vector3(halfSize.x, 0.0f, 0.0f), Ogre::Vector3::UNIT_X, Ogre::Vector3::UNIT_Z, Ogre::Vector3::UNIT_Y, halfSize.z, halfSize.y, 1.0f, edgeRange);
            addQuad(part, Ogre::Vector3(-halfSize.x, 0.0f, 0.0f), Ogre::Vector3::NEGATIVE_UNIT_X, Ogre::Vector3::UNIT_Z, Ogre::Vector3::UNIT_Y, halfSize.z, halfSize.y, 1.0f, edgeRange);
            // Ends
            addQuad(part, Ogre::Vector3(0.0f, 0.0f, halfSize.z), Ogre::Vector3::UNIT_Z, Ogre::Vector3::UNIT_X, Ogre::Vector3::UNIT_Y, halfSize.x, halfSize.y, woodWidthRange * 0.25f, edgeRange);
            addQuad(part, Ogre::Vector3(0.0f, 0.0f, -halfSize.z), Ogre::Vector3::NEGATIVE_UNIT_Z, Ogre::Vector3::UNIT_X, Ogre::Vector3::UNIT_Y, halfSize.x, halfSize.y, woodWidthRange * 0.25f, edgeRange);
        }

        // A cylinder from a to b without caps. u runs along the cylinder (uLength meters per texture), v around it.
        void addCylinder(RopeBridgeComponent::MeshPart& part, const Ogre::Vector3& a, const Ogre::Vector3& b, Ogre::Real radius, int segments, Ogre::Real uLength, bool topCap)
        {
            Ogre::Vector3 axis = b - a;
            const Ogre::Real length = axis.normalise();
            if (length < 0.0001f || radius <= 0.0f)
            {
                return;
            }

            // Right handed: e1 x e2 = axis
            Ogre::Vector3 e1 = axis.perpendicular();
            e1.normalise();
            const Ogre::Vector3 e2 = axis.crossProduct(e1);

            const Ogre::uint32 base = vertexCount(part);
            const Ogre::Real uEnd = length / uLength;
            for (int i = 0; i <= segments; ++i)
            {
                const Ogre::Real angle = Ogre::Math::TWO_PI * static_cast<Ogre::Real>(i) / static_cast<Ogre::Real>(segments);
                const Ogre::Vector3 normal = e1 * Ogre::Math::Cos(angle) + e2 * Ogre::Math::Sin(angle);
                const Ogre::Vector3 around = e2 * Ogre::Math::Cos(angle) - e1 * Ogre::Math::Sin(angle);
                const Ogre::Real handedness = (normal.crossProduct(axis).dotProduct(around) >= 0.0f) ? 1.0f : -1.0f;
                const Ogre::Real v = static_cast<Ogre::Real>(i) / static_cast<Ogre::Real>(segments);
                addVertex(part, a + normal * radius, normal, axis, handedness, 0.0f, v);
                addVertex(part, b + normal * radius, normal, axis, handedness, uEnd, v);
            }
            for (int i = 0; i < segments; ++i)
            {
                const Ogre::uint32 a0 = base + i * 2;
                const Ogre::uint32 b0 = a0 + 1;
                const Ogre::uint32 a1 = a0 + 2;
                const Ogre::uint32 b1 = a0 + 3;
                // (a_i, a_i+1, b_i+1, b_i) is counter clockwise seen from outside
                part.indices.insert(part.indices.end(), {a0, a1, b1, a0, b1, b0});
            }

            if (true == topCap)
            {
                const Ogre::uint32 centreIndex = vertexCount(part);
                const Ogre::Real handedness = (axis.crossProduct(e1).dotProduct(e2) >= 0.0f) ? 1.0f : -1.0f;
                addVertex(part, b, axis, e1, handedness, 0.5f, 0.5f);
                for (int i = 0; i <= segments; ++i)
                {
                    const Ogre::Real angle = Ogre::Math::TWO_PI * static_cast<Ogre::Real>(i) / static_cast<Ogre::Real>(segments);
                    const Ogre::Real c = Ogre::Math::Cos(angle);
                    const Ogre::Real s = Ogre::Math::Sin(angle);
                    addVertex(part, b + (e1 * c + e2 * s) * radius, axis, e1, handedness, 0.5f + 0.5f * c, 0.5f + 0.5f * s);
                }
                for (int i = 0; i < segments; ++i)
                {
                    // Seen from above (along axis) e1 -> e2 is counter clockwise
                    part.indices.insert(part.indices.end(), {centreIndex, centreIndex + 1 + i, centreIndex + 2 + i});
                }
            }
        }

        // Appends 'source' transformed by rotation and translation to 'target'
        void appendTransformed(RopeBridgeComponent::MeshPart& target, const RopeBridgeComponent::MeshPart& source, const Ogre::Quaternion& rotation, const Ogre::Vector3& translation)
        {
            const Ogre::uint32 base = vertexCount(target);
            const size_t count = source.vertices.size() / FLOATS_PER_VERTEX;
            for (size_t i = 0; i < count; ++i)
            {
                const float* v = &source.vertices[i * FLOATS_PER_VERTEX];
                const Ogre::Vector3 position = rotation * Ogre::Vector3(v[0], v[1], v[2]) + translation;
                const Ogre::Vector3 normal = rotation * Ogre::Vector3(v[3], v[4], v[5]);
                const Ogre::Vector3 tangent = rotation * Ogre::Vector3(v[6], v[7], v[8]);
                addVertex(target, position, normal, tangent, v[9], v[10], v[11]);
            }
            for (size_t i = 0; i < source.indices.size(); ++i)
            {
                target.indices.push_back(base + source.indices[i]);
            }
        }

        Ogre::Vector2 bridgeCurve(const Ogre::Vector2& end, Ogre::Real sag, Ogre::Real t)
        {
            // Parabola from (0, 0) to end, 'sag' below the straight line in the middle
            return Ogre::Vector2(end.x * t, end.y * t - 4.0f * sag * t * (1.0f - t));
        }

        Ogre::Real curveLength(const Ogre::Vector2& end, Ogre::Real sag)
        {
            Ogre::Real length = 0.0f;
            Ogre::Vector2 previous = bridgeCurve(end, sag, 0.0f);
            const int steps = 512;
            for (int i = 1; i <= steps; ++i)
            {
                const Ogre::Vector2 point = bridgeCurve(end, sag, static_cast<Ogre::Real>(i) / static_cast<Ogre::Real>(steps));
                length += (point - previous).length();
                previous = point;
            }
            return length;
        }

        // Walks 'count' straight links of length 'pitch' along the curve. Returns the curve parameter where the last link ends,
        // or a value > 1 when the curve ended before (the chain is longer than the curve).
        Ogre::Real walkChain(const Ogre::Vector2& end, Ogre::Real sag, Ogre::Real pitch, unsigned int count, std::vector<Ogre::Vector2>* points)
        {
            Ogre::Real t = 0.0f;
            Ogre::Vector2 current = bridgeCurve(end, sag, 0.0f);
            if (nullptr != points)
            {
                points->clear();
                points->push_back(current);
            }

            for (unsigned int i = 0; i < count; ++i)
            {
                const Ogre::Vector2 last = bridgeCurve(end, sag, 1.0f);
                if ((last - current).length() < pitch)
                {
                    // Not enough curve left for the remaining links
                    return 1.0f + static_cast<Ogre::Real>(count - i);
                }

                Ogre::Real low = t;
                Ogre::Real high = 1.0f;
                for (int k = 0; k < 40; ++k)
                {
                    const Ogre::Real middle = (low + high) * 0.5f;
                    if ((bridgeCurve(end, sag, middle) - current).length() < pitch)
                    {
                        low = middle;
                    }
                    else
                    {
                        high = middle;
                    }
                }
                t = (low + high) * 0.5f;
                current = bridgeCurve(end, sag, t);
                if (nullptr != points)
                {
                    points->push_back(current);
                }
            }
            return t;
        }
    }

    RopeBridgeComponent::RopeBridgeComponent() :
        GameObjectComponent(),
        name("RopeBridgeComponent"),
        pitch(0.0f),
        usedPlankWidth(0.0f),
        postsItem(nullptr),
        deckItem(nullptr),
        simulating(false),
        activated(new Variant(RopeBridgeComponent::AttrActivated(), true, this->attributes)),
        endOffset(new Variant(RopeBridgeComponent::AttrEndOffset(), Ogre::Vector3(10.0f, 0.0f, 0.0f), this->attributes)),
        sag(new Variant(RopeBridgeComponent::AttrSag(), Ogre::Real(0.8f), this->attributes)),
        plankWidth(new Variant(RopeBridgeComponent::AttrPlankWidth(), Ogre::Real(0.3f), this->attributes)),
        plankGap(new Variant(RopeBridgeComponent::AttrPlankGap(), Ogre::Real(0.06f), this->attributes)),
        plankDepth(new Variant(RopeBridgeComponent::AttrPlankDepth(), Ogre::Real(1.4f), this->attributes)),
        plankThickness(new Variant(RopeBridgeComponent::AttrPlankThickness(), Ogre::Real(0.08f), this->attributes)),
        plankMass(new Variant(RopeBridgeComponent::AttrPlankMass(), Ogre::Real(5.0f), this->attributes)),
        maxBend(new Variant(RopeBridgeComponent::AttrMaxBend(), Ogre::Real(25.0f), this->attributes)),
        jointFriction(new Variant(RopeBridgeComponent::AttrJointFriction(), Ogre::Real(1.0f), this->attributes)),
        gravity(new Variant(RopeBridgeComponent::AttrGravity(), Ogre::Vector3(0.0f, -19.81f, 0.0f), this->attributes)),
        handrailHeight(new Variant(RopeBridgeComponent::AttrHandrailHeight(), Ogre::Real(1.0f), this->attributes)),
        suspenderEvery(new Variant(RopeBridgeComponent::AttrSuspenderEvery(), 3, this->attributes)),
        ropeRadius(new Variant(RopeBridgeComponent::AttrRopeRadius(), Ogre::Real(0.03f), this->attributes)),
        postHeight(new Variant(RopeBridgeComponent::AttrPostHeight(), Ogre::Real(1.3f), this->attributes)),
        postRadius(new Variant(RopeBridgeComponent::AttrPostRadius(), Ogre::Real(0.08f), this->attributes)),
        plankDatablock(new Variant(RopeBridgeComponent::AttrPlankDatablock(), Ogre::String("bridgePlank"), this->attributes)),
        ropeDatablock(new Variant(RopeBridgeComponent::AttrRopeDatablock(), Ogre::String("bridgeRope"), this->attributes)),
        postDatablock(new Variant(RopeBridgeComponent::AttrPostDatablock(), Ogre::String("bridgePlank"), this->attributes))
    {
        this->activated->setDescription("Deactivated, the bridge is not simulated: it stays in its rest pose and nothing swings.");
        this->endOffset->setDescription("Position of the right anchor relative to this game object (the left anchor), in local x/y. z is ignored, the bridge lies in the play plane.");
        this->sag->setDescription("How far in meters the bridge hangs below the straight line between both anchors in the middle. 0 = tight (still a little slack is kept).");
        this->plankWidth->setDescription("Width of a plank in meters along the bridge.");
        this->plankGap->setDescription("Gap in meters between two planks. The plank count follows from the rope length, the gap is adjusted slightly.");
        this->plankDepth->setDescription("Length of a plank in meters across the bridge (along z, into the screen).");
        this->plankThickness->setDescription("Thickness of a plank in meters.");
        this->plankMass->setDescription("Mass of one plank in kg. Heavier planks give way less under the player and swing calmer.");
        this->maxBend->setDescription("Max angle in degrees between two neighbouring planks (and between the outer planks and the anchors). Keeps the chain from folding.");
        this->jointFriction->setDescription("Friction of every joint. The higher, the sooner the bridge stops swinging. 0 = swings freely.");
        this->gravity->setDescription("Gravity of the planks in m/s^2.");
        this->handrailHeight->setDescription("Height of the handrail ropes above the planks in meters. 0 = no handrails and no suspenders.");
        this->suspenderEvery->setDescription("Every n-th plank gets the two vertical ropes from the plank up to the handrails. 0 = none.");
        this->ropeRadius->setDescription("Radius of all ropes in meters.");
        this->postHeight->setDescription("Height of the four anchor posts above the anchors in meters. They reach " + Ogre::StringConverter::toString(POST_GROUND_DEPTH) + " m into the ground. Raised to the handrail height automatically.");
        this->postRadius->setDescription("Radius of the anchor posts in meters.");
        this->plankDatablock->setDescription("Datablock of the planks, e.g. bridgePlank from Canyon.material.json.");
        this->ropeDatablock->setDescription("Datablock of the ropes, e.g. bridgeRope from Canyon.material.json.");
        this->postDatablock->setDescription("Datablock of the anchor posts.");
    }

    RopeBridgeComponent::~RopeBridgeComponent(void)
    {
    }

    const Ogre::String& RopeBridgeComponent::getName() const
    {
        return this->name;
    }

    void RopeBridgeComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<RopeBridgeComponent>(RopeBridgeComponent::getStaticClassId(), RopeBridgeComponent::getStaticClassName());
    }

    void RopeBridgeComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool RopeBridgeComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "EndOffset")
        {
            this->endOffset->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3(10.0f, 0.0f, 0.0f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Sag")
        {
            this->sag->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.8f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PlankWidth")
        {
            this->plankWidth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.3f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PlankGap")
        {
            this->plankGap->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.06f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PlankDepth")
        {
            this->plankDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.4f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PlankThickness")
        {
            this->plankThickness->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.08f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PlankMass")
        {
            this->plankMass->setValue(XMLConverter::getAttribReal(propertyElement, "data", 5.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MaxBend")
        {
            this->maxBend->setValue(XMLConverter::getAttribReal(propertyElement, "data", 25.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "JointFriction")
        {
            this->jointFriction->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Gravity")
        {
            this->gravity->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3(0.0f, -19.81f, 0.0f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "HandrailHeight")
        {
            this->handrailHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SuspenderEvery")
        {
            this->suspenderEvery->setValue(XMLConverter::getAttribInt(propertyElement, "data", 3));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RopeRadius")
        {
            this->ropeRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.03f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PostHeight")
        {
            this->postHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.3f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PostRadius")
        {
            this->postRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.08f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PlankDatablock")
        {
            this->plankDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RopeDatablock")
        {
            this->ropeDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PostDatablock")
        {
            this->postDatablock->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr RopeBridgeComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        RopeBridgeComponentPtr clonedCompPtr(boost::make_shared<RopeBridgeComponent>());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        // The values directly: the setters rebuild the meshes, the clone has none yet (postInit builds them)
        clonedCompPtr->activated->setValue(this->activated->getBool());
        clonedCompPtr->endOffset->setValue(this->endOffset->getVector3());
        clonedCompPtr->sag->setValue(this->sag->getReal());
        clonedCompPtr->plankWidth->setValue(this->plankWidth->getReal());
        clonedCompPtr->plankGap->setValue(this->plankGap->getReal());
        clonedCompPtr->plankDepth->setValue(this->plankDepth->getReal());
        clonedCompPtr->plankThickness->setValue(this->plankThickness->getReal());
        clonedCompPtr->plankMass->setValue(this->plankMass->getReal());
        clonedCompPtr->maxBend->setValue(this->maxBend->getReal());
        clonedCompPtr->jointFriction->setValue(this->jointFriction->getReal());
        clonedCompPtr->gravity->setValue(this->gravity->getVector3());
        clonedCompPtr->handrailHeight->setValue(this->handrailHeight->getReal());
        clonedCompPtr->suspenderEvery->setValue(this->suspenderEvery->getInt());
        clonedCompPtr->ropeRadius->setValue(this->ropeRadius->getReal());
        clonedCompPtr->postHeight->setValue(this->postHeight->getReal());
        clonedCompPtr->postRadius->setValue(this->postRadius->getReal());
        clonedCompPtr->plankDatablock->setValue(this->plankDatablock->getString());
        clonedCompPtr->ropeDatablock->setValue(this->ropeDatablock->getString());
        clonedCompPtr->postDatablock->setValue(this->postDatablock->getString());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool RopeBridgeComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[RopeBridgeComponent] Init component for game object: " + this->gameObjectPtr->getName());

        const Ogre::String id = Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        this->postsMeshName = "RopeBridgePosts_" + id;
        this->deckMeshName = "RopeBridgeDeck_" + id;
        this->plankMeshName = "RopeBridgePlank_" + id;
        this->plankSuspenderMeshName = "RopeBridgePlankSuspender_" + id;

        // A cloned game object can still carry the items of the original on its scene node (internalClone), they are not ours
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            Ogre::SceneNode* sceneNode = this->gameObjectPtr->getSceneNode();
            if (nullptr == sceneNode)
            {
                return;
            }
            std::vector<Ogre::Item*> itemsToDestroy;
            Ogre::SceneNode::ObjectIterator objectIterator = sceneNode->getAttachedObjectIterator();
            while (objectIterator.hasMoreElements())
            {
                Ogre::Item* item = dynamic_cast<Ogre::Item*>(objectIterator.getNext());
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
            this->gameObjectPtr->nullMovableObject();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "RopeBridgeComponent::postInit");

        this->rebuildMeshes();
        return true;
    }

    bool RopeBridgeComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->simulating = true;
        if (true == this->activated->getBool())
        {
            this->createSimulation();
        }
        return true;
    }

    bool RopeBridgeComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->simulating = false;
        this->destroySimulation();
        return true;
    }

    void RopeBridgeComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[RopeBridgeComponent] Removing rope bridge of game object: " + this->gameObjectPtr->getName());

        this->destroySimulation();
        this->destroyMeshes();
    }

    void RopeBridgeComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // Nothing per frame: the planks are moved by their bodies (render callback), the ropes are part of the planks
    }

    void RopeBridgeComponent::computeLayout(void)
    {
        this->jointPoints.clear();
        this->plankPoses.clear();

        Ogre::Vector2 end(this->endOffset->getVector3().x, this->endOffset->getVector3().y);
        if (end.x < MIN_SPAN)
        {
            end.x = MIN_SPAN;
        }

        const Ogre::Real width = std::max(0.05f, this->plankWidth->getReal());
        const Ogre::Real gap = std::max(0.0f, this->plankGap->getReal());
        // A completely tight chain cannot hang between both anchors, a little slack is always kept
        const Ogre::Real wantedSag = std::max(0.02f * end.length(), this->sag->getReal());

        // The rope length follows from the sag, the plank count from the rope length
        const Ogre::Real ropeLength = curveLength(end, wantedSag);
        unsigned int count = static_cast<unsigned int>(std::max(2.0f, Ogre::Math::Floor(ropeLength / (width + gap) + 0.5f)));
        this->pitch = ropeLength / static_cast<Ogre::Real>(count);
        this->usedPlankWidth = std::min(width, this->pitch * 0.95f);

        // The planks are straight links: find the sag at which exactly 'count' links of 'pitch' reach the right anchor
        Ogre::Real low = 0.0f;
        Ogre::Real high = std::max(1.0f, ropeLength);
        for (int i = 0; i < 60; ++i)
        {
            const Ogre::Real middle = (low + high) * 0.5f;
            const Ogre::Real reached = walkChain(end, middle, this->pitch, count, nullptr);
            if (reached > 1.0f)
            {
                // The chain did not fit on the curve: more sag
                low = middle;
            }
            else
            {
                high = middle;
            }
        }
        walkChain(end, high, this->pitch, count, &this->jointPoints);
        if (this->jointPoints.size() != count + 1)
        {
            this->jointPoints.clear();
            return;
        }
        // The last link ends on the anchor (the rest error of the search is far below a millimeter)
        this->jointPoints.back() = end;

        const int every = this->suspenderEvery->getInt();
        for (unsigned int i = 0; i < count; ++i)
        {
            const Ogre::Vector2 a = this->jointPoints[i];
            const Ogre::Vector2 b = this->jointPoints[i + 1];
            PlankPose pose;
            pose.centre = (a + b) * 0.5f;
            pose.angle = Ogre::Math::ATan2(b.y - a.y, b.x - a.x).valueRadians();
            // The middle of the bridge gets one, then every n-th to both sides
            pose.hasSuspender = every > 0 && 0 == (static_cast<int>(i) - static_cast<int>(count / 2)) % every;
            this->plankPoses.push_back(pose);
        }
    }

    void RopeBridgeComponent::rebuildMeshes(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        this->computeLayout();

        // Geometry on the logic thread, in the space of a plank (x along the bridge, y up, z across) and of the game object
        const Ogre::Real thickness = std::max(0.01f, this->plankThickness->getReal());
        const Ogre::Real depth = std::max(0.2f, this->plankDepth->getReal());
        const Ogre::Real ropeR = std::max(0.005f, this->ropeRadius->getReal());
        const Ogre::Real railHeight = std::max(0.0f, this->handrailHeight->getReal());
        const Ogre::Real ropeZ = depth * 0.5f - ropeR;
        const Ogre::Real halfPitch = this->pitch * 0.5f;

        MeshPart plankWood;
        MeshPart plankRope;
        addPlankBox(plankWood, Ogre::Vector3(this->usedPlankWidth * 0.5f, thickness * 0.5f, depth * 0.5f));
        for (int side = -1; side <= 1; side += 2)
        {
            const Ogre::Real z = ropeZ * static_cast<Ogre::Real>(side);
            // Carrying rope under the plank ends, over the whole pitch, so it closes the gaps
            addCylinder(plankRope, Ogre::Vector3(-halfPitch, -thickness * 0.5f - ropeR, z), Ogre::Vector3(halfPitch, -thickness * 0.5f - ropeR, z), ropeR, ROPE_SEGMENTS, ROPE_UV_LENGTH, false);
            if (railHeight > 0.0f)
            {
                addCylinder(plankRope, Ogre::Vector3(-halfPitch, railHeight, z), Ogre::Vector3(halfPitch, railHeight, z), ropeR, ROPE_SEGMENTS, ROPE_UV_LENGTH, false);
            }
        }

        MeshPart suspenderRope = plankRope;
        if (railHeight > 0.0f)
        {
            for (int side = -1; side <= 1; side += 2)
            {
                const Ogre::Real z = ropeZ * static_cast<Ogre::Real>(side);
                addCylinder(suspenderRope, Ogre::Vector3(0.0f, -thickness * 0.5f - ropeR, z), Ogre::Vector3(0.0f, railHeight, z), ropeR * 0.8f, ROPE_SEGMENTS, ROPE_UV_LENGTH, false);
            }
        }

        // Rest pose of the whole deck in the space of the game object
        MeshPart deckWood;
        MeshPart deckRope;
        for (size_t i = 0; i < this->plankPoses.size(); ++i)
        {
            const PlankPose& pose = this->plankPoses[i];
            const Ogre::Quaternion rotation(Ogre::Radian(pose.angle), Ogre::Vector3::UNIT_Z);
            const Ogre::Vector3 translation(pose.centre.x, pose.centre.y, 0.0f);
            appendTransformed(deckWood, plankWood, rotation, translation);
            appendTransformed(deckRope, true == pose.hasSuspender ? suspenderRope : plankRope, rotation, translation);
        }

        // Four posts: at both anchors on both sides
        MeshPart postWood;
        if (false == this->jointPoints.empty())
        {
            const Ogre::Real postR = std::max(0.01f, this->postRadius->getReal());
            const Ogre::Real postTop = std::max(this->postHeight->getReal(), railHeight + 0.15f);
            const Ogre::Vector2 anchors[2] = {this->jointPoints.front(), this->jointPoints.back()};
            for (int a = 0; a < 2; ++a)
            {
                for (int side = -1; side <= 1; side += 2)
                {
                    const Ogre::Real z = (ropeZ + postR) * static_cast<Ogre::Real>(side);
                    addCylinder(postWood, Ogre::Vector3(anchors[a].x, anchors[a].y - POST_GROUND_DEPTH, z), Ogre::Vector3(anchors[a].x, anchors[a].y + postTop, z), postR, POST_SEGMENTS, 1.0f, true);
                }
            }
        }

        this->destroyMeshes();

        GraphicsModule::RenderCommand renderCommand = [this, plankWood, plankRope, suspenderRope, deckWood, deckRope, postWood]()
        {
            MeshPart postParts[1] = {postWood};
            MeshPart deckParts[2] = {deckWood, deckRope};
            MeshPart plankParts[2] = {plankWood, plankRope};
            MeshPart suspenderParts[2] = {plankWood, suspenderRope};

            Ogre::MeshPtr postsMesh = this->createMesh(this->postsMeshName, postParts, 1);
            Ogre::MeshPtr deckMesh = this->createMesh(this->deckMeshName, deckParts, 2);
            this->plankMesh = this->createMesh(this->plankMeshName, plankParts, 2);
            this->plankSuspenderMesh = this->createMesh(this->plankSuspenderMeshName, suspenderParts, 2);

            Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
            Ogre::SceneNode* sceneNode = this->gameObjectPtr->getSceneNode();
            const Ogre::SceneMemoryMgrTypes memoryType = true == sceneNode->isStatic() ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC;
            const Ogre::String deckDatablocks[2] = {this->plankDatablock->getString(), this->ropeDatablock->getString()};
            const Ogre::String postDatablocks[1] = {this->postDatablock->getString()};

            if (false == postsMesh.isNull())
            {
                this->postsItem = sceneManager->createItem(postsMesh, memoryType);
                this->postsItem->setName(this->gameObjectPtr->getName());
                this->postsItem->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                this->postsItem->setQueryFlags(this->gameObjectPtr->getCategoryId());
                this->postsItem->setCastShadows(this->gameObjectPtr->getCastShadows());
                this->applyDatablocks(this->postsItem, postDatablocks, 1);
                sceneNode->attachObject(this->postsItem);

                // The posts are the movable object of the game object: selection, bounds and gizmo
                this->gameObjectPtr->setDoNotDestroyMovableObject(true);
                this->gameObjectPtr->init(this->postsItem);
            }

            if (false == deckMesh.isNull())
            {
                this->deckItem = sceneManager->createItem(deckMesh, memoryType);
                this->deckItem->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                this->deckItem->setQueryFlags(this->gameObjectPtr->getCategoryId());
                this->deckItem->setCastShadows(this->gameObjectPtr->getCastShadows());
                // Clicking the deck selects the game object
                this->deckItem->getUserObjectBindings().setUserAny(Ogre::Any(this->gameObjectPtr.get()));
                this->applyDatablocks(this->deckItem, deckDatablocks, 2);
                sceneNode->attachObject(this->deckItem);
            }

            if (Ogre::SCENE_STATIC == memoryType)
            {
                if (nullptr != this->postsItem)
                {
                    sceneManager->notifyStaticAabbDirty(this->postsItem);
                }
                if (nullptr != this->deckItem)
                {
                    sceneManager->notifyStaticAabbDirty(this->deckItem);
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "RopeBridgeComponent::rebuildMeshes");

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[RopeBridgeComponent] " + this->gameObjectPtr->getName() + ": " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->plankPoses.size())) + " planks, pitch " + Ogre::StringConverter::toString(this->pitch));
    }

    void RopeBridgeComponent::destroyMeshes(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
            Ogre::SceneNode* sceneNode = this->gameObjectPtr->getSceneNode();

            if (nullptr != this->postsItem)
            {
                if (nullptr != sceneNode)
                {
                    sceneNode->detachObject(this->postsItem);
                }
                sceneManager->destroyItem(this->postsItem);
                this->postsItem = nullptr;
                this->gameObjectPtr->nullMovableObject();
            }
            if (nullptr != this->deckItem)
            {
                if (nullptr != sceneNode)
                {
                    sceneNode->detachObject(this->deckItem);
                }
                sceneManager->destroyItem(this->deckItem);
                this->deckItem = nullptr;
            }

            this->plankMesh.reset();
            this->plankSuspenderMesh.reset();
            this->removeMesh(this->postsMeshName);
            this->removeMesh(this->deckMeshName);
            this->removeMesh(this->plankMeshName);
            this->removeMesh(this->plankSuspenderMeshName);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "RopeBridgeComponent::destroyMeshes");
    }

    void RopeBridgeComponent::removeMesh(const Ogre::String& meshName)
    {
        // RUNS ON RENDER THREAD!
        if (true == meshName.empty())
        {
            return;
        }
        Ogre::ResourcePtr existing = Ogre::MeshManager::getSingleton().getByName(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
        if (false == existing.isNull())
        {
            Ogre::MeshManager::getSingleton().remove(existing->getHandle());
        }
    }

    Ogre::MeshPtr RopeBridgeComponent::createMesh(const Ogre::String& meshName, MeshPart* parts, size_t partCount)
    {
        // RUNS ON RENDER THREAD!
        this->removeMesh(meshName);

        bool hasGeometry = false;
        for (size_t p = 0; p < partCount; ++p)
        {
            hasGeometry |= false == parts[p].indices.empty();
        }
        if (false == hasGeometry)
        {
            return Ogre::MeshPtr();
        }

        Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();
        Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().createManual(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, &NOWA::gDummyMeshLoader);
        mesh->_setVaoManager(vaoManager);

        Ogre::Vector3 aabbMin(std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
        Ogre::Vector3 aabbMax(-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max());

        Ogre::VertexElement2Vec elements;
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
        elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

        for (size_t p = 0; p < partCount; ++p)
        {
            const MeshPart& part = parts[p];
            const size_t numVertices = part.vertices.size() / FLOATS_PER_VERTEX;

            // Every part becomes a sub mesh, an empty one gets a degenerated triangle so the datablock order stays the same
            std::vector<float> vertices = part.vertices;
            std::vector<Ogre::uint32> indices = part.indices;
            if (true == indices.empty())
            {
                vertices.assign(FLOATS_PER_VERTEX, 0.0f);
                vertices[5] = 1.0f;
                vertices[6] = 1.0f;
                vertices[9] = 1.0f;
                indices.assign({0u, 0u, 0u});
            }
            const size_t vertexCountToUpload = vertices.size() / FLOATS_PER_VERTEX;

            for (size_t i = 0; i < numVertices; ++i)
            {
                const Ogre::Vector3 position(part.vertices[i * FLOATS_PER_VERTEX + 0], part.vertices[i * FLOATS_PER_VERTEX + 1], part.vertices[i * FLOATS_PER_VERTEX + 2]);
                aabbMin.makeFloor(position);
                aabbMax.makeCeil(position);
            }

            float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertices.size() * sizeof(float), Ogre::MEMCATEGORY_GEOMETRY));
            memcpy(vertexData, vertices.data(), vertices.size() * sizeof(float));
            Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(indices.size() * sizeof(Ogre::uint32), Ogre::MEMCATEGORY_GEOMETRY));
            memcpy(indexData, indices.data(), indices.size() * sizeof(Ogre::uint32));

            Ogre::VertexBufferPacked* vertexBuffer = nullptr;
            Ogre::IndexBufferPacked* indexBuffer = nullptr;
            try
            {
                vertexBuffer = vaoManager->createVertexBuffer(elements, vertexCountToUpload, Ogre::BT_IMMUTABLE, vertexData, true);
                indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, indices.size(), Ogre::BT_IMMUTABLE, indexData, true);
            }
            catch (const Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[RopeBridgeComponent] Failed to create buffers: " + e.getDescription());
                Ogre::MeshManager::getSingleton().remove(mesh->getHandle());
                return Ogre::MeshPtr();
            }

            Ogre::VertexBufferPackedVec vertexBuffers;
            vertexBuffers.push_back(vertexBuffer);
            Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

            Ogre::SubMesh* subMesh = mesh->createSubMesh();
            subMesh->mVao[Ogre::VpNormal].push_back(vao);
            subMesh->mVao[Ogre::VpShadow].push_back(vao);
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
        return mesh;
    }

    void RopeBridgeComponent::applyDatablocks(Ogre::Item* item, const Ogre::String* datablockNames, size_t count)
    {
        // RUNS ON RENDER THREAD!
        for (size_t i = 0; i < count && i < item->getNumSubItems(); ++i)
        {
            if (true == datablockNames[i].empty())
            {
                continue;
            }
            Ogre::HlmsDatablock* datablock = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(datablockNames[i]);
            if (nullptr != datablock)
            {
                item->getSubItem(i)->setDatablock(datablock);
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[RopeBridgeComponent] Datablock '" + datablockNames[i] + "' not found, keeping the default material.");
            }
        }
    }

    void RopeBridgeComponent::setRestDeckVisible(bool visible)
    {
        GraphicsModule::RenderCommand renderCommand = [this, visible]()
        {
            if (nullptr == this->deckItem)
            {
                return;
            }
            this->deckItem->setVisible(visible);
            if (true == this->deckItem->isStatic())
            {
                this->gameObjectPtr->getSceneManager()->notifyStaticAabbDirty(this->deckItem);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "RopeBridgeComponent::setRestDeckVisible");
    }

    void RopeBridgeComponent::createSimulation(void)
    {
        this->destroySimulation();

        OgreNewt::World* ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();
        if (nullptr == ogreNewt || true == this->plankPoses.empty())
        {
            return;
        }

        // The bodies live in world space, built from the transform of the game object at connect
        const Ogre::Vector3 bridgePosition = this->gameObjectPtr->getPosition();
        const Ogre::Quaternion bridgeOrientation = this->gameObjectPtr->getOrientation();
        const Ogre::Vector3 pin = bridgeOrientation * Ogre::Vector3::UNIT_Z;

        this->planks.resize(this->plankPoses.size());

        // Nodes and items on the render thread. The nodes are dynamic children of the root, the bodies drive them.
        GraphicsModule::RenderCommand renderCommand = [this, bridgePosition, bridgeOrientation]()
        {
            Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
            const Ogre::String datablocks[2] = {this->plankDatablock->getString(), this->ropeDatablock->getString()};

            for (size_t i = 0; i < this->plankPoses.size(); ++i)
            {
                const PlankPose& pose = this->plankPoses[i];
                Plank& plank = this->planks[i];

                Ogre::MeshPtr mesh = true == pose.hasSuspender ? this->plankSuspenderMesh : this->plankMesh;
                if (true == mesh.isNull())
                {
                    continue;
                }

                plank.node = sceneManager->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_DYNAMIC);
                // The game object at the node: the ground rays of the player take the hit game object from the user any of the node (see
                // ProceduralTreeComponent walkable branches), without it the player stands on a plank "in the air".
                plank.node->getUserObjectBindings().setUserAny(Ogre::Any(this->gameObjectPtr.get()));
                plank.node->setPosition(bridgePosition + bridgeOrientation * Ogre::Vector3(pose.centre.x, pose.centre.y, 0.0f));
                plank.node->setOrientation(bridgeOrientation * Ogre::Quaternion(Ogre::Radian(pose.angle), Ogre::Vector3::UNIT_Z));

                plank.item = sceneManager->createItem(mesh, Ogre::SCENE_DYNAMIC);
                plank.item->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                plank.item->setQueryFlags(this->gameObjectPtr->getCategoryId());
                plank.item->setCastShadows(this->gameObjectPtr->getCastShadows());
                plank.item->getUserObjectBindings().setUserAny(Ogre::Any(this->gameObjectPtr.get()));
                this->applyDatablocks(plank.item, datablocks, 2);
                plank.node->attachObject(plank.item);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "RopeBridgeComponent::createSimulation");

        this->setRestDeckVisible(false);

        // Bodies and joints on the logic thread, like PhysicsActiveComponent
        const unsigned int categoryId = this->gameObjectPtr->getCategoryId();
        const OgreNewt::MaterialID* materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), ogreNewt);
        const Ogre::Real thickness = std::max(0.01f, this->plankThickness->getReal());
        const Ogre::Real depth = std::max(0.2f, this->plankDepth->getReal());
        const Ogre::Real mass = std::max(0.1f, this->plankMass->getReal());
        // The collision box is NOT the visual plank:
        //   - as long as the whole pitch (plank + gap), so there is no gap the player's capsule can slip through when the chain stretches
        //     under his weight (ND4 joints are soft, the gaps open),
        //   - at least COLLISION_MIN_THICKNESS thick and hanging down from the top of the plank (the top stays where the wood is). A plank of
        //     8 cm was tunneled by the landing player (ND4 has no continuous collision).
        // Neighbouring boxes touch at the ends; the joint between them disables their collision (setCollisionState(0) below).
        const Ogre::Real COLLISION_MIN_THICKNESS = 0.3f;
        const Ogre::Real collisionThickness = std::max(thickness, COLLISION_MIN_THICKNESS);
        const Ogre::Vector3 size(std::max(this->usedPlankWidth, this->pitch), collisionThickness, depth);
        const Ogre::Vector3 collisionOffset(0.0f, (thickness - collisionThickness) * 0.5f, 0.0f);
        // Box: m / 12 * (b^2 + c^2). Only the swing around the pin (local z) keeps the inertia of the box. Around x (tipping over along the bridge)
        // and y (turning) it is TIP_INERTIA_FACTOR times higher: the soft hinges then hardly let the plank tip, the player stays on it.
        // Replaces the UpVector joint per plank: together with the hinges it constrained the same two axes twice, and the solver fought itself
        // in the long chains (RopeBridge_0 / _1 in Level30 trembled). A higher inertia adds no constraint, nothing to fight.
        const Ogre::Real TIP_INERTIA_FACTOR = 25.0f;
        const Ogre::Vector3 inertia(TIP_INERTIA_FACTOR * mass / 12.0f * (size.y * size.y + size.z * size.z), TIP_INERTIA_FACTOR * mass / 12.0f * (size.x * size.x + size.z * size.z), mass / 12.0f * (size.x * size.x + size.y * size.y));

        for (size_t i = 0; i < this->planks.size(); ++i)
        {
            Plank& plank = this->planks[i];
            if (nullptr == plank.node)
            {
                continue;
            }
            const PlankPose& pose = this->plankPoses[i];

            OgreNewt::CollisionPtr collision(new OgreNewt::CollisionPrimitives::Box(ogreNewt, size, categoryId, Ogre::Quaternion::IDENTITY, collisionOffset));
            plank.body = new OgreNewt::Body(ogreNewt, this->gameObjectPtr->getSceneManager(), collision);
            NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->registerRenderCallbackForBody(plank.body);

            plank.body->setMassMatrix(mass, inertia);
            plank.body->setGravity(this->gravity->getVector3());
            plank.body->setStandardForceCallback();
            // Strong damping: a long chain of light links under soft joints rings (the "trembling" bridge). The swing under the player stays,
            // the high frequency shaking dies out.
            plank.body->setLinearDamping(0.5f);
            plank.body->setAngularDamping(Ogre::Vector3(2.0f, 2.0f, 2.0f));
            plank.body->setType(categoryId);
            plank.body->setMaterialGroupID(materialId);

            plank.body->attachNode(plank.node);
            plank.body->setPositionOrientation(bridgePosition + bridgeOrientation * Ogre::Vector3(pose.centre.x, pose.centre.y, 0.0f), bridgeOrientation * Ogre::Quaternion(Ogre::Radian(pose.angle), Ogre::Vector3::UNIT_Z));
        }

        // Joint 0 = first plank at the left anchor, joint i = plank i - 1 with plank i, last joint = last plank at the right anchor
        const Ogre::Real bend = this->maxBend->getReal();
        const Ogre::Real friction = this->jointFriction->getReal();
        const size_t plankCount = this->planks.size();
        this->joints.assign(plankCount + 1, nullptr);
        for (size_t j = 0; j <= plankCount; ++j)
        {
            OgreNewt::Body* child = (j < plankCount) ? this->planks[j].body : this->planks[plankCount - 1].body;
            OgreNewt::Body* parent = nullptr;
            if (j > 0 && j < plankCount)
            {
                parent = this->planks[j - 1].body;
            }
            if (nullptr == child || (j > 0 && j < plankCount && nullptr == parent))
            {
                continue;
            }

            const Ogre::Vector2& point = this->jointPoints[j];
            const Ogre::Vector3 jointPosition = bridgePosition + bridgeOrientation * Ogre::Vector3(point.x, point.y, 0.0f);

            OgreNewt::Hinge* hinge = new OgreNewt::Hinge(child, parent, jointPosition, pin);
            hinge->EnableLimits(bend > 0.0f);
            if (bend > 0.0f)
            {
                hinge->SetLimits(Ogre::Degree(-bend), Ogre::Degree(bend));
            }
            if (friction > 0.0f)
            {
                hinge->SetFriction(friction);
            }
            // Neighbouring planks never collide with each other (their boxes touch at the joint), else they push each other apart every step
            hinge->setCollisionState(0);
            // The whole chain as one ND4 skeleton, solved exactly instead of iteratively: with the soft iterative joints the long bridges
            // (Level30 RopeBridge_0/_1, Level38, 30+ planks) trembled all the time, the solver never converged over so many links. The two
            // anchors at the world make it a closed chain, ND4 takes the joint where both ends meet as its loop joint.
            hinge->setSolverModel(m_jointkinematicOpenLoop);
            this->joints[j] = hinge;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[RopeBridgeComponent] " + this->gameObjectPtr->getName() + ": simulating " + Ogre::StringConverter::toString(static_cast<unsigned int>(plankCount)) + " planks.");
    }

    void RopeBridgeComponent::destroySimulation(void)
    {
        if (true == this->planks.empty() && true == this->joints.empty())
        {
            return;
        }

        OgreNewt::World* ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();

        // Wait for the running physics update, see PhysicsComponent::destroyBody
        if (nullptr != ogreNewt && false == ogreNewt->isShuttingDown())
        {
            ogreNewt->Sync();
        }

        for (size_t j = 0; j < this->joints.size(); ++j)
        {
            if (nullptr != this->joints[j])
            {
                if (nullptr != ogreNewt)
                {
                    this->joints[j]->destroyJoint(ogreNewt);
                }
                delete this->joints[j];
                this->joints[j] = nullptr;
            }
        }
        this->joints.clear();

        for (size_t i = 0; i < this->planks.size(); ++i)
        {
            Plank& plank = this->planks[i];
            if (nullptr != plank.body)
            {
                boost::shared_ptr<EventDataDeleteBody> deleteBodyEvent(boost::make_shared<EventDataDeleteBody>(plank.body));
                AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(deleteBodyEvent);

                plank.body->setRenderUpdateCallback(nullptr);
                plank.body->removeForceAndTorqueCallback();
                plank.body->removeNodeUpdateNotify();
                plank.body->detachNode();
                plank.body->removeDestructorCallback();
                delete plank.body;
                plank.body = nullptr;
            }
        }

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
            for (size_t i = 0; i < this->planks.size(); ++i)
            {
                Plank& plank = this->planks[i];
                if (nullptr != plank.node)
                {
                    plank.node->detachAllObjects();
                    NOWA::GraphicsModule::getInstance()->removeTrackedNode(plank.node);
                    sceneManager->destroySceneNode(plank.node);
                    plank.node = nullptr;
                }
                if (nullptr != plank.item)
                {
                    sceneManager->destroyItem(plank.item);
                    plank.item = nullptr;
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "RopeBridgeComponent::destroySimulation");

        this->planks.clear();

        this->setRestDeckVisible(true);
    }

    void RopeBridgeComponent::breakJoint(unsigned int index)
    {
        if (index >= this->joints.size() || nullptr == this->joints[index])
        {
            return;
        }

        OgreNewt::World* ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();
        if (nullptr != ogreNewt && false == ogreNewt->isShuttingDown())
        {
            ogreNewt->Sync();
        }
        if (nullptr != ogreNewt)
        {
            this->joints[index]->destroyJoint(ogreNewt);
        }
        delete this->joints[index];
        this->joints[index] = nullptr;

        // The planks on both sides may have been asleep, they must fall now
        if (index > 0 && index - 1 < this->planks.size() && nullptr != this->planks[index - 1].body)
        {
            this->planks[index - 1].body->unFreeze();
        }
        if (index < this->planks.size() && nullptr != this->planks[index].body)
        {
            this->planks[index].body->unFreeze();
        }
    }

    bool RopeBridgeComponent::isJointBroken(unsigned int index) const
    {
        if (index >= this->joints.size())
        {
            return false == this->simulating ? false : true;
        }
        return nullptr == this->joints[index];
    }

    unsigned int RopeBridgeComponent::getPlankCount(void) const
    {
        return static_cast<unsigned int>(this->plankPoses.size());
    }

    unsigned int RopeBridgeComponent::getJointCount(void) const
    {
        return static_cast<unsigned int>(this->plankPoses.size()) + 1u;
    }

    Ogre::Vector3 RopeBridgeComponent::getPlankPosition(unsigned int index) const
    {
        if (index < this->planks.size() && nullptr != this->planks[index].body)
        {
            return this->planks[index].body->getPosition();
        }
        if (index < this->plankPoses.size())
        {
            return this->gameObjectPtr->getPosition() + this->gameObjectPtr->getOrientation() * Ogre::Vector3(this->plankPoses[index].centre.x, this->plankPoses[index].centre.y, 0.0f);
        }
        return Ogre::Vector3::ZERO;
    }

    void RopeBridgeComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        const Ogre::String& attributeName = attribute->getName();

        if (RopeBridgeComponent::AttrActivated() == attributeName)
        {
            this->setActivated(attribute->getBool());
        }
        else if (RopeBridgeComponent::AttrEndOffset() == attributeName)
        {
            this->setEndOffset(attribute->getVector3());
        }
        else if (RopeBridgeComponent::AttrSag() == attributeName)
        {
            this->setSag(attribute->getReal());
        }
        else if (RopeBridgeComponent::AttrPlankWidth() == attributeName)
        {
            this->setPlankWidth(attribute->getReal());
        }
        else if (RopeBridgeComponent::AttrPlankGap() == attributeName)
        {
            this->setPlankGap(attribute->getReal());
        }
        else if (RopeBridgeComponent::AttrPlankDepth() == attributeName)
        {
            this->setPlankDepth(attribute->getReal());
        }
        else if (RopeBridgeComponent::AttrPlankThickness() == attributeName)
        {
            this->setPlankThickness(attribute->getReal());
        }
        else if (RopeBridgeComponent::AttrPlankMass() == attributeName)
        {
            this->setPlankMass(attribute->getReal());
        }
        else if (RopeBridgeComponent::AttrMaxBend() == attributeName)
        {
            this->setMaxBend(attribute->getReal());
        }
        else if (RopeBridgeComponent::AttrJointFriction() == attributeName)
        {
            this->setJointFriction(attribute->getReal());
        }
        else if (RopeBridgeComponent::AttrGravity() == attributeName)
        {
            this->setGravity(attribute->getVector3());
        }
        else if (RopeBridgeComponent::AttrHandrailHeight() == attributeName)
        {
            this->setHandrailHeight(attribute->getReal());
        }
        else if (RopeBridgeComponent::AttrSuspenderEvery() == attributeName)
        {
            this->setSuspenderEvery(attribute->getInt());
        }
        else if (RopeBridgeComponent::AttrRopeRadius() == attributeName)
        {
            this->setRopeRadius(attribute->getReal());
        }
        else if (RopeBridgeComponent::AttrPostHeight() == attributeName)
        {
            this->setPostHeight(attribute->getReal());
        }
        else if (RopeBridgeComponent::AttrPostRadius() == attributeName)
        {
            this->setPostRadius(attribute->getReal());
        }
        else if (RopeBridgeComponent::AttrPlankDatablock() == attributeName)
        {
            this->setPlankDatablock(attribute->getString());
        }
        else if (RopeBridgeComponent::AttrRopeDatablock() == attributeName)
        {
            this->setRopeDatablock(attribute->getString());
        }
        else if (RopeBridgeComponent::AttrPostDatablock() == attributeName)
        {
            this->setPostDatablock(attribute->getString());
        }
    }

    void RopeBridgeComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        auto addProperty = [&doc, propertiesXML](const char* type, const char* name, char* data)
        {
            xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", type));
            propertyXML->append_attribute(doc.allocate_attribute("name", name));
            propertyXML->append_attribute(doc.allocate_attribute("data", data));
            propertiesXML->append_node(propertyXML);
        };

        addProperty("12", "Activated", XMLConverter::ConvertString(doc, this->activated->getBool()));
        addProperty("9", "EndOffset", XMLConverter::ConvertString(doc, this->endOffset->getVector3()));
        addProperty("6", "Sag", XMLConverter::ConvertString(doc, this->sag->getReal()));
        addProperty("6", "PlankWidth", XMLConverter::ConvertString(doc, this->plankWidth->getReal()));
        addProperty("6", "PlankGap", XMLConverter::ConvertString(doc, this->plankGap->getReal()));
        addProperty("6", "PlankDepth", XMLConverter::ConvertString(doc, this->plankDepth->getReal()));
        addProperty("6", "PlankThickness", XMLConverter::ConvertString(doc, this->plankThickness->getReal()));
        addProperty("6", "PlankMass", XMLConverter::ConvertString(doc, this->plankMass->getReal()));
        addProperty("6", "MaxBend", XMLConverter::ConvertString(doc, this->maxBend->getReal()));
        addProperty("6", "JointFriction", XMLConverter::ConvertString(doc, this->jointFriction->getReal()));
        addProperty("9", "Gravity", XMLConverter::ConvertString(doc, this->gravity->getVector3()));
        addProperty("6", "HandrailHeight", XMLConverter::ConvertString(doc, this->handrailHeight->getReal()));
        addProperty("2", "SuspenderEvery", XMLConverter::ConvertString(doc, this->suspenderEvery->getInt()));
        addProperty("6", "RopeRadius", XMLConverter::ConvertString(doc, this->ropeRadius->getReal()));
        addProperty("6", "PostHeight", XMLConverter::ConvertString(doc, this->postHeight->getReal()));
        addProperty("6", "PostRadius", XMLConverter::ConvertString(doc, this->postRadius->getReal()));
        addProperty("7", "PlankDatablock", XMLConverter::ConvertString(doc, this->plankDatablock->getString()));
        addProperty("7", "RopeDatablock", XMLConverter::ConvertString(doc, this->ropeDatablock->getString()));
        addProperty("7", "PostDatablock", XMLConverter::ConvertString(doc, this->postDatablock->getString()));
    }

    Ogre::String RopeBridgeComponent::getClassName(void) const
    {
        return "RopeBridgeComponent";
    }

    Ogre::String RopeBridgeComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void RopeBridgeComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
    }

    bool RopeBridgeComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    // The shape setters rebuild the editor meshes only while not simulating, the change takes effect at the next connect

    void RopeBridgeComponent::setEndOffset(const Ogre::Vector3& endOffset)
    {
        Ogre::Vector3 value = endOffset;
        if (value.x < MIN_SPAN)
        {
            value.x = MIN_SPAN;
        }
        this->endOffset->setValue(value);
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::Vector3 RopeBridgeComponent::getEndOffset(void) const
    {
        return this->endOffset->getVector3();
    }

    void RopeBridgeComponent::setSag(Ogre::Real sag)
    {
        this->sag->setValue(std::max(0.0f, sag));
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::Real RopeBridgeComponent::getSag(void) const
    {
        return this->sag->getReal();
    }

    void RopeBridgeComponent::setPlankWidth(Ogre::Real plankWidth)
    {
        this->plankWidth->setValue(std::max(0.05f, plankWidth));
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::Real RopeBridgeComponent::getPlankWidth(void) const
    {
        return this->plankWidth->getReal();
    }

    void RopeBridgeComponent::setPlankGap(Ogre::Real plankGap)
    {
        this->plankGap->setValue(std::max(0.0f, plankGap));
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::Real RopeBridgeComponent::getPlankGap(void) const
    {
        return this->plankGap->getReal();
    }

    void RopeBridgeComponent::setPlankDepth(Ogre::Real plankDepth)
    {
        this->plankDepth->setValue(std::max(0.2f, plankDepth));
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::Real RopeBridgeComponent::getPlankDepth(void) const
    {
        return this->plankDepth->getReal();
    }

    void RopeBridgeComponent::setPlankThickness(Ogre::Real plankThickness)
    {
        this->plankThickness->setValue(std::max(0.01f, plankThickness));
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::Real RopeBridgeComponent::getPlankThickness(void) const
    {
        return this->plankThickness->getReal();
    }

    void RopeBridgeComponent::setPlankMass(Ogre::Real plankMass)
    {
        this->plankMass->setValue(std::max(0.1f, plankMass));
    }

    Ogre::Real RopeBridgeComponent::getPlankMass(void) const
    {
        return this->plankMass->getReal();
    }

    void RopeBridgeComponent::setMaxBend(Ogre::Real maxBend)
    {
        this->maxBend->setValue(Ogre::Math::Clamp(maxBend, 0.0f, 90.0f));
    }

    Ogre::Real RopeBridgeComponent::getMaxBend(void) const
    {
        return this->maxBend->getReal();
    }

    void RopeBridgeComponent::setJointFriction(Ogre::Real jointFriction)
    {
        this->jointFriction->setValue(std::max(0.0f, jointFriction));
    }

    Ogre::Real RopeBridgeComponent::getJointFriction(void) const
    {
        return this->jointFriction->getReal();
    }

    void RopeBridgeComponent::setGravity(const Ogre::Vector3& gravity)
    {
        this->gravity->setValue(gravity);
        for (size_t i = 0; i < this->planks.size(); ++i)
        {
            if (nullptr != this->planks[i].body)
            {
                this->planks[i].body->setGravity(gravity);
            }
        }
    }

    Ogre::Vector3 RopeBridgeComponent::getGravity(void) const
    {
        return this->gravity->getVector3();
    }

    void RopeBridgeComponent::setHandrailHeight(Ogre::Real handrailHeight)
    {
        this->handrailHeight->setValue(std::max(0.0f, handrailHeight));
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::Real RopeBridgeComponent::getHandrailHeight(void) const
    {
        return this->handrailHeight->getReal();
    }

    void RopeBridgeComponent::setSuspenderEvery(int suspenderEvery)
    {
        this->suspenderEvery->setValue(std::max(0, suspenderEvery));
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    int RopeBridgeComponent::getSuspenderEvery(void) const
    {
        return this->suspenderEvery->getInt();
    }

    void RopeBridgeComponent::setRopeRadius(Ogre::Real ropeRadius)
    {
        this->ropeRadius->setValue(std::max(0.005f, ropeRadius));
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::Real RopeBridgeComponent::getRopeRadius(void) const
    {
        return this->ropeRadius->getReal();
    }

    void RopeBridgeComponent::setPostHeight(Ogre::Real postHeight)
    {
        this->postHeight->setValue(std::max(0.0f, postHeight));
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::Real RopeBridgeComponent::getPostHeight(void) const
    {
        return this->postHeight->getReal();
    }

    void RopeBridgeComponent::setPostRadius(Ogre::Real postRadius)
    {
        this->postRadius->setValue(std::max(0.01f, postRadius));
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::Real RopeBridgeComponent::getPostRadius(void) const
    {
        return this->postRadius->getReal();
    }

    void RopeBridgeComponent::setPlankDatablock(const Ogre::String& plankDatablock)
    {
        this->plankDatablock->setValue(plankDatablock);
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::String RopeBridgeComponent::getPlankDatablock(void) const
    {
        return this->plankDatablock->getString();
    }

    void RopeBridgeComponent::setRopeDatablock(const Ogre::String& ropeDatablock)
    {
        this->ropeDatablock->setValue(ropeDatablock);
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::String RopeBridgeComponent::getRopeDatablock(void) const
    {
        return this->ropeDatablock->getString();
    }

    void RopeBridgeComponent::setPostDatablock(const Ogre::String& postDatablock)
    {
        this->postDatablock->setValue(postDatablock);
        if (false == this->simulating && nullptr != this->gameObjectPtr && false == this->postsMeshName.empty())
        {
            this->rebuildMeshes();
        }
    }

    Ogre::String RopeBridgeComponent::getPostDatablock(void) const
    {
        return this->postDatablock->getString();
    }

    unsigned int RopeBridgeComponent::getNearestPlankIndex(const Ogre::Vector3& position) const
    {
        unsigned int nearestIndex = static_cast<unsigned int>(this->plankPoses.size());
        Ogre::Real nearestDistance = std::numeric_limits<Ogre::Real>::max();
        for (size_t i = 0; i < this->planks.size(); ++i)
        {
            if (nullptr == this->planks[i].body)
            {
                continue;
            }
            const Ogre::Real distance = this->planks[i].body->getPosition().squaredDistance(position);
            if (distance < nearestDistance)
            {
                nearestDistance = distance;
                nearestIndex = static_cast<unsigned int>(i);
            }
        }
        return nearestIndex;
    }

    void RopeBridgeComponent::repair(void)
    {
        if (false == this->simulating || false == this->activated->getBool())
        {
            return;
        }
        // createSimulation destroys the old planks and joints first (with Sync), then builds everything again in the rest pose
        this->createSimulation();
    }

    // Lua registration part

    RopeBridgeComponent* getRopeBridgeComponent(GameObject* gameObject)
    {
        return makeStrongPtr<RopeBridgeComponent>(gameObject->getComponent<RopeBridgeComponent>()).get();
    }

    void RopeBridgeComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<RopeBridgeComponent, GameObjectComponent>("RopeBridgeComponent")
                .def("setActivated", &RopeBridgeComponent::setActivated)
                .def("isActivated", &RopeBridgeComponent::isActivated)
                .def("getPlankCount", &RopeBridgeComponent::getPlankCount)
                .def("getJointCount", &RopeBridgeComponent::getJointCount)
                .def("breakJoint", &RopeBridgeComponent::breakJoint)
                .def("isJointBroken", &RopeBridgeComponent::isJointBroken)
                .def("getPlankPosition", &RopeBridgeComponent::getPlankPosition)
                .def("getNearestPlankIndex", &RopeBridgeComponent::getNearestPlankIndex)
                .def("repair", &RopeBridgeComponent::repair)
                .def("setGravity", &RopeBridgeComponent::setGravity)
                .def("getGravity", &RopeBridgeComponent::getGravity)];

        LuaScriptApi::getInstance()->addClassToCollection("RopeBridgeComponent", "class inherits GameObjectComponent", RopeBridgeComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("RopeBridgeComponent", "void setActivated(bool activated)", "Deactivated (before the simulation starts), the bridge is not simulated.");
        LuaScriptApi::getInstance()->addClassToCollection("RopeBridgeComponent", "bool isActivated()", "Gets whether the bridge is simulated.");
        LuaScriptApi::getInstance()->addClassToCollection("RopeBridgeComponent", "number getPlankCount()", "Gets the number of planks.");
        LuaScriptApi::getInstance()->addClassToCollection("RopeBridgeComponent", "number getJointCount()",
            "Gets the number of joints (plank count + 1). Joint 0 holds the first plank at the left anchor, the last one the last plank at the right anchor.");
        LuaScriptApi::getInstance()->addClassToCollection("RopeBridgeComponent", "void breakJoint(number index)", "Breaks the joint with the given index while simulating: the rope tears and the planks fall.");
        LuaScriptApi::getInstance()->addClassToCollection("RopeBridgeComponent", "bool isJointBroken(number index)", "Gets whether the joint with the given index is broken.");
        LuaScriptApi::getInstance()->addClassToCollection("RopeBridgeComponent", "Vector3 getPlankPosition(number index)", "Gets the world position of the plank with the given index.");
        LuaScriptApi::getInstance()->addClassToCollection("RopeBridgeComponent", "number getNearestPlankIndex(Vector3 position)",
            "Gets the index of the plank closest to the given world position (e.g. the plank under the player). Returns getPlankCount() if the bridge is not simulated.");
        LuaScriptApi::getInstance()->addClassToCollection("RopeBridgeComponent", "void repair()", "Hangs the whole bridge in again (rest pose, all joints new). Only when nobody stands on it.");
        LuaScriptApi::getInstance()->addClassToCollection("RopeBridgeComponent", "void setGravity(Vector3 gravity)", "Sets the gravity of the planks.");
        LuaScriptApi::getInstance()->addClassToCollection("RopeBridgeComponent", "Vector3 getGravity()", "Gets the gravity of the planks.");

        gameObjectClass.def("getRopeBridgeComponent", (RopeBridgeComponent * (*)(GameObject*)) & getRopeBridgeComponent);
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "RopeBridgeComponent getRopeBridgeComponent()", "Gets the component.");

        gameObjectControllerClass.def("castRopeBridgeComponent", &GameObjectController::cast<RopeBridgeComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "RopeBridgeComponent castRopeBridgeComponent(RopeBridgeComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool RopeBridgeComponent::canStaticAddComponent(GameObject* gameObject)
    {
        return gameObject->getComponentCount<RopeBridgeComponent>() < 1;
    }

}; // namespace end
