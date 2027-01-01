#include "NOWAPrecompiled.h"
#include "PlanetFoliageComponent.h"
#include "../../PlanetTerraComponent/code/PlanetTerraComponent.h"
#include "camera/CameraManager.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsArtifactComponent.h"
#include "main/AppStateManager.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "planetterra/PlanetTerra.h"
#include "shader/HlmsWind.h"
#include "utilities/Helper.h"
#include "utilities/XMLConverter.h"

#include "RenderQueueEnums.h"

#include "OgreAbiUtils.h"
#include "OgreHlmsManager.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreMeshManager2.h"
#include "OgreSubMesh2.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>

namespace
{
    // Upper bounds per (tile, rule), so a wrong density (e.g. 20 per m^2 on a 256 m tile) cannot freeze the game.
    const size_t MAX_BLADES_PER_TILE = 40000u;
    const size_t MAX_MESH_INSTANCES_PER_TILE = 4000u;
    const unsigned int MAX_RULES = 8u;
    // Exclude Categories: a bounding box that starts higher than this above the ground (in flight) keeps nothing free
    const Ogre::Real EXCLUDE_MAX_HEIGHT = 20.0f;

    // Key of one (tile, rule): rule 8 bit | face 8 bit | i 24 bit | j 24 bit
    inline uint64_t makeTileKey(unsigned int rule, int face, int i, int j)
    {
        return (static_cast<uint64_t>(rule & 0xFFu) << 56) | (static_cast<uint64_t>(face & 0xFF) << 48) | (static_cast<uint64_t>(i & 0xFFFFFF) << 24) | static_cast<uint64_t>(j & 0xFFFFFF);
    }

    inline void splitTileKey(uint64_t key, unsigned int& rule, int& face, int& i, int& j)
    {
        rule = static_cast<unsigned int>((key >> 56) & 0xFFu);
        face = static_cast<int>((key >> 48) & 0xFFu);
        i = static_cast<int>((key >> 24) & 0xFFFFFFu);
        j = static_cast<int>(key & 0xFFFFFFu);
    }

    inline uint64_t splitMix64(uint64_t x)
    {
        x += 0x9E3779B97F4A7C15ULL;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
        return x ^ (x >> 31);
    }

    // Moeller-Trumbore, ray from the planet centre (origin) along dir. Returns t > 0 of the hit, or -1.
    inline Ogre::Real rayTriangleFromOrigin(const Ogre::Vector3& dir, const Ogre::Vector3& v0, const Ogre::Vector3& v1, const Ogre::Vector3& v2)
    {
        const Ogre::Vector3 e1 = v1 - v0;
        const Ogre::Vector3 e2 = v2 - v0;
        const Ogre::Vector3 p = dir.crossProduct(e2);
        const Ogre::Real det = e1.dotProduct(p);
        if (std::abs(det) < 1e-12f)
        {
            return -1.0f;
        }
        const Ogre::Real invDet = 1.0f / det;
        const Ogre::Vector3 s = -v0; // origin - v0
        const Ogre::Real u = s.dotProduct(p) * invDet;
        // A little tolerance, so a ray exactly on an edge does not fall through both triangles.
        if (u < -1e-5f || u > 1.0f + 1e-5f)
        {
            return -1.0f;
        }
        const Ogre::Vector3 q = s.crossProduct(e1);
        const Ogre::Real v = dir.dotProduct(q) * invDet;
        if (v < -1e-5f || u + v > 1.0f + 1e-5f)
        {
            return -1.0f;
        }
        const Ogre::Real t = e2.dotProduct(q) * invDet;
        return t > 0.0f ? t : -1.0f;
    }

    // Cube face frames: normal axis, u axis, v axis.
    const Ogre::Vector3 FACE_AXIS[6] = {Ogre::Vector3(1, 0, 0), Ogre::Vector3(-1, 0, 0), Ogre::Vector3(0, 1, 0), Ogre::Vector3(0, -1, 0), Ogre::Vector3(0, 0, 1), Ogre::Vector3(0, 0, -1)};
    const Ogre::Vector3 FACE_U[6] = {Ogre::Vector3(0, 0, -1), Ogre::Vector3(0, 0, 1), Ogre::Vector3(1, 0, 0), Ogre::Vector3(1, 0, 0), Ogre::Vector3(1, 0, 0), Ogre::Vector3(-1, 0, 0)};
    const Ogre::Vector3 FACE_V[6] = {Ogre::Vector3(0, 1, 0), Ogre::Vector3(0, 1, 0), Ogre::Vector3(0, 0, -1), Ogre::Vector3(0, 0, 1), Ogre::Vector3(0, 1, 0), Ogre::Vector3(0, 1, 0)};

    // Tangent warp: equal steps in s give nearly equal arcs on the sphere.
    inline Ogre::Real warp(Ogre::Real s)
    {
        return std::tan(s * Ogre::Math::PI * 0.25f);
    }

    inline Ogre::Real unwarp(Ogre::Real a)
    {
        return std::atan(a) * 4.0f / Ogre::Math::PI;
    }
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    PlanetFoliageComponent::PlanetFoliageComponent() :
        GameObjectComponent(),
        name("PlanetFoliageComponent"),
        activated(new Variant(PlanetFoliageComponent::AttrActivated(), true, this->attributes)),
        seed(new Variant(PlanetFoliageComponent::AttrSeed(), static_cast<unsigned int>(12345), this->attributes)),
        tileSize(new Variant(PlanetFoliageComponent::AttrTileSize(), 32.0f, this->attributes)),
        tilesPerFrame(new Variant(PlanetFoliageComponent::AttrTilesPerFrame(), static_cast<unsigned int>(2), this->attributes)),
        collisionDistance(new Variant(PlanetFoliageComponent::AttrCollisionDistance(), 40.0f, this->attributes)),
        avoidCity(new Variant(PlanetFoliageComponent::AttrAvoidCity(), true, this->attributes)),
        avoidWater(new Variant(PlanetFoliageComponent::AttrAvoidWater(), false, this->attributes)),
        keepClearIds(new Variant(PlanetFoliageComponent::AttrKeepClearIds(), Ogre::String(""), this->attributes)),
        keepClearRadius(new Variant(PlanetFoliageComponent::AttrKeepClearRadius(), 40.0f, this->attributes)),
        excludeCategories(new Variant(PlanetFoliageComponent::AttrExcludeCategories(), Ogre::String(""), this->attributes)),
        excludeMargin(new Variant(PlanetFoliageComponent::AttrExcludeMargin(), 1.0f, this->attributes)),
        regenerateButton(new Variant(PlanetFoliageComponent::AttrRegenerate(), Ogre::String("Regenerate"), this->attributes)),
        ruleCount(new Variant(PlanetFoliageComponent::AttrRuleCount(), static_cast<unsigned int>(0), this->attributes)),
        rootNode(nullptr),
        collisionPlanetPosition(Ogre::Vector3::ZERO),
        collisionPlanetOrientation(Ogre::Quaternion::IDENTITY),
        cityOccupancyVersion(0u),
        lastScanCameraLocal(Ogre::Vector3(std::numeric_limits<Ogre::Real>::max())),
        scanRequested(true),
        meshCounter(0u)
    {
        this->activated->setDescription("Streams the foliage around the camera.");
        this->seed->setDescription("Seed of the placement. Same seed = same foliage, nothing is stored.");
        this->tileSize->setDescription("Edge length of one tile in meters (planet surface). Smaller = finer streaming, more tiles.");
        this->tileSize->setConstraints(8.0f, 256.0f);
        this->tilesPerFrame->setDescription("At most this many tiles are generated per frame (the nearest first).");
        this->tilesPerFrame->setConstraints(1u, 16u);
        this->collisionDistance->setDescription("Tiles of rules with a collision radius get physics within this distance of the camera (m). 0 = no physics at all.");
        this->collisionDistance->setConstraints(0.0f, 500.0f);
        this->avoidCity->setDescription("No foliage on the streets and building lots of a ProceduralCityComponent standing on this planet.");
        this->avoidWater->setDescription("No foliage below the sea level of an activated PlanetOceanComponent on this planet (e.g. for trees; water plants keep it off).");
        this->keepClearIds->setDescription("Game object ids, comma separated (e.g. the spaceship): nothing grows within 'Keep Clear Radius' around them while they stand on the ground. "
                                           "When one lands somewhere else, the foliage around it is generated again.");
        this->keepClearRadius->setDescription("Radius in metres around each 'Keep Clear Ids' game object without foliage.");
        this->keepClearRadius->setConstraints(0.0f, 500.0f);
        this->excludeCategories->setDescription("Categories, e.g. 'Spaceship' or 'Spaceship+Player': nothing grows below or inside the bounding box of their game objects "
                                                "(each part on its own, plus 'Exclude Margin') while they stand on the ground. When one moves, the foliage around it is generated again. "
                                                "Attention: a category of game objects that move all the time (e.g. Player) generates the tiles around them again and again.");
        this->excludeMargin->setDescription("Metres added around each bounding box of the 'Exclude Categories' game objects.");
        this->excludeMargin->setConstraints(0.0f, 50.0f);

        this->regenerateButton->setDescription("Destroys all tiles, they are generated again around the camera (e.g. after sculpting the planet).");
        this->regenerateButton->addUserData(GameObject::AttrActionExec());
        this->regenerateButton->addUserData(GameObject::AttrActionExecId(), PlanetFoliageComponent::ActionRegenerate());

        this->ruleCount->setDescription("Number of vegetation rules (grass, bushes, trees ...). At most 8.");
        this->ruleCount->setConstraints(0u, MAX_RULES);
        this->ruleCount->addUserData(GameObject::AttrActionSeparator());
        this->ruleCount->addUserData(GameObject::AttrActionNeedRefresh());
    }

    PlanetFoliageComponent::~PlanetFoliageComponent()
    {
        // Destruction in onRemoveComponent
    }

    void PlanetFoliageComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<PlanetFoliageComponent>(PlanetFoliageComponent::getStaticClassId(), PlanetFoliageComponent::getStaticClassName());
    }

    void PlanetFoliageComponent::initialise()
    {
        // Called too early
    }

    void PlanetFoliageComponent::shutdown()
    {
        // Called too late
    }

    void PlanetFoliageComponent::uninstall()
    {
        // Called too late
    }

    const Ogre::String& PlanetFoliageComponent::getName() const
    {
        return this->name;
    }

    void PlanetFoliageComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool PlanetFoliageComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrSeed())
        {
            this->seed->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrTileSize())
        {
            this->tileSize->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrTilesPerFrame())
        {
            this->tilesPerFrame->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrCollisionDistance())
        {
            this->collisionDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrAvoidCity())
        {
            this->avoidCity->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrAvoidWater())
        {
            this->avoidWater->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrKeepClearIds())
        {
            this->keepClearIds->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrKeepClearRadius())
        {
            this->keepClearRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrExcludeCategories())
        {
            this->excludeCategories->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrExcludeMargin())
        {
            this->excludeMargin->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleCount())
        {
            this->ruleCount->setValue(std::min(XMLConverter::getAttribUnsignedInt(propertyElement, "data"), MAX_RULES));
            propertyElement = propertyElement->next_sibling("property");
        }

        const unsigned int count = this->ruleCount->getUInt();
        // Variants only once (init is called again for snapshots, see GameObjectComponent::init)
        for (unsigned int i = 0; i < count; i++)
        {
            this->createRuleVariants(i);
        }

        for (unsigned int i = 0; i < count; i++)
        {
            const Ogre::String index = Ogre::StringConverter::toString(i);

            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleMesh() + index)
            {
                this->ruleMeshes[i]->setValue(XMLConverter::getAttrib(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleGrassDatablock() + index)
            {
                this->ruleGrassDatablocks[i]->setValue(XMLConverter::getAttrib(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleDensity() + index)
            {
                this->ruleDensities[i]->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleViewDistance() + index)
            {
                this->ruleViewDistances[i]->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleHeightRange() + index)
            {
                this->ruleHeightRanges[i]->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleMaxSlope() + index)
            {
                this->ruleMaxSlopes[i]->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleAlignToNormal() + index)
            {
                this->ruleAlignToNormals[i]->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleScaleRange() + index)
            {
                this->ruleScaleRanges[i]->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleBladeSize() + index)
            {
                this->ruleBladeSizes[i]->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleCastShadows() + index)
            {
                this->ruleCastShadows[i]->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleLayerWeights() + index)
            {
                this->ruleLayerWeights[i]->setValue(XMLConverter::getAttribVector4(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleCollisionRadius() + index)
            {
                this->ruleCollisionRadii[i]->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleCollisionHeight() + index)
            {
                this->ruleCollisionHeights[i]->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetFoliageComponent::AttrRuleCanyonFilter() + index)
            {
                this->ruleCanyonFilters[i]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
        }

        this->readRulesFromVariants();
        return true;
    }

    void PlanetFoliageComponent::createRuleVariants(unsigned int i)
    {
        if (this->ruleMeshes.size() <= i)
        {
            const size_t newSize = static_cast<size_t>(i) + 1u;
            this->ruleMeshes.resize(newSize, nullptr);
            this->ruleGrassDatablocks.resize(newSize, nullptr);
            this->ruleDensities.resize(newSize, nullptr);
            this->ruleViewDistances.resize(newSize, nullptr);
            this->ruleHeightRanges.resize(newSize, nullptr);
            this->ruleMaxSlopes.resize(newSize, nullptr);
            this->ruleAlignToNormals.resize(newSize, nullptr);
            this->ruleScaleRanges.resize(newSize, nullptr);
            this->ruleBladeSizes.resize(newSize, nullptr);
            this->ruleCastShadows.resize(newSize, nullptr);
            this->ruleLayerWeights.resize(newSize, nullptr);
            this->ruleCollisionRadii.resize(newSize, nullptr);
            this->ruleCollisionHeights.resize(newSize, nullptr);
            this->ruleCanyonFilters.resize(newSize, nullptr);
        }

        if (nullptr != this->ruleMeshes[i])
        {
            return;
        }

        // Defaults: rule 0 = grass, every further rule = trees (sparse, far)
        const bool isGrass = 0u == i;
        const Ogre::String index = Ogre::StringConverter::toString(i);

        this->ruleMeshes[i] = new Variant(PlanetFoliageComponent::AttrRuleMesh() + index, Ogre::String(), this->attributes);
        this->ruleMeshes[i]->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");
        this->ruleMeshes[i]->addUserData(GameObject::AttrActionFileType(), "mesh");
        this->ruleMeshes[i]->setDescription("Mesh of this vegetation type (Y up). Empty = procedural grass blades.");
        this->ruleMeshes[i]->addUserData(GameObject::AttrActionSeparator());

        this->ruleGrassDatablocks[i] = new Variant(PlanetFoliageComponent::AttrRuleGrassDatablock() + index, Ogre::String("GrassMaterial"), this->attributes);
        this->ruleGrassDatablocks[i]->setDescription("Only for grass (Rule Mesh empty): Wind HLMS datablock of the blades (PBS as fallback).");

        this->ruleDensities[i] = new Variant(PlanetFoliageComponent::AttrRuleDensity() + index, isGrass ? 2.0f : 0.004f, this->attributes);
        this->ruleDensities[i]->setDescription("Instances per square meter. Grass 1 - 6, bushes 0.02 - 0.1, trees 0.002 - 0.01.");
        this->ruleDensities[i]->setConstraints(0.0001f, 20.0f);

        this->ruleViewDistances[i] = new Variant(PlanetFoliageComponent::AttrRuleViewDistance() + index, isGrass ? 60.0f : 400.0f, this->attributes);
        this->ruleViewDistances[i]->setDescription("Tiles of this rule exist up to this distance from the camera (m). Grass short, trees long.");
        this->ruleViewDistances[i]->setConstraints(1.0f, 10000.0f);

        this->ruleHeightRanges[i] = new Variant(PlanetFoliageComponent::AttrRuleHeightRange() + index, Ogre::Vector2(0.0f, 100000.0f), this->attributes);
        this->ruleHeightRanges[i]->setDescription("Min / max height above the planet radius (m). Min 0 = nothing below sea level.");

        this->ruleMaxSlopes[i] = new Variant(PlanetFoliageComponent::AttrRuleMaxSlope() + index, isGrass ? 35.0f : 25.0f, this->attributes);
        this->ruleMaxSlopes[i]->setDescription("Maximum slope in degrees (triangle normal against the radial direction).");
        this->ruleMaxSlopes[i]->setConstraints(0.0f, 90.0f);

        this->ruleAlignToNormals[i] = new Variant(PlanetFoliageComponent::AttrRuleAlignToNormal() + index, isGrass ? 0.5f : 0.0f, this->attributes);
        this->ruleAlignToNormals[i]->setDescription("0 = grows away from the planet centre (trees), 1 = perpendicular to the ground.");
        this->ruleAlignToNormals[i]->setConstraints(0.0f, 1.0f);

        this->ruleScaleRanges[i] = new Variant(PlanetFoliageComponent::AttrRuleScaleRange() + index, isGrass ? Ogre::Vector2(0.7f, 1.3f) : Ogre::Vector2(0.8f, 1.2f), this->attributes);
        this->ruleScaleRanges[i]->setDescription("Random uniform scale between min and max.");

        this->ruleBladeSizes[i] = new Variant(PlanetFoliageComponent::AttrRuleBladeSize() + index, Ogre::Vector2(0.15f, 0.5f), this->attributes);
        this->ruleBladeSizes[i]->setDescription("Only for grass: half width and height of one blade (m).");

        this->ruleCastShadows[i] = new Variant(PlanetFoliageComponent::AttrRuleCastShadows() + index, !isGrass, this->attributes);
        this->ruleCastShadows[i]->setDescription("Only for meshes: casts shadows (grass never does).");

        this->ruleLayerWeights[i] = new Variant(PlanetFoliageComponent::AttrRuleLayerWeights() + index, Ogre::Vector4(1.0f, 1.0f, 1.0f, 1.0f), this->attributes);
        this->ruleLayerWeights[i]->setDescription("Weight per PlanetTerra layer: R dirt, G grass, B sand, A rock (as ProceduralPlanetComponent paints). "
                                                  "Multiplied with the painted blend weights: 1 1 1 1 = everywhere, 0.2 1 0 0 = mostly on grass, never on sand or rock.");

        this->ruleCollisionRadii[i] = new Variant(PlanetFoliageComponent::AttrRuleCollisionRadius() + index, isGrass ? 0.0f : 0.3f, this->attributes);
        this->ruleCollisionRadii[i]->setDescription("Only for meshes: radius of the collision cylinder at scale 1 (m). 0 = no collision.");
        this->ruleCollisionRadii[i]->setConstraints(0.0f, 20.0f);

        this->ruleCollisionHeights[i] = new Variant(PlanetFoliageComponent::AttrRuleCollisionHeight() + index, 4.0f, this->attributes);
        this->ruleCollisionHeights[i]->setDescription("Only for meshes: height of the collision cylinder at scale 1 (m), from the root upwards.");
        this->ruleCollisionHeights[i]->setConstraints(0.1f, 100.0f);

        this->ruleCanyonFilters[i] = new Variant(PlanetFoliageComponent::AttrRuleCanyonFilter() + index, std::vector<Ogre::String>{"Anywhere", "Canyon Rim", "Canyon Wall", "Canyon Floor", "Canyon Region", "Outside Canyons"}, this->attributes);
        this->ruleCanyonFilters[i]->setDescription("Placement relative to the canyons of PlanetTerra (Canyon Coverage > 0): Canyon Rim = plateau at the canyon edge "
                                                   "(rock towers, boulders), Canyon Wall = stepped walls, Canyon Floor = flat floor, Canyon Region = anywhere in a canyon region "
                                                   "(mesas), Outside Canyons = never in or near a canyon. Canyons exist only on the LOD surface (while simulating).");
    }

    void PlanetFoliageComponent::readRulesFromVariants(void)
    {
        const unsigned int count = std::min(this->ruleCount->getUInt(), static_cast<unsigned int>(this->ruleMeshes.size()));
        this->rules.resize(count);
        for (unsigned int i = 0; i < count; i++)
        {
            Rule& rule = this->rules[i];
            rule.meshName = this->ruleMeshes[i]->getString();
            rule.grassDatablock = this->ruleGrassDatablocks[i]->getString();
            rule.density = this->ruleDensities[i]->getReal();
            rule.viewDistance = this->ruleViewDistances[i]->getReal();
            rule.heightRange = this->ruleHeightRanges[i]->getVector2();
            rule.maxSlope = this->ruleMaxSlopes[i]->getReal();
            rule.alignToNormal = this->ruleAlignToNormals[i]->getReal();
            rule.scaleRange = this->ruleScaleRanges[i]->getVector2();
            rule.bladeSize = this->ruleBladeSizes[i]->getVector2();
            rule.castShadows = this->ruleCastShadows[i]->getBool();
            rule.layerWeights = this->ruleLayerWeights[i]->getVector4();
            rule.collisionRadius = true == rule.meshName.empty() ? 0.0f : this->ruleCollisionRadii[i]->getReal();
            rule.collisionHeight = this->ruleCollisionHeights[i]->getReal();
            rule.canyonFilter = canyonFilterFromString(this->ruleCanyonFilters[i]->getListSelectedValue());
        }
    }

    bool PlanetFoliageComponent::postInit(void)
    {
        GameObjectComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetFoliageComponent] Init component for game object: " + this->gameObjectPtr->getName());

        this->scanRequested = true;
        return true;
    }

    bool PlanetFoliageComponent::connect(void)
    {
        GameObjectComponent::connect();
        return true;
    }

    bool PlanetFoliageComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();
        return true;
    }

    bool PlanetFoliageComponent::onCloned(void)
    {
        return true;
    }

    void PlanetFoliageComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->destroyAllTiles(true);
        this->destroyRootNode();
    }

    GameObjectCompPtr PlanetFoliageComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        // A planet is not cloned
        return GameObjectCompPtr();
    }

    PlanetTerraComponent* PlanetFoliageComponent::findPlanetTerraComponent(void) const
    {
        return NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PlanetTerraComponent>()).get();
    }

    // =========================================================================
    //  Cube sphere tiles
    // =========================================================================

    int PlanetFoliageComponent::getTilesPerFace(Ogre::Real radius) const
    {
        const Ogre::Real faceArc = radius * Ogre::Math::HALF_PI;
        const int tiles = static_cast<int>(std::ceil(faceArc / std::max(1.0f, this->tileSize->getReal())));
        return std::max(1, std::min(tiles, 0xFFFFFF));
    }

    Ogre::Vector3 PlanetFoliageComponent::faceToDirection(int face, Ogre::Real s, Ogre::Real t)
    {
        Ogre::Vector3 dir = FACE_AXIS[face] + FACE_U[face] * warp(s) + FACE_V[face] * warp(t);
        dir.normalise();
        return dir;
    }

    bool PlanetFoliageComponent::sampleSurface(const Ogre::Vector3& dir, Ogre::Vector3& outLocalPos, Ogre::Vector3& outFaceNormal) const
    {
        PlanetTerraComponent* planetTerraComponent = this->findPlanetTerraComponent();
        if (nullptr == planetTerraComponent || nullptr == planetTerraComponent->getPlanetTerra())
        {
            return false;
        }

        // Planet LOD running: stand exactly on the visible chunk surface (today's shape + detail octaves)
        if (true == planetTerraComponent->isLodActive())
        {
            return planetTerraComponent->sampleSurfaceLocal(dir, outLocalPos, outFaceNormal);
        }

        const PlanetTerra* planet = planetTerraComponent->getPlanetTerra();
        const std::vector<Ogre::Vector3>& vertices = planet->getVertices();
        const int segH = planet->getSegmentsH();
        const int segV = planet->getSegmentsV();
        if (segH <= 0 || segV <= 0 || vertices.size() < static_cast<size_t>((segH + 1) * (segV + 1)))
        {
            return false;
        }

        // The quad of the lat/lon grid (same mapping as PlanetTerra::generateBaseSphere: row v from the north pole, column h around Y).
        const Ogre::Real phi = std::acos(Ogre::Math::Clamp(dir.y, -1.0f, 1.0f));
        Ogre::Real theta = std::atan2(dir.z, dir.x);
        if (theta < 0.0f)
        {
            theta += Ogre::Math::TWO_PI;
        }
        const int v0 = std::max(0, std::min(static_cast<int>(std::floor(phi / Ogre::Math::PI * static_cast<Ogre::Real>(segV))), segV - 1));
        const int h0 = std::max(0, std::min(static_cast<int>(std::floor(theta / Ogre::Math::TWO_PI * static_cast<Ogre::Real>(segH))), segH - 1));

        // The quad itself first, then its neighbours: the edges along a latitude are not great circles, so a ray close to such an edge
        // may hit the triangle of the neighbouring row.
        static const int OFFSETS[9][2] = {{0, 0}, {-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {-1, 1}, {1, -1}, {1, 1}};
        for (int k = 0; k < 9; ++k)
        {
            const int v = v0 + OFFSETS[k][0];
            if (v < 0 || v >= segV)
            {
                continue;
            }
            const int h = ((h0 + OFFSETS[k][1]) % segH + segH) % segH;

            const size_t tl = static_cast<size_t>(v * (segH + 1) + h);
            const size_t tr = tl + 1u;
            const size_t bl = static_cast<size_t>((v + 1) * (segH + 1) + h);
            const size_t br = bl + 1u;

            // The two triangles exactly like PlanetTerra::generateBaseSphere: (tl, tr, bl) and (tr, br, bl).
            const size_t triangles[2][3] = {{tl, tr, bl}, {tr, br, bl}};
            for (int tri = 0; tri < 2; ++tri)
            {
                const Ogre::Vector3& a = vertices[triangles[tri][0]];
                const Ogre::Vector3& b = vertices[triangles[tri][1]];
                const Ogre::Vector3& c = vertices[triangles[tri][2]];
                const Ogre::Real t = rayTriangleFromOrigin(dir, a, b, c);
                if (t > 0.0f)
                {
                    Ogre::Vector3 normal = (b - a).crossProduct(c - a);
                    if (normal.squaredLength() < 1e-12f)
                    {
                        // Degenerate triangle at a pole
                        continue;
                    }
                    normal.normalise();
                    if (normal.dotProduct(dir) < 0.0f)
                    {
                        normal = -normal;
                    }
                    outLocalPos = dir * t;
                    outFaceNormal = normal;
                    return true;
                }
            }
        }
        return false;
    }

    void PlanetFoliageComponent::scanTiles(const Ogre::Vector3& cameraLocal, Ogre::Real radius)
    {
        const int tilesPerFace = this->getTilesPerFace(radius);
        const Ogre::Real tileStep = 2.0f / static_cast<Ogre::Real>(tilesPerFace);
        const Ogre::Real tileArc = radius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(tilesPerFace);

        Ogre::Real maxView = 0.0f;
        for (const Rule& rule : this->rules)
        {
            if (rule.density > 0.0f)
            {
                maxView = std::max(maxView, rule.viewDistance);
            }
        }

        // 1) Destroy the (tile, rule) entries out of range (with one tile of hysteresis, so no flicker at the border)
        std::vector<uint64_t> removeKeys;
        for (const auto& entry : this->activeTiles)
        {
            unsigned int ruleIndex;
            int face, i, j;
            splitTileKey(entry.first, ruleIndex, face, i, j);
            if (ruleIndex >= this->rules.size() || i >= tilesPerFace || j >= tilesPerFace)
            {
                removeKeys.push_back(entry.first);
                continue;
            }
            const Ogre::Vector3 centre = faceToDirection(face, -1.0f + (static_cast<Ogre::Real>(i) + 0.5f) * tileStep, -1.0f + (static_cast<Ogre::Real>(j) + 0.5f) * tileStep) * radius;
            const Ogre::Real distance = centre.distance(cameraLocal) - tileArc * 0.75f;
            if (distance > this->rules[ruleIndex].viewDistance + tileArc)
            {
                removeKeys.push_back(entry.first);
            }
        }
        for (uint64_t key : removeKeys)
        {
            auto it = this->activeTiles.find(key);
            if (it != this->activeTiles.end())
            {
                this->destroyTile(it->second);
                this->activeTiles.erase(it);
            }
            auto collisionIt = this->tileCollisions.find(key);
            if (collisionIt != this->tileCollisions.end())
            {
                this->destroyTileCollision(collisionIt->second);
                this->tileCollisions.erase(collisionIt);
            }
        }

        // 2) The wanted entries, nearest first
        this->pendingKeys.clear();
        if (maxView <= 0.0f || this->rules.empty())
        {
            return;
        }

        const Ogre::Real cameraDistance = cameraLocal.length();
        if (cameraDistance < 1e-3f || cameraDistance - radius > maxView + tileArc * 2.0f)
        {
            // Too far above the surface: nothing within reach
            return;
        }
        const Ogre::Vector3 cameraDir = cameraLocal / cameraDistance;

        // Angular reach (radians) of the farthest rule, plus a tile
        const Ogre::Real reachAngle = (maxView + tileArc * 2.0f) / radius;
        const bool wholeFaces = reachAngle > 0.6f;
        const int windowTiles = static_cast<int>(std::ceil(reachAngle / (Ogre::Math::HALF_PI / static_cast<Ogre::Real>(tilesPerFace)))) + 1;

        std::vector<std::pair<Ogre::Real, uint64_t>> wanted;
        for (int face = 0; face < 6; ++face)
        {
            int iMin = 0;
            int iMax = tilesPerFace - 1;
            int jMin = 0;
            int jMax = tilesPerFace - 1;

            if (false == wholeFaces)
            {
                const Ogre::Real along = cameraDir.dotProduct(FACE_AXIS[face]);
                if (along < 0.05f)
                {
                    // Facing away: with a reach below ~35 degrees no tile of this face can be near
                    continue;
                }
                // Camera direction projected onto the face, as tile indices (may lie outside the face near an edge, then clamped)
                const Ogre::Real s = unwarp(cameraDir.dotProduct(FACE_U[face]) / along);
                const Ogre::Real t = unwarp(cameraDir.dotProduct(FACE_V[face]) / along);
                const int ci = static_cast<int>(std::floor((s + 1.0f) / tileStep));
                const int cj = static_cast<int>(std::floor((t + 1.0f) / tileStep));
                iMin = std::max(0, ci - windowTiles);
                iMax = std::min(tilesPerFace - 1, ci + windowTiles);
                jMin = std::max(0, cj - windowTiles);
                jMax = std::min(tilesPerFace - 1, cj + windowTiles);
                if (iMin > iMax || jMin > jMax)
                {
                    continue;
                }
            }

            for (int i = iMin; i <= iMax; ++i)
            {
                for (int j = jMin; j <= jMax; ++j)
                {
                    const Ogre::Vector3 centre = faceToDirection(face, -1.0f + (static_cast<Ogre::Real>(i) + 0.5f) * tileStep, -1.0f + (static_cast<Ogre::Real>(j) + 0.5f) * tileStep) * radius;
                    const Ogre::Real distance = centre.distance(cameraLocal) - tileArc * 0.75f;
                    if (distance > maxView)
                    {
                        continue;
                    }
                    for (unsigned int r = 0; r < static_cast<unsigned int>(this->rules.size()); ++r)
                    {
                        if (this->rules[r].density <= 0.0f || distance > this->rules[r].viewDistance)
                        {
                            continue;
                        }
                        const uint64_t key = makeTileKey(r, face, i, j);
                        if (this->activeTiles.find(key) == this->activeTiles.end())
                        {
                            wanted.emplace_back(distance, key);
                        }
                    }
                }
            }
        }

        std::sort(wanted.begin(), wanted.end(),
            [](const std::pair<Ogre::Real, uint64_t>& a, const std::pair<Ogre::Real, uint64_t>& b)
            {
                return a.first < b.first;
            });

        this->pendingKeys.reserve(wanted.size());
        for (const auto& w : wanted)
        {
            this->pendingKeys.push_back(w.second);
        }
    }

    void PlanetFoliageComponent::destroyTilesNearSurfaceHoles(PlanetTerraComponent* planetTerraComponent, Ogre::Real radius)
    {
        const int tilesPerFace = this->getTilesPerFace(radius);
        const Ogre::Real tileStep = 2.0f / static_cast<Ogre::Real>(tilesPerFace);
        const Ogre::Real tileArc = radius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(tilesPerFace);

        std::vector<uint64_t> removeKeys;
        for (const auto& entry : this->activeTiles)
        {
            unsigned int ruleIndex;
            int face, i, j;
            splitTileKey(entry.first, ruleIndex, face, i, j);
            const Ogre::Vector3 centre = faceToDirection(face, -1.0f + (static_cast<Ogre::Real>(i) + 0.5f) * tileStep, -1.0f + (static_cast<Ogre::Real>(j) + 0.5f) * tileStep);
            if (true == planetTerraComponent->isNearSurfaceHole(centre, tileArc))
            {
                removeKeys.push_back(entry.first);
            }
        }
        for (uint64_t key : removeKeys)
        {
            auto it = this->activeTiles.find(key);
            if (it != this->activeTiles.end())
            {
                this->destroyTile(it->second);
                this->activeTiles.erase(it);
            }
            auto collisionIt = this->tileCollisions.find(key);
            if (collisionIt != this->tileCollisions.end())
            {
                this->destroyTileCollision(collisionIt->second);
                this->tileCollisions.erase(collisionIt);
            }
        }
        if (false == removeKeys.empty())
        {
            this->scanRequested = true;
        }
    }

    void PlanetFoliageComponent::createTile(uint64_t key, Ogre::Real radius)
    {
        unsigned int ruleIndex;
        int face, ti, tj;
        splitTileKey(key, ruleIndex, face, ti, tj);
        if (ruleIndex >= this->rules.size())
        {
            return;
        }
        const Rule rule = this->rules[ruleIndex];

        const int tilesPerFace = this->getTilesPerFace(radius);
        const Ogre::Real tileStep = 2.0f / static_cast<Ogre::Real>(tilesPerFace);
        const Ogre::Real s0 = -1.0f + static_cast<Ogre::Real>(ti) * tileStep;
        const Ogre::Real t0 = -1.0f + static_cast<Ogre::Real>(tj) * tileStep;

        // Tile area from its corners on the sphere
        const Ogre::Vector3 p00 = faceToDirection(face, s0, t0) * radius;
        const Ogre::Vector3 p10 = faceToDirection(face, s0 + tileStep, t0) * radius;
        const Ogre::Vector3 p01 = faceToDirection(face, s0, t0 + tileStep) * radius;
        const Ogre::Vector3 p11 = faceToDirection(face, s0 + tileStep, t0 + tileStep) * radius;
        const Ogre::Real area = 0.5f * (p11 - p00).crossProduct(p10 - p01).length();

        // The origin of the tile: its centre on the sphere. All positions of the tile are relative to it (small floats in the vertices).
        const Ogre::Vector3 origin = faceToDirection(face, s0 + tileStep * 0.5f, t0 + tileStep * 0.5f) * radius;

        // Deterministic: the same tile of the same rule always gets the same random numbers
        uint64_t hash = splitMix64(static_cast<uint64_t>(this->seed->getUInt()));
        hash = splitMix64(hash ^ key);
        std::mt19937 rng(static_cast<std::mt19937::result_type>(hash ^ (hash >> 32)));
        std::uniform_real_distribution<Ogre::Real> random01(0.0f, 1.0f);

        const bool isGrass = rule.meshName.empty();
        const size_t maxCount = isGrass ? MAX_BLADES_PER_TILE : MAX_MESH_INSTANCES_PER_TILE;
        const Ogre::Real wantedCount = std::min(rule.density * area, static_cast<Ogre::Real>(maxCount));

        // Stratified (jittered grid): g x g cells, each one gets a point with probability wantedCount / g^2. Gives an even spread
        // without any distance test between the instances.
        const int gridCells = std::max(1, static_cast<int>(std::ceil(std::sqrt(std::max(wantedCount, 1.0f)))));
        const Ogre::Real acceptProbability = wantedCount / static_cast<Ogre::Real>(gridCells * gridCells);
        const Ogre::Real slopeCos = std::cos(Ogre::Degree(rule.maxSlope).valueRadians());
        const bool useLayers = rule.layerWeights != Ogre::Vector4(1.0f, 1.0f, 1.0f, 1.0f);

        // Shared surface queries of the planet (same answers the city gets)
        PlanetTerraComponent* planetTerraComponent = this->findPlanetTerraComponent();
        const bool avoidCity = true == this->avoidCity->getBool() && nullptr != planetTerraComponent;
        const Ogre::Real seaRadius = (true == this->avoidWater->getBool() && nullptr != planetTerraComponent) ? planetTerraComponent->getSeaRadius() : 0.0f;

        // Keep-clear places (landed spaceship ...) that reach into this tile
        std::vector<Ogre::Vector3> keepClearPositions;
        const Ogre::Real keepClearRadius = this->keepClearRadius->getReal();
        const Ogre::Real keepClearRadiusSquared = keepClearRadius * keepClearRadius;
        if (keepClearRadius > 0.0f)
        {
            const Ogre::Real tileReach = (p11 - p00).length() * 0.5f + (p10 - p01).length() * 0.5f;
            for (const KeepClearEntry& entry : this->keepClearEntries)
            {
                if (true == entry.active && (entry.localPosition.normalisedCopy() * radius).distance(origin) < keepClearRadius + tileReach)
                {
                    keepClearPositions.push_back(entry.localPosition);
                }
            }
        }

        // Bounding boxes of the 'Exclude Categories' game objects that reach into this tile
        std::vector<const ExcludeEntry*> excludeBoxes;
        {
            const Ogre::Real tileReach = (p11 - p00).length() * 0.5f + (p10 - p01).length() * 0.5f;
            for (const ExcludeEntry& entry : this->excludeEntries)
            {
                if (true == entry.active && (entry.localCentre.normalisedCopy() * radius).distance(origin) < entry.boundingRadius + tileReach)
                {
                    excludeBoxes.push_back(&entry);
                }
            }
        }

        std::vector<float> grassVertices;
        std::vector<Ogre::uint32> grassIndices;
        std::vector<MeshInstance> meshInstances;
        Ogre::Vector3 aabbMin(std::numeric_limits<Ogre::Real>::max());
        Ogre::Vector3 aabbMax(-std::numeric_limits<Ogre::Real>::max());

        for (int a = 0; a < gridCells; ++a)
        {
            for (int b = 0; b < gridCells; ++b)
            {
                // Always draw all random numbers of a cell, so a changed rule value does not shift the whole pattern.
                const Ogre::Real accept = random01(rng);
                const Ogre::Real jitterA = random01(rng);
                const Ogre::Real jitterB = random01(rng);
                const Ogre::Real yawRandom = random01(rng);
                const Ogre::Real scaleRandom = random01(rng);
                if (accept > acceptProbability)
                {
                    continue;
                }

                const Ogre::Real s = s0 + tileStep * (static_cast<Ogre::Real>(a) + jitterA) / static_cast<Ogre::Real>(gridCells);
                const Ogre::Real t = t0 + tileStep * (static_cast<Ogre::Real>(b) + jitterB) / static_cast<Ogre::Real>(gridCells);
                const Ogre::Vector3 dir = faceToDirection(face, s, t);

                Ogre::Vector3 surfacePos;
                Ogre::Vector3 faceNormal;
                if (false == this->sampleSurface(dir, surfacePos, faceNormal))
                {
                    continue;
                }

                const Ogre::Real height = surfacePos.length() - radius;
                if (height < rule.heightRange.x || height > rule.heightRange.y)
                {
                    continue;
                }
                if (faceNormal.dotProduct(dir) < slopeCos)
                {
                    continue;
                }
                if (seaRadius > 0.0f && surfacePos.length() < seaRadius)
                {
                    continue;
                }
                if (true == avoidCity && true == planetTerraComponent->isCityOccupied(dir))
                {
                    continue;
                }
                bool keptClear = false;
                for (const Ogre::Vector3& keepClearPosition : keepClearPositions)
                {
                    if (surfacePos.squaredDistance(keepClearPosition) < keepClearRadiusSquared)
                    {
                        keptClear = true;
                        break;
                    }
                }
                if (true == keptClear)
                {
                    continue;
                }
                if (false == excludeBoxes.empty() && true == isExcluded(surfacePos, excludeBoxes))
                {
                    continue;
                }
                // Nothing grows in a cave entrance (the terrain there is cut away)
                if (nullptr != planetTerraComponent && true == planetTerraComponent->isInSurfaceHole(dir))
                {
                    continue;
                }
                if (CanyonFilter::Anywhere != rule.canyonFilter && false == passesCanyonFilter(planetTerraComponent, dir, rule.canyonFilter))
                {
                    continue;
                }
                if (true == useLayers)
                {
                    // accept is uniform in [0, acceptProbability] here: thinning by the layer factor needs no extra random number,
                    // so the pattern stays the same for every layer setting.
                    if (accept > acceptProbability * this->getLayerFactor(dir, rule.layerWeights))
                    {
                        continue;
                    }
                }

                Ogre::Vector3 up = dir * (1.0f - rule.alignToNormal) + faceNormal * rule.alignToNormal;
                up.normalise();

                // Tangent frame around up, turned by a random yaw
                const Ogre::Vector3 reference = std::abs(up.y) < 0.99f ? Ogre::Vector3::UNIT_Y : Ogre::Vector3::UNIT_X;
                Ogre::Vector3 right = reference.crossProduct(up);
                right.normalise();
                Ogre::Vector3 forward = right.crossProduct(up);
                const Ogre::Real yaw = yawRandom * Ogre::Math::TWO_PI;
                const Ogre::Vector3 yawRight = right * std::cos(yaw) + forward * std::sin(yaw);
                const Ogre::Vector3 yawForward = yawRight.crossProduct(up);

                const Ogre::Real scale = rule.scaleRange.x + (rule.scaleRange.y - rule.scaleRange.x) * scaleRandom;
                const Ogre::Vector3 localPos = surfacePos - origin;

                if (true == isGrass)
                {
                    // Two crossed quads (8 vertices, 12 indices). uv.y 1 at the root (no sway), 0 at the tip (full sway), like the
                    // grass of ProceduralFoliageVolumeComponent. The normal is the local up: lighting and the planet wind
                    // (HlmsWind::PlanetUpFromNormalCustomParameter) both use it.
                    const Ogre::Real halfWidth = rule.bladeSize.x * scale;
                    const Ogre::Real bladeHeight = rule.bladeSize.y * scale;
                    const Ogre::uint32 baseVertex = static_cast<Ogre::uint32>(grassVertices.size() / 8u);
                    const Ogre::Vector3 sides[2] = {yawRight, yawForward};
                    for (int q = 0; q < 2; ++q)
                    {
                        const Ogre::Vector3 side = sides[q] * halfWidth;
                        const Ogre::Vector3 corners[4] = {localPos - side, localPos + side, localPos + side + up * bladeHeight, localPos - side + up * bladeHeight};
                        const Ogre::Real uvs[4][2] = {{0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f}};
                        for (int v = 0; v < 4; ++v)
                        {
                            grassVertices.push_back(corners[v].x);
                            grassVertices.push_back(corners[v].y);
                            grassVertices.push_back(corners[v].z);
                            grassVertices.push_back(up.x);
                            grassVertices.push_back(up.y);
                            grassVertices.push_back(up.z);
                            grassVertices.push_back(uvs[v][0]);
                            grassVertices.push_back(uvs[v][1]);
                            aabbMin.makeFloor(corners[v]);
                            aabbMax.makeCeil(corners[v]);
                        }
                        const Ogre::uint32 qv = baseVertex + static_cast<Ogre::uint32>(q * 4);
                        grassIndices.push_back(qv + 0u);
                        grassIndices.push_back(qv + 1u);
                        grassIndices.push_back(qv + 2u);
                        grassIndices.push_back(qv + 0u);
                        grassIndices.push_back(qv + 2u);
                        grassIndices.push_back(qv + 3u);
                    }
                }
                else
                {
                    // Y up mesh: x = right, y = up, z = right x up
                    Ogre::Quaternion orientation;
                    orientation.FromAxes(yawRight, up, yawForward);
                    meshInstances.push_back({localPos, orientation, scale});
                }
            }
        }

        std::shared_ptr<TileRender> tileRender = std::make_shared<TileRender>();
        this->activeTiles[key] = tileRender;

        if (rule.collisionRadius > 0.0f && false == meshInstances.empty())
        {
            // The body itself is created by updateCollisions, only near the camera
            TileCollision& tileCollision = this->tileCollisions[key];
            tileCollision.origin = origin;
            tileCollision.instances = meshInstances;
            tileCollision.collisionRadius = rule.collisionRadius;
            tileCollision.collisionHeight = rule.collisionHeight;
        }

        if (grassVertices.empty() && meshInstances.empty())
        {
            // An empty tile (ocean, too steep): kept as entry, so it is not generated again and again
            return;
        }

        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        const unsigned int visibilityFlags = this->gameObjectPtr->getRenderCategoryId();
        const Ogre::Real tileArc = radius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(tilesPerFace);

        if (true == isGrass)
        {
            const Ogre::String meshName = "PlanetFoliageGrass_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(this->meshCounter++);
            tileRender->meshName = meshName;

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, sceneManager, tileRender, origin, meshName, rule, visibilityFlags, tileArc, vertices = std::move(grassVertices), indices = std::move(grassIndices), aabbMin, aabbMax]()
            {
                if (nullptr == this->rootNode)
                {
                    return;
                }

                Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
                Ogre::HlmsDatablock* datablock = nullptr;
                Ogre::Hlms* hlmsWind = hlmsManager->getHlms(Ogre::HLMS_USER0);
                if (nullptr != hlmsWind)
                {
                    datablock = hlmsWind->getDatablock(rule.grassDatablock);
                }
                if (nullptr == datablock)
                {
                    Ogre::Hlms* hlmsPbs = hlmsManager->getHlms(Ogre::HLMS_PBS);
                    if (nullptr != hlmsPbs)
                    {
                        datablock = hlmsPbs->getDatablock(rule.grassDatablock);
                    }
                }
                if (nullptr == datablock)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetFoliageComponent] Grass datablock '" + rule.grassDatablock + "' not found in the Wind HLMS or PBS, no grass.");
                    return;
                }

                Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

                const size_t vertexCount = vertices.size() / 8u;
                float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertices.size() * sizeof(float), Ogre::MEMCATEGORY_GEOMETRY));
                std::memcpy(vertexData, vertices.data(), vertices.size() * sizeof(float));
                Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(indices.size() * sizeof(Ogre::uint32), Ogre::MEMCATEGORY_GEOMETRY));
                std::memcpy(indexData, indices.data(), indices.size() * sizeof(Ogre::uint32));

                Ogre::VertexElement2Vec elements;
                elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
                elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
                elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

                Ogre::VertexBufferPacked* vertexBuffer = nullptr;
                Ogre::IndexBufferPacked* indexBuffer = nullptr;
                try
                {
                    // keepAsShadow true: Ogre owns the memory from now on
                    vertexBuffer = vaoManager->createVertexBuffer(elements, vertexCount, Ogre::BT_IMMUTABLE, vertexData, true);
                }
                catch (const Ogre::Exception& e)
                {
                    OGRE_FREE_SIMD(vertexData, Ogre::MEMCATEGORY_GEOMETRY);
                    OGRE_FREE_SIMD(indexData, Ogre::MEMCATEGORY_GEOMETRY);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetFoliageComponent] createVertexBuffer failed: " + e.getDescription());
                    return;
                }
                try
                {
                    indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, indices.size(), Ogre::BT_IMMUTABLE, indexData, true);
                }
                catch (const Ogre::Exception& e)
                {
                    OGRE_FREE_SIMD(indexData, Ogre::MEMCATEGORY_GEOMETRY);
                    vaoManager->destroyVertexBuffer(vertexBuffer);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetFoliageComponent] createIndexBuffer failed: " + e.getDescription());
                    return;
                }

                Ogre::VertexBufferPackedVec vertexBuffers;
                vertexBuffers.push_back(vertexBuffer);
                Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

                Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().createManual(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, &NOWA::gDummyMeshLoader);
                mesh->_setVaoManager(vaoManager);
                Ogre::SubMesh* subMesh = mesh->createSubMesh();
                subMesh->mVao[Ogre::VpNormal].push_back(vao);
                subMesh->mVao[Ogre::VpShadow].push_back(vao);
                if (nullptr != datablock->getNameStr())
                {
                    subMesh->mMaterialName = *datablock->getNameStr();
                }
                Ogre::Aabb bounds;
                bounds.setExtents(aabbMin, aabbMax);
                mesh->_setBounds(bounds, false);
                mesh->_setBoundingSphereRadius(bounds.getRadius());

                tileRender->tileNode = this->rootNode->createChildSceneNode(Ogre::SCENE_DYNAMIC, origin);

                Ogre::Item* item = sceneManager->createItem(mesh, Ogre::SCENE_DYNAMIC);
                item->setName(meshName + "_Item");
                // Before setDatablock: the shader hash is computed there
                item->getSubItem(0)->setCustomParameter(HlmsWind::PlanetUpFromNormalCustomParameter, Ogre::Vector4::ZERO);
                item->getSubItem(0)->setDatablock(datablock);

                bool transparent = false;
                if (Ogre::HLMS_PBS == datablock->mType || Ogre::HLMS_USER0 == datablock->mType)
                {
                    const Ogre::HlmsBlendblock* blendblock = datablock->getBlendblock();
                    transparent = nullptr != blendblock && 0 != blendblock->mIsTransparent;
                }
                item->setRenderQueueGroup(true == transparent ? NOWA::RENDER_QUEUE_V2_TRANSPARENT : NOWA::RENDER_QUEUE_V2_MESH);
                item->setCastShadows(false);
                item->setRenderingDistance(rule.viewDistance + tileArc);
                // Not hit by picking or ray queries (landing, placing objects on the planet)
                item->setQueryFlags(0u);
                item->setVisibilityFlags(visibilityFlags);

                tileRender->tileNode->attachObject(item);
                tileRender->items.push_back(item);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PlanetFoliageComponent::createGrassTile");
        }
        else
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, sceneManager, tileRender, origin, rule, visibilityFlags, tileArc, instances = std::move(meshInstances)]()
            {
                if (nullptr == this->rootNode)
                {
                    return;
                }

                Ogre::MeshPtr mesh;
                try
                {
                    mesh = Ogre::MeshManager::getSingletonPtr()->load(rule.meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
                }
                catch (const Ogre::Exception& e)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetFoliageComponent] Could not load mesh '" + rule.meshName + "': " + e.getDescription());
                    return;
                }
                if (true == mesh.isNull())
                {
                    return;
                }

                tileRender->tileNode = this->rootNode->createChildSceneNode(Ogre::SCENE_DYNAMIC, origin);
                tileRender->items.reserve(instances.size());
                tileRender->instanceNodes.reserve(instances.size());

                for (const MeshInstance& instance : instances)
                {
                    Ogre::SceneNode* node = tileRender->tileNode->createChildSceneNode(Ogre::SCENE_DYNAMIC, instance.position, instance.orientation);
                    node->setScale(Ogre::Vector3(instance.scale));

                    Ogre::Item* item = sceneManager->createItem(mesh, Ogre::SCENE_DYNAMIC);
                    item->setCastShadows(rule.castShadows);
                    item->setRenderingDistance(rule.viewDistance + tileArc);
                    item->setQueryFlags(0u);
                    item->setVisibilityFlags(visibilityFlags);
                    node->attachObject(item);

                    tileRender->instanceNodes.push_back(node);
                    tileRender->items.push_back(item);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PlanetFoliageComponent::createMeshTile");
        }
    }

    void PlanetFoliageComponent::destroyTile(const std::shared_ptr<TileRender>& tileRender)
    {
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

        // Runs after the create command of the same tile (render commands keep their order)
        NOWA::GraphicsModule::RenderCommand renderCommand = [sceneManager, tileRender]()
        {
            for (Ogre::Item* item : tileRender->items)
            {
                if (nullptr != item->getParentSceneNode())
                {
                    item->detachFromParent();
                }
                sceneManager->destroyItem(item);
            }
            tileRender->items.clear();

            for (Ogre::SceneNode* node : tileRender->instanceNodes)
            {
                sceneManager->destroySceneNode(node);
            }
            tileRender->instanceNodes.clear();

            if (nullptr != tileRender->tileNode)
            {
                sceneManager->destroySceneNode(tileRender->tileNode);
                tileRender->tileNode = nullptr;
            }

            if (false == tileRender->meshName.empty())
            {
                Ogre::ResourcePtr mesh = Ogre::MeshManager::getSingleton().getByName(tileRender->meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
                if (false == mesh.isNull())
                {
                    Ogre::MeshManager::getSingleton().remove(mesh->getHandle());
                }
                tileRender->meshName.clear();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PlanetFoliageComponent::destroyTile");
    }

    void PlanetFoliageComponent::destroyAllTiles(bool wait)
    {
        this->destroyAllCollisions();
        for (auto& entry : this->activeTiles)
        {
            this->destroyTile(entry.second);
        }
        this->activeTiles.clear();
        this->tileCollisions.clear();
        this->pendingKeys.clear();
        this->scanRequested = true;

        if (true == wait)
        {
            // An empty command after the destroys: when it ran, all of them ran
            NOWA::GraphicsModule::RenderCommand renderCommand = []()
            {
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetFoliageComponent::destroyAllTiles");
        }
    }

    void PlanetFoliageComponent::ensureRootNode(void)
    {
        if (nullptr != this->rootNode)
        {
            return;
        }
        Ogre::SceneNode* planetNode = this->gameObjectPtr->getSceneNode();
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, planetNode]()
        {
            this->rootNode = planetNode->createChildSceneNode(Ogre::SCENE_DYNAMIC);
            this->rootNode->setName(this->gameObjectPtr->getName() + "_PlanetFoliage");
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetFoliageComponent::ensureRootNode");
    }

    void PlanetFoliageComponent::destroyRootNode(void)
    {
        if (nullptr == this->rootNode)
        {
            return;
        }
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, sceneManager]()
        {
            sceneManager->destroySceneNode(this->rootNode);
            this->rootNode = nullptr;
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetFoliageComponent::destroyRootNode");
    }

    void PlanetFoliageComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (false == this->activated->getBool() || this->rules.empty())
        {
            return;
        }

        PlanetTerraComponent* planetTerraComponent = this->findPlanetTerraComponent();
        if (nullptr == planetTerraComponent || nullptr == planetTerraComponent->getPlanetTerra() || 0u == planetTerraComponent->getPlanetTerra()->getVertexCount())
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

        this->ensureRootNode();

        const Ogre::Real radius = planetTerraComponent->getPlanetTerra()->getRadius();

        // A city registered or changed its streets / lots: the tiles are generated again without the occupied areas
        const unsigned int occupancyVersion = planetTerraComponent->getCityOccupancyVersion();
        if (occupancyVersion != this->cityOccupancyVersion)
        {
            this->cityOccupancyVersion = occupancyVersion;
            if (true == this->avoidCity->getBool())
            {
                this->destroyAllTiles(false);
            }
        }

        // A cave entrance was added, changed or removed: the tiles around it are generated again
        const unsigned int holeVersion = planetTerraComponent->getSurfaceHoleVersion();
        if (holeVersion != this->surfaceHoleVersion)
        {
            this->surfaceHoleVersion = holeVersion;
            const unsigned int holeCount = planetTerraComponent->getSurfaceHoleCount();
            if (holeCount < this->surfaceHoleCount)
            {
                // A removed hole is not known anymore: everything is generated again
                this->destroyAllTiles(false);
            }
            else
            {
                this->destroyTilesNearSurfaceHoles(planetTerraComponent, radius);
            }
            this->surfaceHoleCount = holeCount;
        }

        // Spaceship & co. landed or moved: the tiles around it are generated again without foliage below it
        this->updateKeepClear(planetTerraComponent, radius);
        this->updateExclude(planetTerraComponent, radius, dt);

        // Camera in planet-local coordinates: the foliage hangs below the planet node
        const Ogre::Vector3 planetScale = this->gameObjectPtr->getScale();
        Ogre::Vector3 cameraLocal = this->gameObjectPtr->getOrientation().Inverse() * (camera->getDerivedPosition() - this->gameObjectPtr->getPosition());
        cameraLocal /= planetScale;

        const Ogre::Real tileArc = radius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(this->getTilesPerFace(radius));
        if (true == this->scanRequested || cameraLocal.distance(this->lastScanCameraLocal) > tileArc * 0.25f)
        {
            this->scanRequested = false;
            this->lastScanCameraLocal = cameraLocal;

            // The tile centres lie on the BASE sphere, the camera above the terrain, which can be hundreds of metres higher. Measured
            // from the real camera, the tiles right next to the player were already "farther" than the grass view distance, so grass
            // only appeared at the feet. The scan uses the camera at its height above the ground, put onto the base sphere.
            Ogre::Real scanHeight = cameraLocal.length() - radius;
            if (true == planetTerraComponent->isLodActive())
            {
                scanHeight -= planetTerraComponent->getLodSurfaceHeight(cameraLocal);
            }
            const Ogre::Vector3 scanCamera = cameraLocal.normalisedCopy() * (radius + std::max(0.0f, scanHeight));
            this->scanTiles(scanCamera, radius);
        }

        // The nearest pending tiles, at most 'Tiles Per Frame'
        unsigned int created = 0u;
        size_t consumed = 0u;
        const unsigned int budget = std::max(1u, this->tilesPerFrame->getUInt());
        while (consumed < this->pendingKeys.size() && created < budget)
        {
            const uint64_t key = this->pendingKeys[consumed++];
            if (this->activeTiles.find(key) != this->activeTiles.end())
            {
                continue;
            }
            this->createTile(key, radius);
            ++created;
        }
        if (consumed > 0u)
        {
            this->pendingKeys.erase(this->pendingKeys.begin(), this->pendingKeys.begin() + consumed);
        }

        // The tile origins lie on the BASE sphere (radius), the camera stands on the terrain, which can be hundreds of metres higher
        // (Eri: base 2618 m, mountains up to 2956 m). The 3D distance then never fell below the Collision Distance (log: nearestTile
        // 120-180 m while walking through trees, bodies=0). So the distance is measured on the sphere: camera projected down onto it.
        this->updateCollisions(cameraLocal.normalisedCopy() * radius, tileArc);
    }

    Ogre::Real PlanetFoliageComponent::getLayerFactor(const Ogre::Vector3& dir, const Ogre::Vector4& layerWeights)
    {
        PlanetTerraComponent* planetTerraComponent = this->findPlanetTerraComponent();
        if (nullptr == planetTerraComponent || false == planetTerraComponent->hasLayerWeights())
        {
            // No painted layers (e.g. a moon without blend map): every layer counts fully
            return 1.0f;
        }

        const Ogre::Vector4 weights = planetTerraComponent->sampleLayerWeights(dir);
        const Ogre::Real factor = layerWeights.x * weights.x + layerWeights.y * weights.y + layerWeights.z * weights.z + layerWeights.w * weights.w;
        return Ogre::Math::Clamp(factor, 0.0f, 1.0f);
    }

    void PlanetFoliageComponent::updateCollisions(const Ogre::Vector3& cameraLocal, Ogre::Real tileArc)
    {
        if (true == this->tileCollisions.empty())
        {
            return;
        }

        const Ogre::Real distance = this->collisionDistance->getReal();

        // The bodies are static: as soon as the planet moves (orbit, teleport) they are destroyed. They come back when it stands
        // still again (landed). Never moved per frame.
        const Ogre::Vector3 planetPosition = this->gameObjectPtr->getPosition();
        const Ogre::Quaternion planetOrientation = this->gameObjectPtr->getOrientation();
        // Ogre::Quaternion::equals measures acos(2 d^2 - 1). The planet orientation is the product of the universe frame and the axial
        // rotation and therefore never exactly unit length: equals then reports ~0.05 deg even against the SAME quaternion. After a free
        // flight (universe frame orientation not identity) the landed planet counted as moving every frame (log: planetMovedFrames 240/240,
        // lastMove 0 m 0 deg), so the collision was never built. The angle is taken from the normalised relative rotation instead.
        const Ogre::Quaternion relativeOrientation = this->collisionPlanetOrientation.Inverse() * planetOrientation;
        const Ogre::Real relativeLength = Ogre::Math::Sqrt(relativeOrientation.Norm());
        const Ogre::Real relativeSinHalfAngle = relativeLength > 1e-6f ? Ogre::Vector3(relativeOrientation.x, relativeOrientation.y, relativeOrientation.z).length() / relativeLength : 1.0f;
        const bool planetRotated = relativeSinHalfAngle > Ogre::Math::Sin(Ogre::Radian(Ogre::Degree(0.005f)));
        const bool planetMoved = planetPosition.squaredDistance(this->collisionPlanetPosition) > 1e-4f || true == planetRotated;

        // Diagnostic: why are there no tree bodies? (planet seen as moving every frame, or no collision tile near the camera)
        ++this->collisionDiagCounter;
        if (true == planetMoved)
        {
            ++this->collisionMovedCounter;
        }
        if (this->collisionDiagCounter >= 240u)
        {
            unsigned int bodyCount = 0u;
            Ogre::Real nearestTileDistance = std::numeric_limits<Ogre::Real>::max();
            for (const auto& entry : this->tileCollisions)
            {
                if (nullptr != entry.second.body)
                {
                    ++bodyCount;
                }
                nearestTileDistance = std::min(nearestTileDistance, entry.second.origin.distance(cameraLocal) - tileArc * 0.75f);
            }
            Ogre::Radian angle(0.0f);
            Ogre::Vector3 axis = Ogre::Vector3::UNIT_Y;
            (this->collisionPlanetOrientation.Inverse() * planetOrientation).ToAngleAxis(angle, axis);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                "[PlanetFoliageComponent] Collision diag '" + this->gameObjectPtr->getName() + "': planetMovedFrames=" + Ogre::StringConverter::toString(this->collisionMovedCounter) + "/" +
                    Ogre::StringConverter::toString(this->collisionDiagCounter) + " lastMove=" + Ogre::StringConverter::toString(planetPosition.distance(this->collisionPlanetPosition)) + " m " + Ogre::StringConverter::toString(angle.valueDegrees()) +
                    " deg tiles=" + Ogre::StringConverter::toString(this->tileCollisions.size()) + " bodies=" + Ogre::StringConverter::toString(bodyCount) + " nearestTile=" + Ogre::StringConverter::toString(nearestTileDistance) +
                    " m (Collision Distance " + Ogre::StringConverter::toString(distance) + ")");
            this->collisionDiagCounter = 0u;
            this->collisionMovedCounter = 0u;
        }

        if (true == planetMoved)
        {
            this->destroyAllCollisions();
            this->collisionPlanetPosition = planetPosition;
            this->collisionPlanetOrientation = planetOrientation;
            // Wait one frame: if the planet still moves next frame, nothing gets created
            return;
        }

        bool createdOne = false;
        for (auto& entry : this->tileCollisions)
        {
            TileCollision& tileCollision = entry.second;
            const Ogre::Real tileDistance = tileCollision.origin.distance(cameraLocal) - tileArc * 0.75f;
            if (nullptr == tileCollision.body)
            {
                if (distance > 0.0f && tileDistance < distance && false == createdOne)
                {
                    this->createTileCollision(tileCollision);
                    createdOne = true;
                }
            }
            else if (distance <= 0.0f || tileDistance > distance + tileArc)
            {
                this->destroyTileCollision(tileCollision);
            }
        }
    }

    void PlanetFoliageComponent::createTileCollision(TileCollision& tileCollision)
    {
        if (true == tileCollision.instances.empty() || nullptr == AppStateManager::getSingletonPtr()->getOgreNewtModule())
        {
            return;
        }

        OgreNewt::World* world = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();
        if (nullptr == world)
        {
            return;
        }

        const unsigned int categoryId = this->gameObjectPtr->getCategoryId();
        // Newton cylinders lie along X: turned upright like in ProceduralFoliageVolumeComponent::createFoliageCollision
        const Ogre::Quaternion uprightFix(Ogre::Degree(90.0f), Ogre::Vector3::UNIT_Z);

        std::vector<OgreNewt::CollisionPtr> collisions;
        collisions.reserve(tileCollision.instances.size());
        for (const MeshInstance& instance : tileCollision.instances)
        {
            const Ogre::Real radius = tileCollision.collisionRadius * instance.scale;
            const Ogre::Real height = tileCollision.collisionHeight * instance.scale;
            // Planet-local: tile origin + instance position, lifted by half the height along the instance up
            const Ogre::Vector3 localPosition = tileCollision.origin + instance.position + instance.orientation * Ogre::Vector3(0.0f, height * 0.5f, 0.0f);
            collisions.push_back(OgreNewt::CollisionPtr(new OgreNewt::CollisionPrimitives::Cylinder(world, radius, height, categoryId, instance.orientation * uprightFix, localPosition)));
        }

        OgreNewt::CollisionPtr compound(new OgreNewt::CollisionPrimitives::CompoundCollision(world, collisions, categoryId));

        OgreNewt::Body* body = new OgreNewt::Body(world, this->gameObjectPtr->getSceneManager(), compound, true);
        body->setPositionOrientation(this->collisionPlanetPosition, this->collisionPlanetOrientation);
        body->setCollidable(true);
        body->setAutoSleep(1);

        // Same category and material group as the planet's PhysicsArtifact body. Without them the body has type 0 and
        // the default material (m_userId 0 on a fresh body), so category filtered contacts (player, ship) ignore the trees.
        body->setType(categoryId);
        body->setMaterialGroupID(AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), world));

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetFoliageComponent] Tree collision tile for '" + this->gameObjectPtr->getName() + "': " + Ogre::StringConverter::toString(collisions.size()) + " cylinders.");

        // For the game the trees are part of the planet (contacts, picking, gravity category)
        auto physicsArtifactCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsArtifactComponent>());
        if (nullptr != physicsArtifactCompPtr)
        {
            body->setUserData(OgreNewt::Any(dynamic_cast<PhysicsComponent*>(physicsArtifactCompPtr.get())));
        }

        tileCollision.body = body;
    }

    void PlanetFoliageComponent::destroyTileCollision(TileCollision& tileCollision)
    {
        if (nullptr == tileCollision.body)
        {
            return;
        }

        OgreNewt::Body* body = tileCollision.body;
        tileCollision.body = nullptr;

        // Like PhysicsComponent::destroyBody: wait for the running Newton update, then delete
        OgreNewt::World* world = nullptr != AppStateManager::getSingletonPtr()->getOgreNewtModule() ? AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt() : nullptr;
        if (nullptr != world && false == world->isShuttingDown())
        {
            world->Sync();
        }

        boost::shared_ptr<EventDataDeleteBody> deleteBodyEvent(boost::make_shared<EventDataDeleteBody>(body));
        AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(deleteBodyEvent);

        body->removeDestructorCallback();
        body->setUserData(OgreNewt::Any(nullptr));
        delete body;
    }

    void PlanetFoliageComponent::destroyAllCollisions(void)
    {
        for (auto& entry : this->tileCollisions)
        {
            this->destroyTileCollision(entry.second);
        }
    }

    // =========================================================================
    //  Attributes
    // =========================================================================

    void PlanetFoliageComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (PlanetFoliageComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
            return;
        }
        if (PlanetFoliageComponent::AttrSeed() == attribute->getName())
        {
            this->setSeed(attribute->getUInt());
            return;
        }
        if (PlanetFoliageComponent::AttrTileSize() == attribute->getName())
        {
            this->setTileSize(attribute->getReal());
            return;
        }
        if (PlanetFoliageComponent::AttrTilesPerFrame() == attribute->getName())
        {
            this->setTilesPerFrame(attribute->getUInt());
            return;
        }
        if (PlanetFoliageComponent::AttrCollisionDistance() == attribute->getName())
        {
            this->setCollisionDistance(attribute->getReal());
            return;
        }
        if (PlanetFoliageComponent::AttrAvoidCity() == attribute->getName())
        {
            this->setAvoidCity(attribute->getBool());
            return;
        }
        if (PlanetFoliageComponent::AttrAvoidWater() == attribute->getName())
        {
            this->setAvoidWater(attribute->getBool());
            return;
        }
        if (PlanetFoliageComponent::AttrKeepClearIds() == attribute->getName())
        {
            this->setKeepClearIds(attribute->getString());
            return;
        }
        if (PlanetFoliageComponent::AttrKeepClearRadius() == attribute->getName())
        {
            this->setKeepClearRadius(attribute->getReal());
            return;
        }
        if (PlanetFoliageComponent::AttrExcludeCategories() == attribute->getName())
        {
            this->setExcludeCategories(attribute->getString());
            return;
        }
        if (PlanetFoliageComponent::AttrExcludeMargin() == attribute->getName())
        {
            this->setExcludeMargin(attribute->getReal());
            return;
        }
        if (PlanetFoliageComponent::AttrRuleCount() == attribute->getName())
        {
            this->setRuleCount(attribute->getUInt());
            return;
        }

        for (unsigned int i = 0; i < static_cast<unsigned int>(this->ruleMeshes.size()); i++)
        {
            const Ogre::String index = Ogre::StringConverter::toString(i);
            if (PlanetFoliageComponent::AttrRuleMesh() + index == attribute->getName())
            {
                this->setRuleMesh(i, attribute->getString());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleGrassDatablock() + index == attribute->getName())
            {
                this->setRuleGrassDatablock(i, attribute->getString());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleDensity() + index == attribute->getName())
            {
                this->setRuleDensity(i, attribute->getReal());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleViewDistance() + index == attribute->getName())
            {
                this->setRuleViewDistance(i, attribute->getReal());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleHeightRange() + index == attribute->getName())
            {
                this->setRuleHeightRange(i, attribute->getVector2());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleMaxSlope() + index == attribute->getName())
            {
                this->setRuleMaxSlope(i, attribute->getReal());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleAlignToNormal() + index == attribute->getName())
            {
                this->setRuleAlignToNormal(i, attribute->getReal());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleScaleRange() + index == attribute->getName())
            {
                this->setRuleScaleRange(i, attribute->getVector2());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleBladeSize() + index == attribute->getName())
            {
                this->setRuleBladeSize(i, attribute->getVector2());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleCastShadows() + index == attribute->getName())
            {
                this->setRuleCastShadows(i, attribute->getBool());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleLayerWeights() + index == attribute->getName())
            {
                this->setRuleLayerWeights(i, attribute->getVector4());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleCollisionRadius() + index == attribute->getName())
            {
                this->setRuleCollisionRadius(i, attribute->getReal());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleCollisionHeight() + index == attribute->getName())
            {
                this->setRuleCollisionHeight(i, attribute->getReal());
                return;
            }
            if (PlanetFoliageComponent::AttrRuleCanyonFilter() + index == attribute->getName())
            {
                this->setRuleCanyonFilter(i, attribute->getListSelectedValue());
                return;
            }
        }
    }

    void PlanetFoliageComponent::writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        auto writeProperty = [&doc, propertiesXML](const char* type, const Ogre::String& attributeName, const Ogre::String& data)
        {
            xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", type));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, attributeName)));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, data)));
            propertiesXML->append_node(propertyXML);
        };

        writeProperty("12", PlanetFoliageComponent::AttrActivated(), Ogre::StringConverter::toString(this->activated->getBool()));
        writeProperty("2", PlanetFoliageComponent::AttrSeed(), Ogre::StringConverter::toString(this->seed->getUInt()));
        writeProperty("6", PlanetFoliageComponent::AttrTileSize(), Ogre::StringConverter::toString(this->tileSize->getReal()));
        writeProperty("2", PlanetFoliageComponent::AttrTilesPerFrame(), Ogre::StringConverter::toString(this->tilesPerFrame->getUInt()));
        writeProperty("6", PlanetFoliageComponent::AttrCollisionDistance(), Ogre::StringConverter::toString(this->collisionDistance->getReal()));
        writeProperty("12", PlanetFoliageComponent::AttrAvoidCity(), Ogre::StringConverter::toString(this->avoidCity->getBool()));
        writeProperty("12", PlanetFoliageComponent::AttrAvoidWater(), Ogre::StringConverter::toString(this->avoidWater->getBool()));
        writeProperty("7", PlanetFoliageComponent::AttrKeepClearIds(), this->keepClearIds->getString());
        writeProperty("6", PlanetFoliageComponent::AttrKeepClearRadius(), Ogre::StringConverter::toString(this->keepClearRadius->getReal()));
        writeProperty("7", PlanetFoliageComponent::AttrExcludeCategories(), this->excludeCategories->getString());
        writeProperty("6", PlanetFoliageComponent::AttrExcludeMargin(), Ogre::StringConverter::toString(this->excludeMargin->getReal()));
        writeProperty("2", PlanetFoliageComponent::AttrRuleCount(), Ogre::StringConverter::toString(this->ruleCount->getUInt()));

        const unsigned int count = std::min(this->ruleCount->getUInt(), static_cast<unsigned int>(this->ruleMeshes.size()));
        for (unsigned int i = 0; i < count; i++)
        {
            const Ogre::String index = Ogre::StringConverter::toString(i);
            writeProperty("7", PlanetFoliageComponent::AttrRuleMesh() + index, this->ruleMeshes[i]->getString());
            writeProperty("7", PlanetFoliageComponent::AttrRuleGrassDatablock() + index, this->ruleGrassDatablocks[i]->getString());
            writeProperty("6", PlanetFoliageComponent::AttrRuleDensity() + index, Ogre::StringConverter::toString(this->ruleDensities[i]->getReal()));
            writeProperty("6", PlanetFoliageComponent::AttrRuleViewDistance() + index, Ogre::StringConverter::toString(this->ruleViewDistances[i]->getReal()));
            writeProperty("8", PlanetFoliageComponent::AttrRuleHeightRange() + index, Ogre::StringConverter::toString(this->ruleHeightRanges[i]->getVector2()));
            writeProperty("6", PlanetFoliageComponent::AttrRuleMaxSlope() + index, Ogre::StringConverter::toString(this->ruleMaxSlopes[i]->getReal()));
            writeProperty("6", PlanetFoliageComponent::AttrRuleAlignToNormal() + index, Ogre::StringConverter::toString(this->ruleAlignToNormals[i]->getReal()));
            writeProperty("8", PlanetFoliageComponent::AttrRuleScaleRange() + index, Ogre::StringConverter::toString(this->ruleScaleRanges[i]->getVector2()));
            writeProperty("8", PlanetFoliageComponent::AttrRuleBladeSize() + index, Ogre::StringConverter::toString(this->ruleBladeSizes[i]->getVector2()));
            writeProperty("12", PlanetFoliageComponent::AttrRuleCastShadows() + index, Ogre::StringConverter::toString(this->ruleCastShadows[i]->getBool()));
            writeProperty("10", PlanetFoliageComponent::AttrRuleLayerWeights() + index, Ogre::StringConverter::toString(this->ruleLayerWeights[i]->getVector4()));
            writeProperty("6", PlanetFoliageComponent::AttrRuleCollisionRadius() + index, Ogre::StringConverter::toString(this->ruleCollisionRadii[i]->getReal()));
            writeProperty("6", PlanetFoliageComponent::AttrRuleCollisionHeight() + index, Ogre::StringConverter::toString(this->ruleCollisionHeights[i]->getReal()));
            writeProperty("7", PlanetFoliageComponent::AttrRuleCanyonFilter() + index, this->ruleCanyonFilters[i]->getListSelectedValue());
        }
    }

    bool PlanetFoliageComponent::executeAction(const Ogre::String& actionId, NOWA::Variant* attribute)
    {
        if (PlanetFoliageComponent::ActionRegenerate() == actionId)
        {
            this->regenerate();
            return true;
        }
        return false;
    }

    void PlanetFoliageComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        if (false == activated)
        {
            this->destroyAllTiles(false);
        }
        this->scanRequested = true;
    }

    bool PlanetFoliageComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void PlanetFoliageComponent::regenerate(void)
    {
        // Painted layers are read through PlanetTerraComponent::sampleLayerWeights, whose snapshot follows every paint stroke
        this->readRulesFromVariants();
        this->destroyAllTiles(false);
    }

    unsigned int PlanetFoliageComponent::getActiveTileCount(void) const
    {
        return static_cast<unsigned int>(this->activeTiles.size());
    }

    void PlanetFoliageComponent::setSeed(unsigned int seed)
    {
        this->seed->setValue(seed);
        this->regenerate();
    }

    unsigned int PlanetFoliageComponent::getSeed(void) const
    {
        return this->seed->getUInt();
    }

    void PlanetFoliageComponent::setTileSize(Ogre::Real tileSize)
    {
        this->tileSize->setValue(Ogre::Math::Clamp(tileSize, 8.0f, 256.0f));
        // Other tile grid: all keys change
        this->regenerate();
    }

    Ogre::Real PlanetFoliageComponent::getTileSize(void) const
    {
        return this->tileSize->getReal();
    }

    void PlanetFoliageComponent::setTilesPerFrame(unsigned int tilesPerFrame)
    {
        this->tilesPerFrame->setValue(std::max(1u, std::min(tilesPerFrame, 16u)));
    }

    unsigned int PlanetFoliageComponent::getTilesPerFrame(void) const
    {
        return this->tilesPerFrame->getUInt();
    }

    void PlanetFoliageComponent::setRuleCount(unsigned int ruleCount)
    {
        ruleCount = std::min(ruleCount, MAX_RULES);
        const unsigned int oldCount = static_cast<unsigned int>(this->ruleMeshes.size());
        this->ruleCount->setValue(ruleCount);

        if (ruleCount > oldCount)
        {
            for (unsigned int i = oldCount; i < ruleCount; i++)
            {
                this->createRuleVariants(i);
            }
        }
        else if (ruleCount < oldCount)
        {
            this->eraseVariants(this->ruleMeshes, ruleCount);
            this->eraseVariants(this->ruleGrassDatablocks, ruleCount);
            this->eraseVariants(this->ruleDensities, ruleCount);
            this->eraseVariants(this->ruleViewDistances, ruleCount);
            this->eraseVariants(this->ruleHeightRanges, ruleCount);
            this->eraseVariants(this->ruleMaxSlopes, ruleCount);
            this->eraseVariants(this->ruleAlignToNormals, ruleCount);
            this->eraseVariants(this->ruleScaleRanges, ruleCount);
            this->eraseVariants(this->ruleBladeSizes, ruleCount);
            this->eraseVariants(this->ruleCastShadows, ruleCount);
            this->eraseVariants(this->ruleLayerWeights, ruleCount);
            this->eraseVariants(this->ruleCollisionRadii, ruleCount);
            this->eraseVariants(this->ruleCollisionHeights, ruleCount);
            this->eraseVariants(this->ruleCanyonFilters, ruleCount);
        }
        this->regenerate();
    }

    unsigned int PlanetFoliageComponent::getRuleCount(void) const
    {
        return this->ruleCount->getUInt();
    }

    void PlanetFoliageComponent::setRuleMesh(unsigned int index, const Ogre::String& meshName)
    {
        if (index < this->ruleMeshes.size() && nullptr != this->ruleMeshes[index])
        {
            this->ruleMeshes[index]->setValue(meshName);
            this->regenerate();
        }
    }

    Ogre::String PlanetFoliageComponent::getRuleMesh(unsigned int index) const
    {
        return index < this->ruleMeshes.size() && nullptr != this->ruleMeshes[index] ? this->ruleMeshes[index]->getString() : Ogre::String();
    }

    void PlanetFoliageComponent::setRuleGrassDatablock(unsigned int index, const Ogre::String& datablockName)
    {
        if (index < this->ruleGrassDatablocks.size() && nullptr != this->ruleGrassDatablocks[index])
        {
            this->ruleGrassDatablocks[index]->setValue(datablockName);
            this->regenerate();
        }
    }

    Ogre::String PlanetFoliageComponent::getRuleGrassDatablock(unsigned int index) const
    {
        return index < this->ruleGrassDatablocks.size() && nullptr != this->ruleGrassDatablocks[index] ? this->ruleGrassDatablocks[index]->getString() : Ogre::String();
    }

    void PlanetFoliageComponent::setRuleDensity(unsigned int index, Ogre::Real density)
    {
        if (index < this->ruleDensities.size() && nullptr != this->ruleDensities[index])
        {
            this->ruleDensities[index]->setValue(Ogre::Math::Clamp(density, 0.0001f, 20.0f));
            this->regenerate();
        }
    }

    Ogre::Real PlanetFoliageComponent::getRuleDensity(unsigned int index) const
    {
        return index < this->ruleDensities.size() && nullptr != this->ruleDensities[index] ? this->ruleDensities[index]->getReal() : 0.0f;
    }

    void PlanetFoliageComponent::setRuleViewDistance(unsigned int index, Ogre::Real viewDistance)
    {
        if (index < this->ruleViewDistances.size() && nullptr != this->ruleViewDistances[index])
        {
            this->ruleViewDistances[index]->setValue(Ogre::Math::Clamp(viewDistance, 1.0f, 10000.0f));
            this->regenerate();
        }
    }

    Ogre::Real PlanetFoliageComponent::getRuleViewDistance(unsigned int index) const
    {
        return index < this->ruleViewDistances.size() && nullptr != this->ruleViewDistances[index] ? this->ruleViewDistances[index]->getReal() : 0.0f;
    }

    void PlanetFoliageComponent::setRuleHeightRange(unsigned int index, const Ogre::Vector2& heightRange)
    {
        if (index < this->ruleHeightRanges.size() && nullptr != this->ruleHeightRanges[index])
        {
            this->ruleHeightRanges[index]->setValue(heightRange);
            this->regenerate();
        }
    }

    Ogre::Vector2 PlanetFoliageComponent::getRuleHeightRange(unsigned int index) const
    {
        return index < this->ruleHeightRanges.size() && nullptr != this->ruleHeightRanges[index] ? this->ruleHeightRanges[index]->getVector2() : Ogre::Vector2::ZERO;
    }

    void PlanetFoliageComponent::setRuleMaxSlope(unsigned int index, Ogre::Real maxSlope)
    {
        if (index < this->ruleMaxSlopes.size() && nullptr != this->ruleMaxSlopes[index])
        {
            this->ruleMaxSlopes[index]->setValue(Ogre::Math::Clamp(maxSlope, 0.0f, 90.0f));
            this->regenerate();
        }
    }

    Ogre::Real PlanetFoliageComponent::getRuleMaxSlope(unsigned int index) const
    {
        return index < this->ruleMaxSlopes.size() && nullptr != this->ruleMaxSlopes[index] ? this->ruleMaxSlopes[index]->getReal() : 0.0f;
    }

    void PlanetFoliageComponent::setRuleAlignToNormal(unsigned int index, Ogre::Real alignToNormal)
    {
        if (index < this->ruleAlignToNormals.size() && nullptr != this->ruleAlignToNormals[index])
        {
            this->ruleAlignToNormals[index]->setValue(Ogre::Math::Clamp(alignToNormal, 0.0f, 1.0f));
            this->regenerate();
        }
    }

    Ogre::Real PlanetFoliageComponent::getRuleAlignToNormal(unsigned int index) const
    {
        return index < this->ruleAlignToNormals.size() && nullptr != this->ruleAlignToNormals[index] ? this->ruleAlignToNormals[index]->getReal() : 0.0f;
    }

    void PlanetFoliageComponent::setRuleScaleRange(unsigned int index, const Ogre::Vector2& scaleRange)
    {
        if (index < this->ruleScaleRanges.size() && nullptr != this->ruleScaleRanges[index])
        {
            this->ruleScaleRanges[index]->setValue(scaleRange);
            this->regenerate();
        }
    }

    Ogre::Vector2 PlanetFoliageComponent::getRuleScaleRange(unsigned int index) const
    {
        return index < this->ruleScaleRanges.size() && nullptr != this->ruleScaleRanges[index] ? this->ruleScaleRanges[index]->getVector2() : Ogre::Vector2::UNIT_SCALE;
    }

    void PlanetFoliageComponent::setRuleBladeSize(unsigned int index, const Ogre::Vector2& bladeSize)
    {
        if (index < this->ruleBladeSizes.size() && nullptr != this->ruleBladeSizes[index])
        {
            this->ruleBladeSizes[index]->setValue(bladeSize);
            this->regenerate();
        }
    }

    Ogre::Vector2 PlanetFoliageComponent::getRuleBladeSize(unsigned int index) const
    {
        return index < this->ruleBladeSizes.size() && nullptr != this->ruleBladeSizes[index] ? this->ruleBladeSizes[index]->getVector2() : Ogre::Vector2::ZERO;
    }

    void PlanetFoliageComponent::setRuleCastShadows(unsigned int index, bool castShadows)
    {
        if (index < this->ruleCastShadows.size() && nullptr != this->ruleCastShadows[index])
        {
            this->ruleCastShadows[index]->setValue(castShadows);
            this->regenerate();
        }
    }

    bool PlanetFoliageComponent::getRuleCastShadows(unsigned int index) const
    {
        return index < this->ruleCastShadows.size() && nullptr != this->ruleCastShadows[index] ? this->ruleCastShadows[index]->getBool() : false;
    }

    void PlanetFoliageComponent::setRuleLayerWeights(unsigned int index, const Ogre::Vector4& layerWeights)
    {
        if (index < this->ruleLayerWeights.size() && nullptr != this->ruleLayerWeights[index])
        {
            this->ruleLayerWeights[index]->setValue(layerWeights);
            this->regenerate();
        }
    }

    Ogre::Vector4 PlanetFoliageComponent::getRuleLayerWeights(unsigned int index) const
    {
        return index < this->ruleLayerWeights.size() && nullptr != this->ruleLayerWeights[index] ? this->ruleLayerWeights[index]->getVector4() : Ogre::Vector4(1.0f, 1.0f, 1.0f, 1.0f);
    }

    void PlanetFoliageComponent::setRuleCollisionRadius(unsigned int index, Ogre::Real collisionRadius)
    {
        if (index < this->ruleCollisionRadii.size() && nullptr != this->ruleCollisionRadii[index])
        {
            this->ruleCollisionRadii[index]->setValue(collisionRadius);
            this->regenerate();
        }
    }

    Ogre::Real PlanetFoliageComponent::getRuleCollisionRadius(unsigned int index) const
    {
        return index < this->ruleCollisionRadii.size() && nullptr != this->ruleCollisionRadii[index] ? this->ruleCollisionRadii[index]->getReal() : 0.0f;
    }

    void PlanetFoliageComponent::setRuleCollisionHeight(unsigned int index, Ogre::Real collisionHeight)
    {
        if (index < this->ruleCollisionHeights.size() && nullptr != this->ruleCollisionHeights[index])
        {
            this->ruleCollisionHeights[index]->setValue(collisionHeight);
            this->regenerate();
        }
    }

    Ogre::Real PlanetFoliageComponent::getRuleCollisionHeight(unsigned int index) const
    {
        return index < this->ruleCollisionHeights.size() && nullptr != this->ruleCollisionHeights[index] ? this->ruleCollisionHeights[index]->getReal() : 4.0f;
    }

    void PlanetFoliageComponent::setRuleCanyonFilter(unsigned int index, const Ogre::String& canyonFilter)
    {
        if (index < this->ruleCanyonFilters.size() && nullptr != this->ruleCanyonFilters[index])
        {
            this->ruleCanyonFilters[index]->setListSelectedValue(canyonFilter);
            this->regenerate();
        }
    }

    Ogre::String PlanetFoliageComponent::getRuleCanyonFilter(unsigned int index) const
    {
        return index < this->ruleCanyonFilters.size() && nullptr != this->ruleCanyonFilters[index] ? this->ruleCanyonFilters[index]->getListSelectedValue() : Ogre::String("Anywhere");
    }

    PlanetFoliageComponent::CanyonFilter PlanetFoliageComponent::canyonFilterFromString(const Ogre::String& canyonFilter)
    {
        if ("Canyon Rim" == canyonFilter)
        {
            return CanyonFilter::CanyonRim;
        }
        if ("Canyon Wall" == canyonFilter)
        {
            return CanyonFilter::CanyonWall;
        }
        if ("Canyon Floor" == canyonFilter)
        {
            return CanyonFilter::CanyonFloor;
        }
        if ("Canyon Region" == canyonFilter)
        {
            return CanyonFilter::CanyonRegion;
        }
        if ("Outside Canyons" == canyonFilter)
        {
            return CanyonFilter::OutsideCanyons;
        }
        return CanyonFilter::Anywhere;
    }

    bool PlanetFoliageComponent::passesCanyonFilter(PlanetTerraComponent* planetTerraComponent, const Ogre::Vector3& dir, CanyonFilter canyonFilter)
    {
        if (CanyonFilter::Anywhere == canyonFilter)
        {
            return true;
        }

        // Without PlanetTerra canyons (no LOD, Canyon Coverage 0) there is no canyon anywhere
        Ogre::Real region = 0.0f;
        Ogre::Real wall = 0.0f;
        Ogre::Real rimDistance = 1000.0f;
        if (nullptr == planetTerraComponent || false == planetTerraComponent->getCanyonSample(dir, region, wall, rimDistance))
        {
            return CanyonFilter::OutsideCanyons == canyonFilter;
        }

        // rimDistance: distance to the canyon centre line / half width (1 = rim), wall: 0 = rim, 1 = floor
        const bool inRegion = region >= 0.5f;
        switch (canyonFilter)
        {
        case CanyonFilter::CanyonRim:
            return true == inRegion && rimDistance >= 0.9f && rimDistance <= 1.5f;
        case CanyonFilter::CanyonWall:
            return true == inRegion && rimDistance < 1.0f && wall > 0.02f && wall < 0.98f;
        case CanyonFilter::CanyonFloor:
            return true == inRegion && rimDistance < 1.0f && wall >= 0.98f;
        case CanyonFilter::CanyonRegion:
            return true == inRegion;
        case CanyonFilter::OutsideCanyons:
            return false == inRegion || rimDistance > 1.5f;
        default:
            return true;
        }
    }

    void PlanetFoliageComponent::setCollisionDistance(Ogre::Real collisionDistance)
    {
        this->collisionDistance->setValue(collisionDistance);
        // Out of range bodies are destroyed by updateCollisions, nothing to regenerate
    }

    Ogre::Real PlanetFoliageComponent::getCollisionDistance(void) const
    {
        return this->collisionDistance->getReal();
    }

    void PlanetFoliageComponent::setAvoidCity(bool avoidCity)
    {
        this->avoidCity->setValue(avoidCity);
        this->destroyAllTiles(false);
    }

    bool PlanetFoliageComponent::getAvoidCity(void) const
    {
        return this->avoidCity->getBool();
    }

    void PlanetFoliageComponent::setAvoidWater(bool avoidWater)
    {
        this->avoidWater->setValue(avoidWater);
        this->destroyAllTiles(false);
    }

    bool PlanetFoliageComponent::getAvoidWater(void) const
    {
        return this->avoidWater->getBool();
    }

    void PlanetFoliageComponent::setKeepClearIds(const Ogre::String& keepClearIds)
    {
        this->keepClearIds->setValue(keepClearIds);
        // Everything again: old entries may have cleared places that should grow again
        this->keepClearEntries.clear();
        this->destroyAllTiles(false);
    }

    Ogre::String PlanetFoliageComponent::getKeepClearIds(void) const
    {
        return this->keepClearIds->getString();
    }

    void PlanetFoliageComponent::setKeepClearRadius(Ogre::Real keepClearRadius)
    {
        this->keepClearRadius->setValue(Ogre::Math::Clamp(keepClearRadius, 0.0f, 500.0f));
        this->keepClearEntries.clear();
        this->destroyAllTiles(false);
    }

    Ogre::Real PlanetFoliageComponent::getKeepClearRadius(void) const
    {
        return this->keepClearRadius->getReal();
    }

    void PlanetFoliageComponent::setExcludeCategories(const Ogre::String& excludeCategories)
    {
        this->excludeCategories->setValue(excludeCategories);
        // Everything again: old boxes may have cleared places that should grow again
        this->excludeEntries.clear();
        this->excludeRefreshTimer = 0.0f;
        this->destroyAllTiles(false);
    }

    Ogre::String PlanetFoliageComponent::getExcludeCategories(void) const
    {
        return this->excludeCategories->getString();
    }

    void PlanetFoliageComponent::setExcludeMargin(Ogre::Real excludeMargin)
    {
        this->excludeMargin->setValue(Ogre::Math::Clamp(excludeMargin, 0.0f, 50.0f));
        this->excludeEntries.clear();
        this->excludeRefreshTimer = 0.0f;
        this->destroyAllTiles(false);
    }

    Ogre::Real PlanetFoliageComponent::getExcludeMargin(void) const
    {
        return this->excludeMargin->getReal();
    }

    void PlanetFoliageComponent::updateExclude(PlanetTerraComponent* planetTerraComponent, Ogre::Real radius, Ogre::Real dt)
    {
        const Ogre::String& categoriesText = this->excludeCategories->getString();
        if (true == categoriesText.empty())
        {
            if (false == this->excludeEntries.empty())
            {
                this->excludeEntries.clear();
                this->destroyAllTiles(false);
            }
            return;
        }

        GameObjectController* gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();

        // The game objects of the categories are collected again every second (created, deleted or re-categorised game objects)
        this->excludeRefreshTimer -= dt;
        if (this->excludeRefreshTimer <= 0.0f)
        {
            this->excludeRefreshTimer = 1.0f;

            std::vector<unsigned long> ids;
            const unsigned int categoryId = gameObjectController->generateCategoryId(categoriesText);
            if (0u != categoryId)
            {
                const std::vector<GameObjectPtr> gameObjects = gameObjectController->getGameObjectsFromCategoryId(categoryId);
                for (const GameObjectPtr& gameObjectPtr : gameObjects)
                {
                    if (nullptr != gameObjectPtr && gameObjectPtr != this->gameObjectPtr && nullptr != gameObjectPtr->getMovableObject())
                    {
                        ids.push_back(gameObjectPtr->getId());
                    }
                }
            }

            // Gone or no longer in the categories: its place grows again
            for (auto it = this->excludeEntries.begin(); it != this->excludeEntries.end();)
            {
                if (std::find(ids.cbegin(), ids.cend(), it->id) == ids.cend())
                {
                    if (true == it->active)
                    {
                        this->destroyTilesNear(it->localCentre, it->boundingRadius, radius);
                    }
                    it = this->excludeEntries.erase(it);
                }
                else
                {
                    ++it;
                }
            }

            // New: starts inactive, the loop below places its box
            for (unsigned long id : ids)
            {
                const auto found = std::find_if(this->excludeEntries.cbegin(), this->excludeEntries.cend(),
                    [id](const ExcludeEntry& entry)
                    {
                        return entry.id == id;
                    });
                if (found == this->excludeEntries.cend())
                {
                    ExcludeEntry entry;
                    entry.id = id;
                    this->excludeEntries.push_back(entry);
                }
            }
        }

        if (true == this->excludeEntries.empty())
        {
            return;
        }

        const Ogre::Vector3 planetScale = this->gameObjectPtr->getScale();
        const Ogre::Real planetUniformScale = std::max(planetScale.x, 0.0001f);
        const Ogre::Quaternion planetInverse = this->gameObjectPtr->getOrientation().Inverse();
        const Ogre::Vector3 planetPosition = this->gameObjectPtr->getPosition();
        const Ogre::Real margin = this->excludeMargin->getReal();
        // About 2 degrees: a box turned further is placed again
        const Ogre::Real turnThresholdDot = 0.99985f;

        for (ExcludeEntry& entry : this->excludeEntries)
        {
            ExcludeEntry current;
            current.id = entry.id;
            bool active = false;

            GameObjectPtr gameObjectPtr = gameObjectController->getGameObjectFromId(entry.id);
            if (nullptr != gameObjectPtr && nullptr != gameObjectPtr->getMovableObject() && nullptr != gameObjectPtr->getSceneNode())
            {
                // Only game objects directly below a root node: the position of an attached node (ship parts in flight) is relative to its parent
                Ogre::SceneNode* parentNode = gameObjectPtr->getSceneNode()->getParentSceneNode();
                if (nullptr != parentNode && nullptr == parentNode->getParentSceneNode())
                {
                    const Ogre::Aabb localAabb = gameObjectPtr->getMovableObject()->getLocalAabb();
                    const Ogre::Vector3 scale = gameObjectPtr->getScale();
                    const Ogre::Vector3 absScale(std::abs(scale.x), std::abs(scale.y), std::abs(scale.z));
                    const Ogre::Quaternion orientation = gameObjectPtr->getOrientation();
                    const Ogre::Vector3 worldCentre = gameObjectPtr->getPosition() + orientation * (localAabb.mCenter * scale);

                    current.localCentre = (planetInverse * (worldCentre - planetPosition)) / planetScale;
                    current.localOrientation = planetInverse * orientation;
                    current.halfExtents = (localAabb.mHalfSize * absScale + Ogre::Vector3(margin)) / planetUniformScale;
                    current.boundingRadius = current.halfExtents.length();

                    // A box as large as a part of the planet (another celestial body, a sky dome ...) is never used
                    if (current.boundingRadius > 0.0f && current.boundingRadius < radius * 0.25f)
                    {
                        Ogre::Real heightAboveGround = current.localCentre.length() - radius - current.boundingRadius;
                        if (true == planetTerraComponent->isLodActive())
                        {
                            heightAboveGround -= planetTerraComponent->getLodSurfaceHeight(current.localCentre);
                        }
                        active = heightAboveGround < EXCLUDE_MAX_HEIGHT;
                    }
                }
            }

            bool changed = active != entry.active;
            if (false == changed && true == active)
            {
                const Ogre::Real moveThreshold = std::max(0.5f, current.boundingRadius * 0.1f);
                changed = current.localCentre.distance(entry.localCentre) > moveThreshold || std::abs(current.localOrientation.Dot(entry.localOrientation)) < turnThresholdDot || current.halfExtents.distance(entry.halfExtents) > 0.05f;
            }
            if (false == changed)
            {
                continue;
            }

            if (true == entry.active)
            {
                this->destroyTilesNear(entry.localCentre, entry.boundingRadius, radius);
            }
            entry = current;
            entry.active = active;
            if (true == active)
            {
                this->destroyTilesNear(entry.localCentre, entry.boundingRadius, radius);
            }
        }
    }

    bool PlanetFoliageComponent::isExcluded(const Ogre::Vector3& surfacePos, const std::vector<const ExcludeEntry*>& excludeBoxes)
    {
        // Vertical line through the surface point (planet-local up) against each oriented box: slab test in the box frame.
        // Nothing grows below a box (its footprint) and inside it, as long as the box reaches above the ground and starts at most EXCLUDE_MAX_HEIGHT above it.
        const Ogre::Vector3 up = surfacePos.normalisedCopy();
        for (const ExcludeEntry* box : excludeBoxes)
        {
            const Ogre::Quaternion inverse = box->localOrientation.Inverse();
            const Ogre::Vector3 offset = inverse * (surfacePos - box->localCentre);
            const Ogre::Vector3 direction = inverse * up;

            Ogre::Real tMin = -std::numeric_limits<Ogre::Real>::max();
            Ogre::Real tMax = std::numeric_limits<Ogre::Real>::max();
            bool hit = true;
            for (size_t axis = 0; axis < 3 && true == hit; ++axis)
            {
                if (std::abs(direction[axis]) < 1e-6f)
                {
                    hit = std::abs(offset[axis]) <= box->halfExtents[axis];
                }
                else
                {
                    Ogre::Real t1 = (-box->halfExtents[axis] - offset[axis]) / direction[axis];
                    Ogre::Real t2 = (box->halfExtents[axis] - offset[axis]) / direction[axis];
                    if (t1 > t2)
                    {
                        std::swap(t1, t2);
                    }
                    tMin = std::max(tMin, t1);
                    tMax = std::min(tMax, t2);
                    hit = tMin <= tMax;
                }
            }

            if (true == hit && tMax > 0.0f && tMin < EXCLUDE_MAX_HEIGHT)
            {
                return true;
            }
        }
        return false;
    }

    void PlanetFoliageComponent::updateKeepClear(PlanetTerraComponent* planetTerraComponent, Ogre::Real radius)
    {
        const Ogre::String& idsText = this->keepClearIds->getString();
        const Ogre::Real clearRadius = this->keepClearRadius->getReal();
        if (true == idsText.empty() || clearRadius <= 0.0f)
        {
            if (false == this->keepClearEntries.empty())
            {
                this->keepClearEntries.clear();
                this->destroyAllTiles(false);
            }
            return;
        }

        // The id list is parsed once (setKeepClearIds clears the entries)
        if (true == this->keepClearEntries.empty())
        {
            const Ogre::StringVector ids = Ogre::StringUtil::split(idsText, ", ;");
            for (const Ogre::String& idText : ids)
            {
                const unsigned long id = Ogre::StringConverter::parseUnsignedLong(idText, 0);
                if (0 != id)
                {
                    KeepClearEntry entry;
                    entry.id = id;
                    this->keepClearEntries.push_back(entry);
                }
            }
        }

        const Ogre::Vector3 planetScale = this->gameObjectPtr->getScale();
        const Ogre::Quaternion planetInverse = this->gameObjectPtr->getOrientation().Inverse();
        const Ogre::Vector3 planetPosition = this->gameObjectPtr->getPosition();
        // Moved this far: the tiles around the old and the new place are generated again
        const Ogre::Real moveThreshold = std::max(2.0f, clearRadius * 0.25f);
        // Higher above the ground than this: in flight, nothing is kept clear (no regeneration while the ship flies low)
        const Ogre::Real maxHeightAboveGround = clearRadius + 20.0f;

        for (KeepClearEntry& entry : this->keepClearEntries)
        {
            GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(entry.id);
            bool active = false;
            Ogre::Vector3 localPosition = Ogre::Vector3::ZERO;
            if (nullptr != gameObjectPtr)
            {
                localPosition = planetInverse * (gameObjectPtr->getPosition() - planetPosition);
                localPosition /= planetScale;
                Ogre::Real heightAboveGround = localPosition.length() - radius;
                if (true == planetTerraComponent->isLodActive())
                {
                    heightAboveGround -= planetTerraComponent->getLodSurfaceHeight(localPosition);
                }
                active = heightAboveGround < maxHeightAboveGround;
            }

            if (active == entry.active && (false == active || localPosition.distance(entry.localPosition) < moveThreshold))
            {
                continue;
            }

            if (true == entry.active)
            {
                this->destroyTilesNear(entry.localPosition, clearRadius, radius);
            }
            entry.active = active;
            entry.localPosition = localPosition;
            if (true == active)
            {
                this->destroyTilesNear(localPosition, clearRadius, radius);
            }
        }
    }

    void PlanetFoliageComponent::destroyTilesNear(const Ogre::Vector3& localPosition, Ogre::Real distance, Ogre::Real radius)
    {
        const int tilesPerFace = this->getTilesPerFace(radius);
        const Ogre::Real tileStep = 2.0f / static_cast<Ogre::Real>(tilesPerFace);
        const Ogre::Real tileArc = radius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(tilesPerFace);
        // Measured on the base sphere (the tile centres lie on it); a tile reaches about one tile edge from its centre
        const Ogre::Vector3 onSphere = localPosition.normalisedCopy() * radius;
        const Ogre::Real reach = distance + tileArc;

        std::vector<uint64_t> removeKeys;
        for (const auto& entry : this->activeTiles)
        {
            unsigned int ruleIndex;
            int face, i, j;
            splitTileKey(entry.first, ruleIndex, face, i, j);
            const Ogre::Vector3 centre = faceToDirection(face, -1.0f + (static_cast<Ogre::Real>(i) + 0.5f) * tileStep, -1.0f + (static_cast<Ogre::Real>(j) + 0.5f) * tileStep) * radius;
            if (centre.distance(onSphere) < reach)
            {
                removeKeys.push_back(entry.first);
            }
        }
        for (uint64_t key : removeKeys)
        {
            auto it = this->activeTiles.find(key);
            if (it != this->activeTiles.end())
            {
                this->destroyTile(it->second);
                this->activeTiles.erase(it);
            }
            auto collisionIt = this->tileCollisions.find(key);
            if (collisionIt != this->tileCollisions.end())
            {
                this->destroyTileCollision(collisionIt->second);
                this->tileCollisions.erase(collisionIt);
            }
        }
        if (false == removeKeys.empty())
        {
            this->scanRequested = true;
        }
    }

    // =========================================================================
    //  Lua API
    // =========================================================================

    PlanetFoliageComponent* getPlanetFoliageComponent(GameObject* gameObject)
    {
        return NOWA::makeStrongPtr(gameObject->getComponent<PlanetFoliageComponent>()).get();
    }

    PlanetFoliageComponent* getPlanetFoliageComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return NOWA::makeStrongPtr(gameObject->getComponentFromName<PlanetFoliageComponent>(name)).get();
    }

    void PlanetFoliageComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<PlanetFoliageComponent, GameObjectComponent>("PlanetFoliageComponent")
                .def("setActivated", &PlanetFoliageComponent::setActivated)
                .def("isActivated", &PlanetFoliageComponent::isActivated)
                .def("setSeed", &PlanetFoliageComponent::setSeed)
                .def("getSeed", &PlanetFoliageComponent::getSeed)
                .def("setRuleDensity", &PlanetFoliageComponent::setRuleDensity)
                .def("getRuleDensity", &PlanetFoliageComponent::getRuleDensity)
                .def("setRuleViewDistance", &PlanetFoliageComponent::setRuleViewDistance)
                .def("getRuleViewDistance", &PlanetFoliageComponent::getRuleViewDistance)
                .def("regenerate", &PlanetFoliageComponent::regenerate)
                .def("getActiveTileCount", &PlanetFoliageComponent::getActiveTileCount)];

        LuaScriptApi::getInstance()->addClassToCollection("PlanetFoliageComponent", "class inherits GameObjectComponent", getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("PlanetFoliageComponent", "void setActivated(bool activated)", "Streams the foliage around the camera, or destroys all of it.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetFoliageComponent", "bool isActivated()", "Gets whether the foliage is streamed.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetFoliageComponent", "void setSeed(number seed)", "Sets the seed of the placement and generates the tiles again.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetFoliageComponent", "number getSeed()", "Gets the seed of the placement.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetFoliageComponent", "void setRuleDensity(number index, number density)", "Sets the instances per square meter of a rule.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetFoliageComponent", "number getRuleDensity(number index)", "Gets the instances per square meter of a rule.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetFoliageComponent", "void setRuleViewDistance(number index, number distance)", "Sets up to which camera distance the tiles of a rule exist (e.g. lower on the Steam Deck).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetFoliageComponent", "number getRuleViewDistance(number index)", "Gets the view distance of a rule.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetFoliageComponent", "void regenerate()", "Destroys all tiles, they are generated again around the camera (e.g. after sculpting the planet).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetFoliageComponent", "number getActiveTileCount()", "Gets the number of (tile, rule) entries that exist right now.");

        gameObjectClass.def("getPlanetFoliageComponent", (PlanetFoliageComponent * (*)(GameObject*)) & getPlanetFoliageComponent);
        gameObjectClass.def("getPlanetFoliageComponentFromName", &getPlanetFoliageComponentFromName);
        gameObjectControllerClass.def("castPlanetFoliageComponent", &GameObjectController::cast<PlanetFoliageComponent>);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PlanetFoliageComponent getPlanetFoliageComponent()", "Gets the PlanetFoliageComponent from this game object.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PlanetFoliageComponent getPlanetFoliageComponentFromName(String name)", "Gets the PlanetFoliageComponent by its name.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "PlanetFoliageComponent castPlanetFoliageComponent(PlanetFoliageComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool PlanetFoliageComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Only on a planet, once
        auto planetTerraCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PlanetTerraComponent>());
        auto planetFoliageCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PlanetFoliageComponent>());
        return nullptr != planetTerraCompPtr && nullptr == planetFoliageCompPtr;
    }

} // namespace NOWA
