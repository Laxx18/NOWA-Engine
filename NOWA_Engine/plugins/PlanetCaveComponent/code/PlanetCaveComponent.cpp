#include "NOWAPrecompiled.h"
#include "PlanetCaveComponent.h"
#include "../../PlanetTerraComponent/code/PlanetTerraComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "main/AppStateManager.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "planetterra/PlanetTerra.h"
#include "utilities/Helper.h"
#include "utilities/MathHelper.h"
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
    const unsigned int MAX_CAVES = 32u;
    // Ring segments of the tube cross section
    const int RING_SEGMENTS = 32;
    // Path step in metres
    const Ogre::Real PATH_STEP = 1.0f;
    // Floor at the start of the tube: this many metres in front of the entrance point (porch)
    const Ogre::Real PATH_START = -1.0f;
    // Rock between the terrain and the ceiling (also at the sides)
    const Ogre::Real MIN_COVER = 1.0f;
    // Steepest floor allowed when the floor must go deeper than planned (30 degrees)
    const Ogre::Real MAX_FLOOR_TAN = 0.577f;
    // Ids of the surface holes and underground collisions of PlanetTerra
    const unsigned long CAVE_ID_BASE = 0xCA0E0000ul;
    // Bottom of the rock hood below the floor
    const Ogre::Real HOOD_SKIRT = 3.0f;

    inline uint64_t splitMix64(uint64_t x)
    {
        x += 0x9E3779B97F4A7C15ULL;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
        return x ^ (x >> 31);
    }

    inline Ogre::Real smooth01(Ogre::Real t)
    {
        t = Ogre::Math::Clamp(t, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    // Rotates v around the unit axis by angle (Rodrigues)
    inline Ogre::Vector3 rotateAround(const Ogre::Vector3& v, const Ogre::Vector3& axis, Ogre::Real angle)
    {
        const Ogre::Real c = std::cos(angle);
        const Ogre::Real s = std::sin(angle);
        return v * c + axis.crossProduct(v) * s + axis * (axis.dotProduct(v) * (1.0f - c));
    }

    // Moves a unit direction on the sphere by 'metres' along the tangent
    inline Ogre::Vector3 moveOnSphere(const Ogre::Vector3& dir, const Ogre::Vector3& tangent, Ogre::Real metres, Ogre::Real radius)
    {
        Ogre::Vector3 moved = dir + tangent * (metres / std::max(1.0f, radius));
        moved.normalise();
        return moved;
    }
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    PlanetCaveComponent::PlanetCaveComponent() :
        GameObjectComponent(),
        name("PlanetCaveComponent"),
        activated(new Variant(PlanetCaveComponent::AttrActivated(), true, this->attributes)),
        caveCount(new Variant(PlanetCaveComponent::AttrCaveCount(), static_cast<unsigned int>(3), this->attributes)),
        seed(new Variant(PlanetCaveComponent::AttrSeed(), static_cast<unsigned int>(12345), this->attributes)),
        tunnelWidth(new Variant(PlanetCaveComponent::AttrTunnelWidth(), 6.0f, this->attributes)),
        tunnelHeight(new Variant(PlanetCaveComponent::AttrTunnelHeight(), 4.5f, this->attributes)),
        tunnelLength(new Variant(PlanetCaveComponent::AttrTunnelLength(), 120.0f, this->attributes)),
        tunnelSlope(new Variant(PlanetCaveComponent::AttrTunnelSlope(), 12.0f, this->attributes)),
        tunnelWinding(new Variant(PlanetCaveComponent::AttrTunnelWinding(), 0.5f, this->attributes)),
        caveDepth(new Variant(PlanetCaveComponent::AttrCaveDepth(), 25.0f, this->attributes)),
        hallRadius(new Variant(PlanetCaveComponent::AttrHallRadius(), 14.0f, this->attributes)),
        hallHeight(new Variant(PlanetCaveComponent::AttrHallHeight(), 10.0f, this->attributes)),
        wallRoughness(new Variant(PlanetCaveComponent::AttrWallRoughness(), 0.6f, this->attributes)),
        entranceMinSlope(new Variant(PlanetCaveComponent::AttrEntranceMinSlope(), 15.0f, this->attributes)),
        preferCanyonWalls(new Variant(PlanetCaveComponent::AttrPreferCanyonWalls(), true, this->attributes)),
        datablock(new Variant(PlanetCaveComponent::AttrDatablock(), Ogre::String("CanyonRock"), this->attributes)),
        textureScale(new Variant(PlanetCaveComponent::AttrTextureScale(), 4.0f, this->attributes)),
        viewDistance(new Variant(PlanetCaveComponent::AttrViewDistance(), 600.0f, this->attributes)),
        castShadows(new Variant(PlanetCaveComponent::AttrCastShadows(), false, this->attributes)),
        caveDarkness(new Variant(PlanetCaveComponent::AttrCaveDarkness(), 0.95f, this->attributes)),
        darknessDepth(new Variant(PlanetCaveComponent::AttrDarknessDepth(), 12.0f, this->attributes)),
        torchSpacing(new Variant(PlanetCaveComponent::AttrTorchSpacing(), 14.0f, this->attributes)),
        torchColor(new Variant(PlanetCaveComponent::AttrTorchColor(), Ogre::Vector3(1.0f, 0.55f, 0.25f), this->attributes)),
        torchPower(new Variant(PlanetCaveComponent::AttrTorchPower(), 4.0f, this->attributes)),
        torchRange(new Variant(PlanetCaveComponent::AttrTorchRange(), 12.0f, this->attributes)),
        maxTorchLights(new Variant(PlanetCaveComponent::AttrMaxTorchLights(), static_cast<unsigned int>(6), this->attributes)),
        regenerateButton(new Variant(PlanetCaveComponent::AttrRegenerate(), Ogre::String("Regenerate"), this->attributes)),
        rootNode(nullptr),
        nextCaveIndex(0u),
        generationRequested(true),
        meshCounter(0u)
    {
        this->activated->setDescription("Generates the caves while simulating (they need the LOD surface of PlanetTerra).");
        this->caveCount->setDescription("Number of caves. Set by a ProceduralPlanetComponent on the same game object, if there is one. "
                                        "Fewer caves are generated if no fitting place is found (log).");
        this->caveCount->setConstraints(0u, MAX_CAVES);
        this->seed->setDescription("Seed of the cave placement and shapes. Same seed = same caves, nothing is stored. Set by a ProceduralPlanetComponent, if there is one.");
        this->tunnelWidth->setDescription("Width of the tunnel in metres (the flat floor is 80 percent of it).");
        this->tunnelWidth->setConstraints(2.0f, 30.0f);
        this->tunnelHeight->setDescription("Height of the tunnel from the floor to the ceiling in metres.");
        this->tunnelHeight->setConstraints(2.0f, 30.0f);
        this->tunnelLength->setDescription("Length of the tunnel from the entrance to the hall in metres.");
        this->tunnelLength->setConstraints(10.0f, 1000.0f);
        this->tunnelSlope->setDescription("Descent of the tunnel floor in degrees (the player walks it, keep it below about 25).");
        this->tunnelSlope->setConstraints(0.0f, 30.0f);
        this->tunnelWinding->setDescription("0 = straight tunnel, 1 = strongly winding.");
        this->tunnelWinding->setConstraints(0.0f, 1.0f);
        this->caveDepth->setDescription("How far the floor goes down below the entrance in metres. Deeper where the terrain above needs it.");
        this->caveDepth->setConstraints(0.0f, 500.0f);
        this->hallRadius->setDescription("Half width of the hall at the end of the tunnel in metres (its length is twice the radius).");
        this->hallRadius->setConstraints(2.0f, 100.0f);
        this->hallHeight->setDescription("Height of the hall from the floor to the ceiling in metres.");
        this->hallHeight->setConstraints(2.0f, 100.0f);
        this->wallRoughness->setDescription("Noise displacement of the walls and the ceiling in metres. The floor stays flat.");
        this->wallRoughness->setConstraints(0.0f, 5.0f);
        this->entranceMinSlope->setDescription("Entrances are placed in slopes at least this steep (degrees); the tunnel heads uphill into the slope. "
                                               "Flatter places are only used if nothing else is found.");
        this->entranceMinSlope->setConstraints(0.0f, 70.0f);
        this->preferCanyonWalls->setDescription("Prefers places on the walls of the canyons of PlanetTerra (Canyon Coverage > 0) for the entrances.");
        this->datablock->setDescription("PBS datablock of the cave rock, e.g. CanyonRock.");
        this->textureScale->setDescription("Metres of one texture repetition along the tunnel and around it.");
        this->textureScale->setConstraints(0.25f, 100.0f);
        this->viewDistance->setDescription("Up to this camera distance the caves are rendered (m). 0 = always.");
        this->viewDistance->setConstraints(0.0f, 100000.0f);
        this->castShadows->setDescription("Whether the cave meshes cast shadows.");
        this->caveDarkness->setDescription("How much the sun and the ambient light are taken away deep inside a cave (0 = not at all, 1 = black, only the torches light).");
        this->caveDarkness->setConstraints(0.0f, 1.0f);
        this->darknessDepth->setDescription("Metres behind the entrance until it is fully dark. The camera position counts.");
        this->darknessDepth->setConstraints(1.0f, 200.0f);
        this->torchSpacing->setDescription("Distance between two torch lights on the walls in metres (left and right in turn). 0 = no torches.");
        this->torchSpacing->setConstraints(0.0f, 200.0f);
        this->torchColor->setDescription("Colour of the torch lights.");
        this->torchPower->setDescription("Brightness of one torch light (it flickers a little).");
        this->torchPower->setConstraints(0.0f, 100.0f);
        this->torchRange->setDescription("Reach of one torch light in metres.");
        this->torchRange->setConstraints(1.0f, 100.0f);
        this->maxTorchLights->setDescription("At most this many torch lights are on at once: the nearest to the camera (point lights cost, keep it low on the Steam Deck).");
        this->maxTorchLights->setConstraints(0u, 16u);

        this->regenerateButton->setDescription("Destroys all caves, they are generated again (while simulating).");
        this->regenerateButton->addUserData(GameObject::AttrActionExec());
        this->regenerateButton->addUserData(GameObject::AttrActionExecId(), PlanetCaveComponent::ActionRegenerate());
    }

    PlanetCaveComponent::~PlanetCaveComponent()
    {
        // Destruction in onRemoveComponent
    }

    void PlanetCaveComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<PlanetCaveComponent>(PlanetCaveComponent::getStaticClassId(), PlanetCaveComponent::getStaticClassName());
    }

    void PlanetCaveComponent::initialise()
    {
        // Called too early
    }

    void PlanetCaveComponent::shutdown()
    {
        // Called too late
    }

    void PlanetCaveComponent::uninstall()
    {
        // Called too late
    }

    const Ogre::String& PlanetCaveComponent::getName() const
    {
        return this->name;
    }

    void PlanetCaveComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool PlanetCaveComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrCaveCount())
        {
            this->caveCount->setValue(std::min(XMLConverter::getAttribUnsignedInt(propertyElement, "data"), MAX_CAVES));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrSeed())
        {
            this->seed->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrTunnelWidth())
        {
            this->tunnelWidth->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrTunnelHeight())
        {
            this->tunnelHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrTunnelLength())
        {
            this->tunnelLength->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrTunnelSlope())
        {
            this->tunnelSlope->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrTunnelWinding())
        {
            this->tunnelWinding->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrCaveDepth())
        {
            this->caveDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrHallRadius())
        {
            this->hallRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrHallHeight())
        {
            this->hallHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrWallRoughness())
        {
            this->wallRoughness->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrEntranceMinSlope())
        {
            this->entranceMinSlope->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrPreferCanyonWalls())
        {
            this->preferCanyonWalls->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrDatablock())
        {
            this->datablock->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrTextureScale())
        {
            this->textureScale->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrViewDistance())
        {
            this->viewDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrCastShadows())
        {
            this->castShadows->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrCaveDarkness())
        {
            this->caveDarkness->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrDarknessDepth())
        {
            this->darknessDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrTorchSpacing())
        {
            this->torchSpacing->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrTorchColor())
        {
            this->torchColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrTorchPower())
        {
            this->torchPower->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrTorchRange())
        {
            this->torchRange->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetCaveComponent::AttrMaxTorchLights())
        {
            this->maxTorchLights->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    bool PlanetCaveComponent::postInit(void)
    {
        GameObjectComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetCaveComponent] Init component for game object: " + this->gameObjectPtr->getName());

        this->generationRequested = true;
        return true;
    }

    bool PlanetCaveComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->generationRequested = true;
        return true;
    }

    bool PlanetCaveComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        // The caves exist only while simulating
        this->destroyAllCaves(true);
        this->destroyRootNode();
        return true;
    }

    bool PlanetCaveComponent::onCloned(void)
    {
        return true;
    }

    void PlanetCaveComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->destroyAllCaves(true);
        this->destroyRootNode();
    }

    GameObjectCompPtr PlanetCaveComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        // A planet is not cloned
        return GameObjectCompPtr();
    }

    PlanetTerraComponent* PlanetCaveComponent::findPlanetTerraComponent(void) const
    {
        return NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PlanetTerraComponent>()).get();
    }

    PlanetCaveComponent::Settings PlanetCaveComponent::readSettings(void) const
    {
        Settings settings;
        settings.halfWidth = std::max(1.0f, this->tunnelWidth->getReal() * 0.5f);
        settings.height = std::max(2.0f, this->tunnelHeight->getReal());
        settings.length = std::max(10.0f, this->tunnelLength->getReal());
        settings.slopeTan = std::tan(Ogre::Degree(Ogre::Math::Clamp(this->tunnelSlope->getReal(), 0.0f, 30.0f)).valueRadians());
        settings.winding = Ogre::Math::Clamp(this->tunnelWinding->getReal(), 0.0f, 1.0f);
        settings.depth = std::max(0.0f, this->caveDepth->getReal());
        settings.hallRadius = std::max(settings.halfWidth, this->hallRadius->getReal());
        settings.hallHeight = std::max(settings.height, this->hallHeight->getReal());
        settings.roughness = std::max(0.0f, this->wallRoughness->getReal());
        settings.minSlopeDegrees = Ogre::Math::Clamp(this->entranceMinSlope->getReal(), 0.0f, 70.0f);
        settings.preferCanyonWalls = this->preferCanyonWalls->getBool();
        settings.textureScale = std::max(0.25f, this->textureScale->getReal());
        return settings;
    }

    // =========================================================================
    //  Placement
    // =========================================================================

    bool PlanetCaveComponent::planCave(PlanetTerraComponent* planetTerraComponent, unsigned int index, const Settings& settings, std::vector<Ring>& outRings, Ogre::Real& outMouthEnd, Ogre::Real& outCaveDropDepth) const
    {
        const Ogre::Real radius = planetTerraComponent->getPlanetTerra()->getRadius();
        const Ogre::Real seaRadius = planetTerraComponent->getSeaRadius();

        uint64_t hash = splitMix64(static_cast<uint64_t>(this->seed->getUInt()));
        hash = splitMix64(hash ^ (static_cast<uint64_t>(index) + 1ULL) * 0x51ED27F1ULL);
        std::mt19937 rng(static_cast<std::mt19937::result_type>(hash ^ (hash >> 32)));
        std::uniform_real_distribution<Ogre::Real> random01(0.0f, 1.0f);

        // Caves keep this distance to each other (the whole tunnel and hall, not only the entrances)
        const Ogre::Real spacing = settings.hallRadius * 2.0f + settings.halfWidth * 4.0f + 20.0f;

        struct Candidate
        {
            Ogre::Real score;
            Ogre::Vector3 dir;
            Ogre::Vector3 heading;
        };
        std::vector<Candidate> candidates;

        const int candidateCount = 48;
        for (int c = 0; c < candidateCount; ++c)
        {
            // Always draw all random numbers of a candidate, so a rejected one does not shift the following ones
            const Ogre::Real z = random01(rng) * 2.0f - 1.0f;
            const Ogre::Real phi = random01(rng) * Ogre::Math::TWO_PI;
            const Ogre::Real headingRandom = random01(rng) * Ogre::Math::TWO_PI;
            const Ogre::Real scoreRandom = random01(rng);

            const Ogre::Real ring = std::sqrt(std::max(0.0f, 1.0f - z * z));
            const Ogre::Vector3 dir(ring * std::cos(phi), z, ring * std::sin(phi));

            const Ogre::Real height = planetTerraComponent->getLodSurfaceHeight(dir);
            if (seaRadius > 0.0f && radius + height < seaRadius + 2.0f)
            {
                continue;
            }
            if (true == planetTerraComponent->isUnderWater(dir) || true == planetTerraComponent->isCityOccupied(dir))
            {
                continue;
            }

            const Ogre::Vector3 surfacePoint = dir * (radius + height);
            bool tooClose = false;
            for (const Cave& cave : this->caves)
            {
                if (surfacePoint.distance(cave.boundsCentre) > cave.boundsRadius + spacing)
                {
                    continue;
                }
                for (size_t i = 0; i < cave.pathFloor.size(); i += 4u)
                {
                    if (surfacePoint.distance(cave.pathFloor[i]) < spacing)
                    {
                        tooClose = true;
                        break;
                    }
                }
                if (true == tooClose)
                {
                    break;
                }
            }
            if (true == tooClose)
            {
                continue;
            }

            // Slope from four neighbour samples 2 m away
            const Ogre::Vector3 e1 = dir.perpendicular().normalisedCopy();
            const Ogre::Vector3 e2 = dir.crossProduct(e1).normalisedCopy();
            const Ogre::Real step = 2.0f;
            const Ogre::Real h1p = planetTerraComponent->getLodSurfaceHeight(moveOnSphere(dir, e1, step, radius));
            const Ogre::Real h1m = planetTerraComponent->getLodSurfaceHeight(moveOnSphere(dir, e1, -step, radius));
            const Ogre::Real h2p = planetTerraComponent->getLodSurfaceHeight(moveOnSphere(dir, e2, step, radius));
            const Ogre::Real h2m = planetTerraComponent->getLodSurfaceHeight(moveOnSphere(dir, e2, -step, radius));
            const Ogre::Real g1 = (h1p - h1m) / (2.0f * step);
            const Ogre::Real g2 = (h2p - h2m) / (2.0f * step);
            const Ogre::Real gradient = std::sqrt(g1 * g1 + g2 * g2);
            const Ogre::Real slopeDegrees = Ogre::Radian(std::atan(gradient)).valueDegrees();
            if (slopeDegrees > 75.0f)
            {
                continue;
            }

            // Uphill = into the slope
            Ogre::Vector3 heading = e1 * g1 + e2 * g2;
            if (heading.squaredLength() < 1e-8f)
            {
                heading = e1 * std::cos(headingRandom) + e2 * std::sin(headingRandom);
            }
            heading.normalise();

            Ogre::Real score = std::min(slopeDegrees, 45.0f) / 45.0f + scoreRandom * 0.3f;
            if (slopeDegrees < settings.minSlopeDegrees)
            {
                // Only used if nothing steeper fits
                score -= 10.0f;
            }
            if (true == settings.preferCanyonWalls)
            {
                Ogre::Real region = 0.0f;
                Ogre::Real wall = 0.0f;
                Ogre::Real rimDistance = 1000.0f;
                if (true == planetTerraComponent->getCanyonSample(dir, region, wall, rimDistance) && region > 0.5f && rimDistance < 1.0f && wall > 0.1f && wall < 0.9f)
                {
                    score += 1.0f;
                }
            }
            candidates.push_back({score, dir, heading});
        }

        std::sort(candidates.begin(), candidates.end(),
            [](const Candidate& a, const Candidate& b)
            {
                return a.score > b.score;
            });

        // The whole path is only planned for the best few
        const size_t tries = std::min(candidates.size(), static_cast<size_t>(10u));
        for (size_t i = 0; i < tries; ++i)
        {
            if (true == this->planPath(planetTerraComponent, candidates[i].dir, candidates[i].heading, index, settings, outRings, outMouthEnd, outCaveDropDepth))
            {
                return true;
            }
        }
        return false;
    }

    bool PlanetCaveComponent::planPath(PlanetTerraComponent* planetTerraComponent, const Ogre::Vector3& entranceDir, const Ogre::Vector3& heading, unsigned int index, const Settings& settings, std::vector<Ring>& outRings, Ogre::Real& outMouthEnd,
        Ogre::Real& outCaveDropDepth) const
    {
        outRings.clear();

        const Ogre::Real radius = planetTerraComponent->getPlanetTerra()->getRadius();

        uint64_t hash = splitMix64(static_cast<uint64_t>(this->seed->getUInt()) ^ 0xC4FEULL);
        hash = splitMix64(hash ^ (static_cast<uint64_t>(index) + 1ULL));
        std::mt19937 rng(static_cast<std::mt19937::result_type>(hash ^ (hash >> 32)));
        std::uniform_real_distribution<Ogre::Real> random01(0.0f, 1.0f);
        const Ogre::Real phase1 = random01(rng) * Ogre::Math::TWO_PI;
        const Ogre::Real phase2 = random01(rng) * Ogre::Math::TWO_PI;
        const Ogre::Real phase3 = random01(rng) * Ogre::Math::TWO_PI;
        const Ogre::Real phase4 = random01(rng) * Ogre::Math::TWO_PI;
        const Ogre::Real windingSign = random01(rng) < 0.5f ? -1.0f : 1.0f;

        const Ogre::Real tunnelEnd = settings.length;
        const Ogre::Real pathEnd = settings.length + settings.hallRadius * 2.0f;
        const size_t count = static_cast<size_t>(std::ceil((pathEnd - PATH_START) / PATH_STEP)) + 1u;

        std::vector<Ogre::Vector3> dirs(count);
        std::vector<Ogre::Vector3> forwards(count);
        std::vector<Ogre::Real> halfWidths(count);
        std::vector<Ogre::Real> heights(count);
        std::vector<Ogre::Real> terrainCentre(count);
        std::vector<Ogre::Real> terrainSides(count);
        std::vector<Ogre::Real> floors(count);

        const Ogre::Real entranceHeight = planetTerraComponent->getLodSurfaceHeight(entranceDir);
        const Ogre::Real entranceFloor = entranceHeight - 0.1f;

        // March along the path: the start lies PATH_START metres in front of the entrance (porch)
        Ogre::Vector3 dir = moveOnSphere(entranceDir, heading, PATH_START, radius);
        Ogre::Vector3 forward = heading - dir * dir.dotProduct(heading);
        forward.normalise();

        for (size_t i = 0; i < count; ++i)
        {
            const Ogre::Real s = PATH_START + static_cast<Ogre::Real>(i) * PATH_STEP;
            dirs[i] = dir;
            forwards[i] = forward;

            // Size: constant at the entrance, a little variation along the tunnel, then the hall that widens and closes
            const Ogre::Real variation = smooth01((s - 4.0f) / 8.0f);
            Ogre::Real halfWidth = settings.halfWidth * (1.0f + 0.12f * variation * std::sin(s * 0.21f + phase3));
            Ogre::Real height = settings.height * (1.0f + 0.1f * variation * std::sin(s * 0.17f + phase4));
            if (s > tunnelEnd)
            {
                const Ogre::Real u = Ogre::Math::Clamp((s - tunnelEnd) / (pathEnd - tunnelEnd), 0.0f, 1.0f);
                const Ogre::Real shape = std::pow(std::max(0.0f, std::sin(Ogre::Math::PI * u)), 0.6f);
                if (u < 0.5f)
                {
                    halfWidth = halfWidth + (settings.hallRadius - halfWidth) * shape;
                    height = height + (settings.hallHeight - height) * shape;
                }
                else
                {
                    halfWidth = settings.hallRadius * shape;
                    height = settings.hallHeight * shape;
                }
                // The last ring is closed by a cap
                halfWidth = std::max(halfWidth, 0.4f);
                height = std::max(height, 0.5f);
            }
            halfWidths[i] = halfWidth;
            heights[i] = height;

            // Terrain above the centre and above both walls
            const Ogre::Vector3 side = forward.crossProduct(dir).normalisedCopy();
            terrainCentre[i] = planetTerraComponent->getLodSurfaceHeight(dir);
            const Ogre::Real sideOffset = halfWidth * 0.9f;
            terrainSides[i] = std::min(planetTerraComponent->getLodSurfaceHeight(moveOnSphere(dir, side, sideOffset, radius)), planetTerraComponent->getLodSurfaceHeight(moveOnSphere(dir, side, -sideOffset, radius)));

            // Planned floor: level porch, then down with 'Tunnel Slope', easing into 'Cave Depth'; flat in the hall
            if (s <= 0.0f || settings.depth <= 0.0f)
            {
                floors[i] = entranceFloor;
            }
            else
            {
                const Ogre::Real along = std::min(s, tunnelEnd);
                floors[i] = entranceFloor - settings.depth * (1.0f - std::exp(-along * settings.slopeTan / settings.depth));
            }

            // Winding: straight at the entrance, none in the hall
            Ogre::Real yawRate = 0.0f;
            if (s < tunnelEnd)
            {
                yawRate = windingSign * settings.winding * (0.035f * std::sin(s * 0.045f + phase1) + 0.02f * std::sin(s * 0.11f + phase2)) * smooth01((s - 6.0f) / 10.0f);
            }
            forward = rotateAround(forward, dir, yawRate * PATH_STEP);
            dir = moveOnSphere(dir, forward, PATH_STEP, radius);
            forward = forward - dir * dir.dotProduct(forward);
            forward.normalise();
        }

        // End of the entrance: the ceiling lies 0.5 m below the terrain. Too flat ground gives no entrance.
        size_t mouthIndex = count;
        for (size_t i = 0; i < count; ++i)
        {
            const Ogre::Real s = PATH_START + static_cast<Ogre::Real>(i) * PATH_STEP;
            if (s > 0.0f && terrainCentre[i] >= floors[i] + heights[i] + 0.5f)
            {
                mouthIndex = i;
                break;
            }
            if (s > 40.0f)
            {
                break;
            }
        }
        if (mouthIndex >= count)
        {
            return false;
        }

        // Behind the entrance the rock above must stay at least MIN_COVER thick (centre and walls)
        const std::vector<Ogre::Real> plannedFloors = floors;
        for (size_t i = mouthIndex; i < count; ++i)
        {
            const Ogre::Real limit = std::min(terrainCentre[i] - heights[i] - MIN_COVER, terrainSides[i] - heights[i] * 0.7f - MIN_COVER);
            floors[i] = std::min(floors[i], limit);
        }
        // Not steeper than 30 degrees: deeper parts pull the floor before them down, rises are limited too
        for (size_t i = count - 1u; i > 0u; --i)
        {
            floors[i - 1u] = std::min(floors[i - 1u], floors[i] + PATH_STEP * MAX_FLOOR_TAN);
        }
        for (size_t i = 1u; i < count; ++i)
        {
            floors[i] = std::min(floors[i], floors[i - 1u] + PATH_STEP * MAX_FLOOR_TAN);
        }
        // The entrance itself must not be pulled down (that would be a pit, not an entrance)
        for (size_t i = 0; i <= mouthIndex; ++i)
        {
            if (plannedFloors[i] - floors[i] > 0.05f)
            {
                return false;
            }
        }

        // Rock hood over the part of the tube that still stands out of the terrain
        const Ogre::Real hoodThickness = 1.0f + settings.roughness;
        size_t hoodIndex = mouthIndex;
        while (hoodIndex + 1u < count && hoodIndex < mouthIndex + 8u && terrainCentre[hoodIndex] < floors[hoodIndex] + heights[hoodIndex] + hoodThickness + 0.3f)
        {
            ++hoodIndex;
        }

        Ogre::Real maxTerrain = -std::numeric_limits<Ogre::Real>::max();
        Ogre::Real minFloor = std::numeric_limits<Ogre::Real>::max();
        outRings.resize(count);
        for (size_t i = 0; i < count; ++i)
        {
            Ring& ring = outRings[i];
            ring.s = PATH_START + static_cast<Ogre::Real>(i) * PATH_STEP;
            ring.up = dirs[i];
            ring.forward = forwards[i];
            ring.side = forwards[i].crossProduct(dirs[i]).normalisedCopy();
            ring.floor = dirs[i] * (radius + floors[i]);
            ring.halfWidth = halfWidths[i];
            ring.height = heights[i];
            ring.roughness = settings.roughness * (ring.s > tunnelEnd ? 1.5f : 1.0f);
            ring.hood = i <= hoodIndex;
            maxTerrain = std::max(maxTerrain, std::max(terrainCentre[i], terrainSides[i]));
            minFloor = std::min(minFloor, floors[i]);
        }

        outMouthEnd = PATH_START + static_cast<Ogre::Real>(mouthIndex) * PATH_STEP;
        outCaveDropDepth = std::max(0.0f, maxTerrain - minFloor) + 10.0f;
        return true;
    }

    // =========================================================================
    //  Mesh
    // =========================================================================

    Ogre::Real PlanetCaveComponent::noise3(const Ogre::Vector3& p) const
    {
        const uint64_t seedHash = splitMix64(static_cast<uint64_t>(this->seed->getUInt()) ^ 0x5EEDULL);
        auto lattice = [seedHash](int x, int y, int z) -> Ogre::Real
        {
            uint64_t h = seedHash;
            h = splitMix64(h ^ static_cast<uint64_t>(static_cast<uint32_t>(x)));
            h = splitMix64(h ^ (static_cast<uint64_t>(static_cast<uint32_t>(y)) << 21));
            h = splitMix64(h ^ (static_cast<uint64_t>(static_cast<uint32_t>(z)) << 42));
            return static_cast<Ogre::Real>(h & 0xFFFFFFull) / static_cast<Ogre::Real>(0xFFFFFF) * 2.0f - 1.0f;
        };

        const Ogre::Real fx = std::floor(p.x);
        const Ogre::Real fy = std::floor(p.y);
        const Ogre::Real fz = std::floor(p.z);
        const int x0 = static_cast<int>(fx);
        const int y0 = static_cast<int>(fy);
        const int z0 = static_cast<int>(fz);
        const Ogre::Real tx = smooth01(p.x - fx);
        const Ogre::Real ty = smooth01(p.y - fy);
        const Ogre::Real tz = smooth01(p.z - fz);

        const Ogre::Real c000 = lattice(x0, y0, z0);
        const Ogre::Real c100 = lattice(x0 + 1, y0, z0);
        const Ogre::Real c010 = lattice(x0, y0 + 1, z0);
        const Ogre::Real c110 = lattice(x0 + 1, y0 + 1, z0);
        const Ogre::Real c001 = lattice(x0, y0, z0 + 1);
        const Ogre::Real c101 = lattice(x0 + 1, y0, z0 + 1);
        const Ogre::Real c011 = lattice(x0, y0 + 1, z0 + 1);
        const Ogre::Real c111 = lattice(x0 + 1, y0 + 1, z0 + 1);

        const Ogre::Real x00 = c000 + (c100 - c000) * tx;
        const Ogre::Real x10 = c010 + (c110 - c010) * tx;
        const Ogre::Real x01 = c001 + (c101 - c001) * tx;
        const Ogre::Real x11 = c011 + (c111 - c011) * tx;
        const Ogre::Real y0v = x00 + (x10 - x00) * ty;
        const Ogre::Real y1v = x01 + (x11 - x01) * ty;
        return y0v + (y1v - y0v) * tz;
    }

    void PlanetCaveComponent::buildMesh(const std::vector<Ring>& rings, const Settings& settings, Mesh& outMesh) const
    {
        outMesh = Mesh();
        if (rings.size() < 2u)
        {
            return;
        }

        const Ogre::Real invTexture = 1.0f / settings.textureScale;
        const Ogre::Vector3 noiseOffset(17.3f, 5.1f, 11.7f);
        const int ringVerts = RING_SEGMENTS + 1;
        const Ogre::Real hoodThickness = 1.0f + settings.roughness;

        // Triangle with the normal turned towards wantedNormal (no winding mistakes: the tube is seen from inside, the hood from outside)
        auto addTriangle = [&outMesh](Ogre::uint32 a, Ogre::uint32 b, Ogre::uint32 c, const Ogre::Vector3& wantedNormal)
        {
            const Ogre::Vector3& pa = outMesh.positions[a];
            const Ogre::Vector3 normal = (outMesh.positions[b] - pa).crossProduct(outMesh.positions[c] - pa);
            if (normal.squaredLength() < 1e-12f)
            {
                return;
            }
            if (normal.dotProduct(wantedNormal) < 0.0f)
            {
                std::swap(b, c);
            }
            outMesh.indices.push_back(a);
            outMesh.indices.push_back(b);
            outMesh.indices.push_back(c);
        };

        auto addVertex = [&outMesh](const Ogre::Vector3& position, const Ogre::Vector2& uv) -> Ogre::uint32
        {
            outMesh.positions.push_back(position);
            outMesh.uvs.push_back(uv);
            return static_cast<Ogre::uint32>(outMesh.positions.size() - 1u);
        };

        // Profile point k of a ring: ellipse with flat floor. Returns the point relative to the floor centre (side, up) and whether it lies on the floor.
        auto profile = [](const Ring& ring, int k, Ogre::Real grow, Ogre::Real& outX, Ogre::Real& outY, Ogre::Real& outEx, Ogre::Real& outEy) -> bool
        {
            const Ogre::Real theta = -Ogre::Math::HALF_PI + Ogre::Math::TWO_PI * static_cast<Ogre::Real>(k) / static_cast<Ogre::Real>(RING_SEGMENTS);
            outEx = std::cos(theta);
            outEy = std::sin(theta);
            const Ogre::Real semiY = ring.height / 1.6f;
            const Ogre::Real centreY = semiY * 0.6f;
            const Ogre::Real ellipseY = centreY + (semiY + grow) * outEy;
            outX = (ring.halfWidth + grow) * outEx;
            outY = ellipseY;
            // On the floor of the inner tube (sin < -0.6)
            return centreY + semiY * outEy <= 0.0f;
        };

        std::vector<Ogre::uint32> inner(rings.size() * static_cast<size_t>(ringVerts));
        std::vector<Ogre::uint32> outer;
        size_t hoodRings = 0u;
        while (hoodRings < rings.size() && true == rings[hoodRings].hood)
        {
            ++hoodRings;
        }
        if (hoodRings > 0u)
        {
            outer.resize(hoodRings * static_cast<size_t>(ringVerts));
        }

        for (size_t r = 0; r < rings.size(); ++r)
        {
            const Ring& ring = rings[r];
            const Ogre::Real semiY = ring.height / 1.6f;

            // Inner tube
            std::vector<Ogre::Vector3> points(ringVerts);
            for (int k = 0; k < ringVerts; ++k)
            {
                Ogre::Real x, y, ex, ey;
                const bool onFloor = profile(ring, k % RING_SEGMENTS, 0.0f, x, y, ex, ey);
                if (true == onFloor)
                {
                    y = 0.0f;
                }
                Ogre::Vector3 point = ring.floor + ring.side * x + ring.up * y;
                if (false == onFloor && ring.roughness > 0.0f)
                {
                    // Outward along the ellipse normal, fading out towards the floor edge
                    Ogre::Vector3 ellipseNormal = ring.side * (ex / std::max(0.1f, ring.halfWidth)) + ring.up * (ey / std::max(0.1f, semiY));
                    ellipseNormal.normalise();
                    const Ogre::Real weight = smooth01(y / 0.8f);
                    const Ogre::Real n = 0.7f * this->noise3(point * 0.22f) + 0.3f * this->noise3(point * 0.6f + noiseOffset);
                    point += ellipseNormal * (ring.roughness * weight * n);
                }
                points[k] = point;
            }
            // The seam vertex is the same point
            points[RING_SEGMENTS] = points[0];

            Ogre::Real arc = 0.0f;
            for (int k = 0; k < ringVerts; ++k)
            {
                if (k > 0)
                {
                    arc += points[k].distance(points[k - 1]);
                }
                inner[r * ringVerts + k] = addVertex(points[k], Ogre::Vector2(ring.s * invTexture, arc * invTexture));
            }

            // Rock hood: outer shell, its floor part becomes a bottom plate HOOD_SKIRT below the floor (closed volume)
            if (r < hoodRings)
            {
                std::vector<Ogre::Vector3> outerPoints(ringVerts);
                for (int k = 0; k < ringVerts; ++k)
                {
                    Ogre::Real x, y, ex, ey;
                    const bool onFloor = profile(ring, k % RING_SEGMENTS, hoodThickness, x, y, ex, ey);
                    if (true == onFloor)
                    {
                        y = -HOOD_SKIRT;
                    }
                    Ogre::Vector3 point = ring.floor + ring.side * x + ring.up * y;
                    if (false == onFloor && ring.roughness > 0.0f)
                    {
                        Ogre::Vector3 ellipseNormal = ring.side * (ex / std::max(0.1f, ring.halfWidth)) + ring.up * (ey / std::max(0.1f, semiY));
                        ellipseNormal.normalise();
                        const Ogre::Real n = 0.7f * this->noise3(point * 0.22f + noiseOffset) + 0.3f * this->noise3(point * 0.6f);
                        point += ellipseNormal * (ring.roughness * 0.8f * n);
                    }
                    outerPoints[k] = point;
                }
                outerPoints[RING_SEGMENTS] = outerPoints[0];

                Ogre::Real outerArc = 0.0f;
                for (int k = 0; k < ringVerts; ++k)
                {
                    if (k > 0)
                    {
                        outerArc += outerPoints[k].distance(outerPoints[k - 1]);
                    }
                    outer[r * ringVerts + k] = addVertex(outerPoints[k], Ogre::Vector2(ring.s * invTexture, outerArc * invTexture));
                }
            }
        }

        // Inner tube: seen from inside
        for (size_t r = 0; r + 1u < rings.size(); ++r)
        {
            const Ring& ring = rings[r];
            const Ogre::Vector3 axis = ring.floor + ring.up * (ring.height / 1.6f * 0.6f);
            for (int k = 0; k < RING_SEGMENTS; ++k)
            {
                const Ogre::uint32 a = inner[r * ringVerts + k];
                const Ogre::uint32 b = inner[r * ringVerts + k + 1];
                const Ogre::uint32 c = inner[(r + 1u) * ringVerts + k];
                const Ogre::uint32 d = inner[(r + 1u) * ringVerts + k + 1];
                const Ogre::Vector3 wanted = axis - (outMesh.positions[a] + outMesh.positions[d]) * 0.5f;
                addTriangle(a, b, c, wanted);
                addTriangle(b, d, c, wanted);
            }
        }

        // End cap of the hall, seen from inside (facing back along the path)
        {
            const Ring& last = rings.back();
            const size_t r = rings.size() - 1u;
            const Ogre::Vector3 centre = last.floor + last.up * (last.height / 1.6f * 0.6f);
            const Ogre::uint32 centreIndex = addVertex(centre, Ogre::Vector2(last.s * invTexture, 0.0f));
            for (int k = 0; k < RING_SEGMENTS; ++k)
            {
                addTriangle(inner[r * ringVerts + k], inner[r * ringVerts + k + 1], centreIndex, -last.forward);
            }
        }

        // Hood: seen from outside, plus the front face between the tube and the hood at the entrance
        if (hoodRings > 0u)
        {
            for (size_t r = 0; r + 1u < hoodRings; ++r)
            {
                const Ring& ring = rings[r];
                const Ogre::Vector3 axis = ring.floor + ring.up * (ring.height / 1.6f * 0.6f);
                for (int k = 0; k < RING_SEGMENTS; ++k)
                {
                    const Ogre::uint32 a = outer[r * ringVerts + k];
                    const Ogre::uint32 b = outer[r * ringVerts + k + 1];
                    const Ogre::uint32 c = outer[(r + 1u) * ringVerts + k];
                    const Ogre::uint32 d = outer[(r + 1u) * ringVerts + k + 1];
                    const Ogre::Vector3 wanted = (outMesh.positions[a] + outMesh.positions[d]) * 0.5f - axis;
                    addTriangle(a, b, c, wanted);
                    addTriangle(b, d, c, wanted);
                }
            }

            // Front face: own vertices (own flat normals)
            const Ring& first = rings.front();
            std::vector<Ogre::uint32> frontInner(ringVerts);
            std::vector<Ogre::uint32> frontOuter(ringVerts);
            for (int k = 0; k < ringVerts; ++k)
            {
                const Ogre::Vector3 pi = outMesh.positions[inner[k]];
                const Ogre::Vector3 po = outMesh.positions[outer[k]];
                const Ogre::Real vi = (pi - first.floor).dotProduct(first.up) * invTexture;
                const Ogre::Real ui = (pi - first.floor).dotProduct(first.side) * invTexture;
                const Ogre::Real vo = (po - first.floor).dotProduct(first.up) * invTexture;
                const Ogre::Real uo = (po - first.floor).dotProduct(first.side) * invTexture;
                frontInner[k] = addVertex(pi, Ogre::Vector2(ui, vi));
                frontOuter[k] = addVertex(po, Ogre::Vector2(uo, vo));
            }
            for (int k = 0; k < RING_SEGMENTS; ++k)
            {
                addTriangle(frontInner[k], frontInner[k + 1], frontOuter[k], -first.forward);
                addTriangle(frontInner[k + 1], frontOuter[k + 1], frontOuter[k], -first.forward);
            }
        }

        // Smooth normals and UV tangents from the triangles
        const size_t vertexCount = outMesh.positions.size();
        outMesh.normals.assign(vertexCount, Ogre::Vector3::ZERO);
        outMesh.uvTangents.assign(vertexCount, Ogre::Vector3::ZERO);
        std::vector<Ogre::Vector3> bitangents(vertexCount, Ogre::Vector3::ZERO);
        for (size_t t = 0; t + 2u < outMesh.indices.size(); t += 3u)
        {
            const Ogre::uint32 a = outMesh.indices[t];
            const Ogre::uint32 b = outMesh.indices[t + 1u];
            const Ogre::uint32 c = outMesh.indices[t + 2u];
            const Ogre::Vector3 e1 = outMesh.positions[b] - outMesh.positions[a];
            const Ogre::Vector3 e2 = outMesh.positions[c] - outMesh.positions[a];
            const Ogre::Vector3 faceNormal = e1.crossProduct(e2);
            const Ogre::Vector2 d1 = outMesh.uvs[b] - outMesh.uvs[a];
            const Ogre::Vector2 d2 = outMesh.uvs[c] - outMesh.uvs[a];
            const Ogre::Real det = d1.x * d2.y - d2.x * d1.y;
            Ogre::Vector3 tangent = Ogre::Vector3::ZERO;
            Ogre::Vector3 bitangent = Ogre::Vector3::ZERO;
            if (std::abs(det) > 1e-12f)
            {
                const Ogre::Real inv = 1.0f / det;
                tangent = (e1 * d2.y - e2 * d1.y) * inv;
                bitangent = (e2 * d1.x - e1 * d2.x) * inv;
            }
            for (Ogre::uint32 v : {a, b, c})
            {
                outMesh.normals[v] += faceNormal;
                outMesh.uvTangents[v] += tangent;
                bitangents[v] += bitangent;
            }
        }
        // Seam of the rings: both copies of the seam vertex get the same normal
        auto joinSeam = [&outMesh, ringVerts](const std::vector<Ogre::uint32>& ringIndices)
        {
            for (size_t base = 0; base + static_cast<size_t>(ringVerts) <= ringIndices.size(); base += static_cast<size_t>(ringVerts))
            {
                const Ogre::uint32 first = ringIndices[base];
                const Ogre::uint32 last = ringIndices[base + RING_SEGMENTS];
                const Ogre::Vector3 sum = outMesh.normals[first] + outMesh.normals[last];
                outMesh.normals[first] = sum;
                outMesh.normals[last] = sum;
            }
        };
        joinSeam(inner);
        joinSeam(outer);

        // Normal, tangent (Gram-Schmidt) and the handedness of the UV frame (w of the tangent)
        outMesh.handedness.assign(vertexCount, 1.0f);
        for (size_t v = 0; v < vertexCount; ++v)
        {
            Ogre::Vector3 normal = outMesh.normals[v];
            if (normal.squaredLength() < 1e-12f)
            {
                normal = Ogre::Vector3::UNIT_Y;
            }
            normal.normalise();
            outMesh.normals[v] = normal;

            Ogre::Vector3 tangent = outMesh.uvTangents[v] - normal * normal.dotProduct(outMesh.uvTangents[v]);
            if (tangent.squaredLength() < 1e-12f)
            {
                tangent = normal.perpendicular();
            }
            tangent.normalise();
            outMesh.uvTangents[v] = tangent;
            outMesh.handedness[v] = normal.crossProduct(tangent).dotProduct(bitangents[v]) < 0.0f ? -1.0f : 1.0f;
        }
    }

    // =========================================================================
    //  Caves
    // =========================================================================

    void PlanetCaveComponent::buildCave(PlanetTerraComponent* planetTerraComponent, unsigned int index)
    {
        const Settings settings = this->readSettings();
        const Ogre::Real radius = planetTerraComponent->getPlanetTerra()->getRadius();

        std::vector<Ring> rings;
        Ogre::Real mouthEnd = 0.0f;
        Ogre::Real dropDepth = 0.0f;
        if (false == this->planCave(planetTerraComponent, index, settings, rings, mouthEnd, dropDepth))
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[PlanetCaveComponent] No fitting place found for cave " + Ogre::StringConverter::toString(index) + " on '" + this->gameObjectPtr->getName() +
                                                                                  "' (too flat, too much water or the terrain above is too thin). Try another seed, a lower 'Entrance Min Slope' or a smaller 'Tunnel Length'.");
            return;
        }

        Mesh mesh;
        this->buildMesh(rings, settings, mesh);
        if (true == mesh.indices.empty())
        {
            return;
        }

        Cave cave;
        cave.id = CAVE_ID_BASE + static_cast<unsigned long>(index);

        // Ring of s = 0 is the entrance, ring of s = length + hall radius the middle of the hall
        size_t entranceRing = 0u;
        size_t hallRing = 0u;
        Ogre::Real maxSize = 0.0f;
        cave.pathFloor.reserve(rings.size());
        cave.pathUp.reserve(rings.size());
        cave.pathHalfWidth.reserve(rings.size());
        cave.pathHeight.reserve(rings.size());
        Ogre::Vector3 centre = Ogre::Vector3::ZERO;
        for (size_t i = 0; i < rings.size(); ++i)
        {
            const Ring& ring = rings[i];
            if (ring.s <= 0.0f)
            {
                entranceRing = i;
            }
            if (ring.s <= settings.length + settings.hallRadius)
            {
                hallRing = i;
            }
            cave.pathFloor.push_back(ring.floor);
            cave.pathUp.push_back(ring.up);
            cave.pathHalfWidth.push_back(ring.halfWidth);
            cave.pathHeight.push_back(ring.height);
            cave.pathS.push_back(ring.s);
            centre += ring.floor;
            maxSize = std::max(maxSize, std::max(ring.halfWidth, ring.height));
        }
        centre /= static_cast<Ogre::Real>(rings.size());
        cave.entrance = rings[entranceRing].floor;
        cave.hallCentre = rings[hallRing].floor;
        cave.boundsCentre = centre;
        for (const Ring& ring : rings)
        {
            cave.boundsRadius = std::max(cave.boundsRadius, ring.floor.distance(centre));
        }
        cave.boundsRadius += maxSize + settings.roughness + 2.0f;

        // Entrance: the terrain quads over the start of the tunnel are left out (from 0.5 m behind the porch to the end of the entrance)
        const Ogre::Vector3 holeStart = (rings[0].up + rings[std::min<size_t>(1u, rings.size() - 1u)].up).normalisedCopy();
        size_t mouthRing = 0u;
        while (mouthRing + 1u < rings.size() && rings[mouthRing].s < mouthEnd)
        {
            ++mouthRing;
        }
        const Ogre::Vector3 holeEnd = rings[mouthRing].up;
        const Ogre::Vector3 holeCentre = (holeStart + holeEnd).normalisedCopy();
        Ogre::Vector3 holeAxis = holeEnd - holeStart;
        if (holeAxis.squaredLength() < 1e-12f)
        {
            holeAxis = rings[0].forward;
        }
        const Ogre::Real halfU = (mouthEnd + 0.5f) * 0.5f + 0.25f;
        // Narrower than the tube: the cut never opens the inside of the rock hood
        const Ogre::Real halfV = settings.halfWidth * 0.72f;
        Ogre::Real footprint = 0.0f;
        for (const Ring& ring : rings)
        {
            footprint = std::max(footprint, std::acos(Ogre::Math::Clamp(ring.up.dotProduct(holeCentre), -1.0f, 1.0f)) * radius);
        }
        footprint += maxSize + 8.0f;
        planetTerraComponent->setSurfaceHole(cave.id, holeCentre, holeAxis, halfU, halfV, footprint, dropDepth, std::max(12.0f, settings.height + 6.0f));

        // Collision: the same triangles, planet-local
        std::vector<float> collisionVertices;
        collisionVertices.reserve(mesh.positions.size() * 3u);
        for (const Ogre::Vector3& position : mesh.positions)
        {
            collisionVertices.push_back(position.x);
            collisionVertices.push_back(position.y);
            collisionVertices.push_back(position.z);
        }
        std::vector<int> collisionIndices(mesh.indices.begin(), mesh.indices.end());
        planetTerraComponent->setUndergroundCollision(cave.id, collisionVertices, collisionIndices, cave.boundsCentre, cave.boundsRadius);

        // Ground that is built from the height function (dug ground of a PlanetDigComponent) keeps the cave hollow.
        // Signed distance: union of one floor disc per path point (radius = half width, height = tunnel height), negative inside.
        {
            const std::vector<Ogre::Vector3> floors = cave.pathFloor;
            const std::vector<Ogre::Vector3> ups = cave.pathUp;
            const std::vector<Ogre::Real> halfWidths = cave.pathHalfWidth;
            const std::vector<Ogre::Real> heights = cave.pathHeight;
            PlanetTerraComponent::UndergroundCarver carver = [floors, ups, halfWidths, heights](const Ogre::Vector3& position) -> Ogre::Real
            {
                Ogre::Real distance = std::numeric_limits<Ogre::Real>::max();
                for (size_t i = 0; i < floors.size(); ++i)
                {
                    const Ogre::Vector3 offset = position - floors[i];
                    const Ogre::Real above = offset.dotProduct(ups[i]);
                    const Ogre::Real across = (offset - ups[i] * above).length();
                    const Ogre::Real slab = std::max(std::max(-above, above - heights[i]), across - halfWidths[i]);
                    distance = std::min(distance, slab);
                }
                return distance;
            };
            planetTerraComponent->setUndergroundCarver(cave.id, carver, cave.boundsCentre, cave.boundsRadius + 4.0f);
        }

        cave.mouthEnd = mouthEnd;
        this->placeTorches(cave, rings);

        cave.render = std::make_shared<CaveRender>();
        this->createCaveRender(cave, mesh);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetCaveComponent] Cave " + Ogre::StringConverter::toString(index) + " on '" + this->gameObjectPtr->getName() + "': entrance " +
                                                                               Ogre::StringConverter::toString(cave.entrance) + ", hall " + Ogre::StringConverter::toString(cave.hallCentre) + ", entrance length " +
                                                                               Ogre::StringConverter::toString(mouthEnd) + " m, " + Ogre::StringConverter::toString(mesh.indices.size() / 3u) + " triangles");

        this->caves.push_back(std::move(cave));
    }

    void PlanetCaveComponent::createCaveRender(const Cave& cave, const Mesh& mesh)
    {
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        const unsigned int visibilityFlags = this->gameObjectPtr->getRenderCategoryId();
        const Ogre::String datablockName = this->datablock->getString();
        const Ogre::Real renderingDistance = this->viewDistance->getReal();
        const bool shadows = this->castShadows->getBool();
        const Ogre::String meshName = "PlanetCave_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(this->meshCounter++);
        const Ogre::Vector3 origin = cave.entrance;
        std::shared_ptr<CaveRender> caveRender = cave.render;
        caveRender->meshName = meshName;

        // Position, normal, tangent (w = handedness), uv; relative to the entrance (small floats)
        std::vector<float> vertices;
        vertices.reserve(mesh.positions.size() * 12u);
        Ogre::Vector3 aabbMin(std::numeric_limits<Ogre::Real>::max());
        Ogre::Vector3 aabbMax(-std::numeric_limits<Ogre::Real>::max());
        for (size_t v = 0; v < mesh.positions.size(); ++v)
        {
            const Ogre::Vector3 local = mesh.positions[v] - origin;
            aabbMin.makeFloor(local);
            aabbMax.makeCeil(local);
            vertices.push_back(local.x);
            vertices.push_back(local.y);
            vertices.push_back(local.z);
            vertices.push_back(mesh.normals[v].x);
            vertices.push_back(mesh.normals[v].y);
            vertices.push_back(mesh.normals[v].z);
            vertices.push_back(mesh.uvTangents[v].x);
            vertices.push_back(mesh.uvTangents[v].y);
            vertices.push_back(mesh.uvTangents[v].z);
            vertices.push_back(mesh.handedness[v]);
            vertices.push_back(mesh.uvs[v].x);
            vertices.push_back(mesh.uvs[v].y);
        }
        std::vector<Ogre::uint32> indices = mesh.indices;

        NOWA::GraphicsModule::RenderCommand renderCommand =
            [this, sceneManager, caveRender, origin, meshName, datablockName, renderingDistance, shadows, visibilityFlags, vertices = std::move(vertices), indices = std::move(indices), aabbMin, aabbMax]()
        {
            if (nullptr == this->rootNode)
            {
                return;
            }

            Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
            Ogre::HlmsDatablock* datablock = nullptr;
            Ogre::Hlms* hlmsPbs = hlmsManager->getHlms(Ogre::HLMS_PBS);
            if (nullptr != hlmsPbs)
            {
                datablock = hlmsPbs->getDatablock(datablockName);
            }
            if (nullptr == datablock)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetCaveComponent] Datablock '" + datablockName + "' not found in PBS, the cave uses the default material.");
            }

            Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

            const size_t vertexCount = vertices.size() / 12u;
            float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertices.size() * sizeof(float), Ogre::MEMCATEGORY_GEOMETRY));
            std::memcpy(vertexData, vertices.data(), vertices.size() * sizeof(float));
            Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(indices.size() * sizeof(Ogre::uint32), Ogre::MEMCATEGORY_GEOMETRY));
            std::memcpy(indexData, indices.data(), indices.size() * sizeof(Ogre::uint32));

            Ogre::VertexElement2Vec elements;
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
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
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetCaveComponent] createVertexBuffer failed: " + e.getDescription());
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
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetCaveComponent] createIndexBuffer failed: " + e.getDescription());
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
            if (nullptr != datablock && nullptr != datablock->getNameStr())
            {
                subMesh->mMaterialName = *datablock->getNameStr();
            }
            Ogre::Aabb bounds;
            bounds.setExtents(aabbMin, aabbMax);
            mesh->_setBounds(bounds, false);
            mesh->_setBoundingSphereRadius(bounds.getRadius());

            caveRender->node = this->rootNode->createChildSceneNode(Ogre::SCENE_DYNAMIC, origin);

            Ogre::Item* item = sceneManager->createItem(mesh, Ogre::SCENE_DYNAMIC);
            item->setName(meshName + "_Item");
            if (nullptr != datablock)
            {
                item->getSubItem(0)->setDatablock(datablock);
            }
            item->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
            item->setCastShadows(shadows);
            item->setRenderingDistance(renderingDistance);
            // Not hit by picking or ray queries (landing, placing objects on the planet)
            item->setQueryFlags(0u);
            item->setVisibilityFlags(visibilityFlags);

            caveRender->node->attachObject(item);
            caveRender->item = item;
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PlanetCaveComponent::createCave");
    }

    void PlanetCaveComponent::destroyCaveRender(const std::shared_ptr<CaveRender>& caveRender)
    {
        if (nullptr == caveRender)
        {
            return;
        }
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

        // Runs after the create command of the same cave (render commands keep their order)
        NOWA::GraphicsModule::RenderCommand renderCommand = [sceneManager, caveRender]()
        {
            if (nullptr != caveRender->item)
            {
                if (nullptr != caveRender->item->getParentSceneNode())
                {
                    caveRender->item->detachFromParent();
                }
                sceneManager->destroyItem(caveRender->item);
                caveRender->item = nullptr;
            }
            if (nullptr != caveRender->node)
            {
                sceneManager->destroySceneNode(caveRender->node);
                caveRender->node = nullptr;
            }
            if (false == caveRender->meshName.empty())
            {
                Ogre::ResourcePtr mesh = Ogre::MeshManager::getSingleton().getByName(caveRender->meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
                if (false == mesh.isNull())
                {
                    Ogre::MeshManager::getSingleton().remove(mesh->getHandle());
                }
                caveRender->meshName.clear();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PlanetCaveComponent::destroyCave");
    }

    void PlanetCaveComponent::destroyAllCaves(bool wait)
    {
        PlanetTerraComponent* planetTerraComponent = this->findPlanetTerraComponent();
        for (Cave& cave : this->caves)
        {
            if (nullptr != planetTerraComponent)
            {
                planetTerraComponent->removeSurfaceHole(cave.id);
                planetTerraComponent->removeUndergroundCollision(cave.id);
                planetTerraComponent->removeUndergroundCarver(cave.id);
            }
            this->destroyCaveRender(cave.render);
        }
        const bool hadCaves = false == this->caves.empty();
        this->caves.clear();
        this->nextCaveIndex = 0u;

        // Daylight again, torches off
        this->currentDarkness = 0.0f;
        if (nullptr != planetTerraComponent)
        {
            planetTerraComponent->setCaveShelter(0.0f);
        }
        this->destroyTorchLights();

        if (true == wait && true == hadCaves)
        {
            // An empty command after the destroys: when it ran, all of them ran
            NOWA::GraphicsModule::RenderCommand renderCommand = []()
            {
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetCaveComponent::destroyAllCaves");
        }
    }

    void PlanetCaveComponent::ensureRootNode(void)
    {
        if (nullptr != this->rootNode)
        {
            return;
        }
        Ogre::SceneNode* planetNode = this->gameObjectPtr->getSceneNode();
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, planetNode]()
        {
            this->rootNode = planetNode->createChildSceneNode(Ogre::SCENE_DYNAMIC);
            this->rootNode->setName(this->gameObjectPtr->getName() + "_PlanetCaves");
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetCaveComponent::ensureRootNode");
    }

    void PlanetCaveComponent::destroyRootNode(void)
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
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetCaveComponent::destroyRootNode");
    }

    void PlanetCaveComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // The caves need the LOD surface, which only exists while simulating
        if (true == notSimulating || false == this->activated->getBool())
        {
            return;
        }

        PlanetTerraComponent* planetTerraComponent = this->findPlanetTerraComponent();
        if (nullptr == planetTerraComponent || nullptr == planetTerraComponent->getPlanetTerra() || false == planetTerraComponent->isLodActive())
        {
            return;
        }

        if (true == this->generationRequested)
        {
            this->generationRequested = false;
            this->destroyAllCaves(false);
        }

        // One cave per frame
        if (this->nextCaveIndex < std::min(this->caveCount->getUInt(), MAX_CAVES))
        {
            this->ensureRootNode();
            this->buildCave(planetTerraComponent, this->nextCaveIndex);
            ++this->nextCaveIndex;
        }

        this->updateAtmosphere(planetTerraComponent, dt);
    }

    void PlanetCaveComponent::placeTorches(Cave& cave, const std::vector<Ring>& rings) const
    {
        cave.torches.clear();
        const Ogre::Real spacing = this->torchSpacing->getReal();
        if (spacing <= 0.0f || true == rings.empty())
        {
            return;
        }

        // The first torch a few metres behind the entrance (outside it is bright anyway), then every 'Torch Spacing' metres, left and right in turn
        Ogre::Real nextS = cave.mouthEnd + 4.0f;
        Ogre::Real sideSign = 1.0f;
        for (const Ring& ring : rings)
        {
            if (ring.s < nextS)
            {
                continue;
            }
            nextS = ring.s + spacing;

            // Cross section: ellipse with the half axes halfWidth and B = height / 1.6, centre 0.6 B above the floor (see buildMesh).
            // The torch hangs at 55 % of the height, a little in front of the wall (the wall noise may reach in by the roughness).
            const Ogre::Real b = ring.height / 1.6f;
            const Ogre::Real centreY = 0.6f * b;
            const Ogre::Real torchY = ring.height * 0.55f;
            const Ogre::Real v = Ogre::Math::Clamp((torchY - centreY) / b, -1.0f, 1.0f);
            const Ogre::Real wallX = ring.halfWidth * std::sqrt(std::max(0.0f, 1.0f - v * v));
            const Ogre::Real torchX = std::max(0.3f, wallX - ring.roughness - 0.4f);

            cave.torches.push_back(ring.floor + ring.up * torchY + ring.side * (torchX * sideSign));
            sideSign = -sideSign;
        }
    }

    void PlanetCaveComponent::updateAtmosphere(PlanetTerraComponent* planetTerraComponent, Ogre::Real dt)
    {
        Ogre::Camera* camera = nullptr;
        if (nullptr != AppStateManager::getSingletonPtr()->getCameraManager())
        {
            camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        }
        if (nullptr == camera)
        {
            return;
        }

        Ogre::Vector3 cameraLocal = this->gameObjectPtr->getOrientation().Inverse() * (camera->getDerivedPosition() - this->gameObjectPtr->getPosition());
        cameraLocal /= this->gameObjectPtr->getScale();

        // 1) Darkness: how far the camera is behind the entrance of the cave it is in (deepest path point that holds it)
        const Ogre::Real depth = std::max(1.0f, this->darknessDepth->getReal());
        Ogre::Real targetDarkness = 0.0f;
        for (const Cave& cave : this->caves)
        {
            if (cameraLocal.distance(cave.boundsCentre) > cave.boundsRadius)
            {
                continue;
            }
            for (size_t i = 0; i < cave.pathFloor.size(); ++i)
            {
                const Ogre::Vector3 offset = cameraLocal - cave.pathFloor[i];
                const Ogre::Real above = offset.dotProduct(cave.pathUp[i]);
                if (above < -0.5f || above > cave.pathHeight[i] + 0.5f)
                {
                    continue;
                }
                const Ogre::Vector3 across = offset - cave.pathUp[i] * above;
                if (across.length() > cave.pathHalfWidth[i] + 0.5f)
                {
                    continue;
                }
                // Darkness starts in the middle of the entrance
                Ogre::Real t = Ogre::Math::Clamp((cave.pathS[i] - cave.mouthEnd * 0.5f) / depth, 0.0f, 1.0f);
                t = t * t * (3.0f - 2.0f * t);
                targetDarkness = std::max(targetDarkness, t);
            }
        }
        targetDarkness *= Ogre::Math::Clamp(this->caveDarkness->getReal(), 0.0f, 1.0f);
        // Eyes adapt: a short fade instead of a jump
        this->currentDarkness = MathHelper::getInstance()->lowPassFilter(targetDarkness, this->currentDarkness, std::min(1.0f, dt * 3.0f));
        if (this->currentDarkness < 0.001f && targetDarkness <= 0.0f)
        {
            this->currentDarkness = 0.0f;
        }
        planetTerraComponent->setCaveShelter(this->currentDarkness);

        // 2) Torches: the nearest ones get one of the 'Max Torch Lights' point lights
        const unsigned int maxLights = std::min(this->maxTorchLights->getUInt(), 16u);
        if (0u == maxLights || nullptr == this->rootNode)
        {
            return;
        }

        const Ogre::Real range = std::max(1.0f, this->torchRange->getReal());
        const Ogre::Real reach = range * 2.5f;
        std::vector<std::pair<Ogre::Real, Ogre::Vector3>> nearTorches;
        for (const Cave& cave : this->caves)
        {
            if (cameraLocal.distance(cave.boundsCentre) > cave.boundsRadius + reach)
            {
                continue;
            }
            for (const Ogre::Vector3& torch : cave.torches)
            {
                const Ogre::Real distance = torch.distance(cameraLocal);
                if (distance < reach)
                {
                    nearTorches.emplace_back(distance, torch);
                }
            }
        }
        std::sort(nearTorches.begin(), nearTorches.end(),
            [](const std::pair<Ogre::Real, Ogre::Vector3>& a, const std::pair<Ogre::Real, Ogre::Vector3>& b)
            {
                return a.first < b.first;
            });
        if (nearTorches.size() > maxLights)
        {
            nearTorches.resize(maxLights);
        }

        if (true == nearTorches.empty() && false == this->torchClosureActive)
        {
            return;
        }

        this->torchTime += dt;
        std::vector<Ogre::Vector3> positions;
        std::vector<Ogre::Real> powers;
        positions.reserve(nearTorches.size());
        powers.reserve(nearTorches.size());
        const Ogre::Real basePower = this->torchPower->getReal();
        for (const auto& torch : nearTorches)
        {
            // Flicker from the position (each torch its own rhythm), two sines that do not repeat in step
            const Ogre::Real phase = torch.second.x * 0.37f + torch.second.y * 0.71f + torch.second.z * 0.53f;
            const Ogre::Real flicker = 0.86f + 0.09f * std::sin(this->torchTime * 13.0f + phase) + 0.05f * std::sin(this->torchTime * 29.0f + phase * 1.7f);
            positions.push_back(torch.second);
            powers.push_back(basePower * flicker);
        }

        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        const Ogre::Vector3 colour = this->torchColor->getVector3();
        auto closureFunction = [this, sceneManager, positions, powers, colour, range, maxLights](Ogre::Real)
        {
            if (nullptr == this->rootNode)
            {
                return;
            }
            while (this->torchLights.size() < maxLights)
            {
                Ogre::Light* light = sceneManager->createLight();
                light->setType(Ogre::Light::LT_POINT);
                light->setCastShadows(false);
                Ogre::SceneNode* node = this->rootNode->createChildSceneNode(Ogre::SCENE_DYNAMIC);
                node->attachObject(light);
                light->setVisible(false);
                this->torchLights.push_back(light);
            }
            for (size_t i = 0; i < this->torchLights.size(); ++i)
            {
                Ogre::Light* light = this->torchLights[i];
                if (i < positions.size())
                {
                    light->getParentSceneNode()->setPosition(positions[i]);
                    light->setDiffuseColour(colour.x, colour.y, colour.z);
                    light->setSpecularColour(colour.x, colour.y, colour.z);
                    light->setPowerScale(powers[i]);
                    light->setAttenuationBasedOnRadius(range, 0.01f);
                    light->setVisible(true);
                }
                else
                {
                    light->setVisible(false);
                }
            }
        };
        const Ogre::String closureId = this->gameObjectPtr->getName() + "::PlanetCaveTorches";
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(closureId, closureFunction, false);
        this->torchClosureActive = false == positions.empty();
    }

    void PlanetCaveComponent::destroyTorchLights(void)
    {
        const Ogre::String closureId = this->gameObjectPtr->getName() + "::PlanetCaveTorches";
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(closureId);
        this->torchClosureActive = false;
        this->torchTime = 0.0f;

        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, sceneManager]()
        {
            for (Ogre::Light* light : this->torchLights)
            {
                Ogre::SceneNode* node = light->getParentSceneNode();
                if (nullptr != node)
                {
                    node->detachObject(light);
                    sceneManager->destroySceneNode(node);
                }
                sceneManager->destroyLight(light);
            }
            this->torchLights.clear();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetCaveComponent::destroyTorchLights");
    }

    Ogre::Vector3 PlanetCaveComponent::localToWorld(const Ogre::Vector3& local) const
    {
        return this->gameObjectPtr->getOrientation() * (local * this->gameObjectPtr->getScale()) + this->gameObjectPtr->getPosition();
    }

    unsigned int PlanetCaveComponent::getGeneratedCaveCount(void) const
    {
        return static_cast<unsigned int>(this->caves.size());
    }

    Ogre::Vector3 PlanetCaveComponent::getEntrancePosition(unsigned int index) const
    {
        if (index >= this->caves.size())
        {
            return Ogre::Vector3::ZERO;
        }
        return this->localToWorld(this->caves[index].entrance);
    }

    Ogre::Vector3 PlanetCaveComponent::getHallPosition(unsigned int index) const
    {
        if (index >= this->caves.size())
        {
            return Ogre::Vector3::ZERO;
        }
        return this->localToWorld(this->caves[index].hallCentre);
    }

    bool PlanetCaveComponent::isInsideCave(const Ogre::Vector3& worldPosition) const
    {
        if (true == this->caves.empty())
        {
            return false;
        }
        Ogre::Vector3 local = this->gameObjectPtr->getOrientation().Inverse() * (worldPosition - this->gameObjectPtr->getPosition());
        local /= this->gameObjectPtr->getScale();

        for (const Cave& cave : this->caves)
        {
            if (local.distance(cave.boundsCentre) > cave.boundsRadius)
            {
                continue;
            }
            for (size_t i = 0; i < cave.pathFloor.size(); ++i)
            {
                const Ogre::Vector3 offset = local - cave.pathFloor[i];
                const Ogre::Real above = offset.dotProduct(cave.pathUp[i]);
                if (above < -0.5f || above > cave.pathHeight[i] + 0.5f)
                {
                    continue;
                }
                const Ogre::Vector3 across = offset - cave.pathUp[i] * above;
                if (across.length() <= cave.pathHalfWidth[i] + 0.5f)
                {
                    return true;
                }
            }
        }
        return false;
    }

    void PlanetCaveComponent::regenerate(void)
    {
        this->generationRequested = true;
    }

    // =========================================================================
    //  Attributes
    // =========================================================================

    void PlanetCaveComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (PlanetCaveComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (PlanetCaveComponent::AttrCaveCount() == attribute->getName())
        {
            this->setCaveCount(attribute->getUInt());
        }
        else if (PlanetCaveComponent::AttrSeed() == attribute->getName())
        {
            this->setSeed(attribute->getUInt());
        }
        else if (PlanetCaveComponent::AttrTunnelWidth() == attribute->getName())
        {
            this->setTunnelWidth(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrTunnelHeight() == attribute->getName())
        {
            this->setTunnelHeight(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrTunnelLength() == attribute->getName())
        {
            this->setTunnelLength(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrTunnelSlope() == attribute->getName())
        {
            this->setTunnelSlope(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrTunnelWinding() == attribute->getName())
        {
            this->setTunnelWinding(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrCaveDepth() == attribute->getName())
        {
            this->setCaveDepth(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrHallRadius() == attribute->getName())
        {
            this->setHallRadius(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrHallHeight() == attribute->getName())
        {
            this->setHallHeight(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrWallRoughness() == attribute->getName())
        {
            this->setWallRoughness(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrEntranceMinSlope() == attribute->getName())
        {
            this->setEntranceMinSlope(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrPreferCanyonWalls() == attribute->getName())
        {
            this->setPreferCanyonWalls(attribute->getBool());
        }
        else if (PlanetCaveComponent::AttrDatablock() == attribute->getName())
        {
            this->setDatablockName(attribute->getString());
        }
        else if (PlanetCaveComponent::AttrTextureScale() == attribute->getName())
        {
            this->setTextureScale(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrViewDistance() == attribute->getName())
        {
            this->setViewDistance(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrCastShadows() == attribute->getName())
        {
            this->setCastShadows(attribute->getBool());
        }
        else if (PlanetCaveComponent::AttrCaveDarkness() == attribute->getName())
        {
            this->setCaveDarkness(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrDarknessDepth() == attribute->getName())
        {
            this->setDarknessDepth(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrTorchSpacing() == attribute->getName())
        {
            this->setTorchSpacing(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrTorchColor() == attribute->getName())
        {
            this->setTorchColor(attribute->getVector3());
        }
        else if (PlanetCaveComponent::AttrTorchPower() == attribute->getName())
        {
            this->setTorchPower(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrTorchRange() == attribute->getName())
        {
            this->setTorchRange(attribute->getReal());
        }
        else if (PlanetCaveComponent::AttrMaxTorchLights() == attribute->getName())
        {
            this->setMaxTorchLights(attribute->getUInt());
        }
    }

    void PlanetCaveComponent::writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc)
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

        writeProperty("12", PlanetCaveComponent::AttrActivated(), Ogre::StringConverter::toString(this->activated->getBool()));
        writeProperty("2", PlanetCaveComponent::AttrCaveCount(), Ogre::StringConverter::toString(this->caveCount->getUInt()));
        writeProperty("2", PlanetCaveComponent::AttrSeed(), Ogre::StringConverter::toString(this->seed->getUInt()));
        writeProperty("6", PlanetCaveComponent::AttrTunnelWidth(), Ogre::StringConverter::toString(this->tunnelWidth->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrTunnelHeight(), Ogre::StringConverter::toString(this->tunnelHeight->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrTunnelLength(), Ogre::StringConverter::toString(this->tunnelLength->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrTunnelSlope(), Ogre::StringConverter::toString(this->tunnelSlope->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrTunnelWinding(), Ogre::StringConverter::toString(this->tunnelWinding->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrCaveDepth(), Ogre::StringConverter::toString(this->caveDepth->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrHallRadius(), Ogre::StringConverter::toString(this->hallRadius->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrHallHeight(), Ogre::StringConverter::toString(this->hallHeight->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrWallRoughness(), Ogre::StringConverter::toString(this->wallRoughness->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrEntranceMinSlope(), Ogre::StringConverter::toString(this->entranceMinSlope->getReal()));
        writeProperty("12", PlanetCaveComponent::AttrPreferCanyonWalls(), Ogre::StringConverter::toString(this->preferCanyonWalls->getBool()));
        writeProperty("7", PlanetCaveComponent::AttrDatablock(), this->datablock->getString());
        writeProperty("6", PlanetCaveComponent::AttrTextureScale(), Ogre::StringConverter::toString(this->textureScale->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrViewDistance(), Ogre::StringConverter::toString(this->viewDistance->getReal()));
        writeProperty("12", PlanetCaveComponent::AttrCastShadows(), Ogre::StringConverter::toString(this->castShadows->getBool()));
        writeProperty("6", PlanetCaveComponent::AttrCaveDarkness(), Ogre::StringConverter::toString(this->caveDarkness->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrDarknessDepth(), Ogre::StringConverter::toString(this->darknessDepth->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrTorchSpacing(), Ogre::StringConverter::toString(this->torchSpacing->getReal()));
        writeProperty("9", PlanetCaveComponent::AttrTorchColor(), Ogre::StringConverter::toString(this->torchColor->getVector3()));
        writeProperty("6", PlanetCaveComponent::AttrTorchPower(), Ogre::StringConverter::toString(this->torchPower->getReal()));
        writeProperty("6", PlanetCaveComponent::AttrTorchRange(), Ogre::StringConverter::toString(this->torchRange->getReal()));
        writeProperty("2", PlanetCaveComponent::AttrMaxTorchLights(), Ogre::StringConverter::toString(this->maxTorchLights->getUInt()));
    }

    bool PlanetCaveComponent::executeAction(const Ogre::String& actionId, NOWA::Variant* attribute)
    {
        if (PlanetCaveComponent::ActionRegenerate() == actionId)
        {
            this->regenerate();
            return true;
        }
        return false;
    }

    void PlanetCaveComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        if (false == activated)
        {
            this->destroyAllCaves(false);
        }
        this->generationRequested = true;
    }

    bool PlanetCaveComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void PlanetCaveComponent::setCaveCount(unsigned int caveCount)
    {
        this->caveCount->setValue(std::min(caveCount, MAX_CAVES));
        this->generationRequested = true;
    }

    unsigned int PlanetCaveComponent::getCaveCount(void) const
    {
        return this->caveCount->getUInt();
    }

    void PlanetCaveComponent::setSeed(unsigned int seed)
    {
        this->seed->setValue(seed);
        this->generationRequested = true;
    }

    unsigned int PlanetCaveComponent::getSeed(void) const
    {
        return this->seed->getUInt();
    }

    void PlanetCaveComponent::setTunnelWidth(Ogre::Real width)
    {
        this->tunnelWidth->setValue(Ogre::Math::Clamp(width, 2.0f, 30.0f));
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getTunnelWidth(void) const
    {
        return this->tunnelWidth->getReal();
    }

    void PlanetCaveComponent::setTunnelHeight(Ogre::Real height)
    {
        this->tunnelHeight->setValue(Ogre::Math::Clamp(height, 2.0f, 30.0f));
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getTunnelHeight(void) const
    {
        return this->tunnelHeight->getReal();
    }

    void PlanetCaveComponent::setTunnelLength(Ogre::Real length)
    {
        this->tunnelLength->setValue(Ogre::Math::Clamp(length, 10.0f, 1000.0f));
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getTunnelLength(void) const
    {
        return this->tunnelLength->getReal();
    }

    void PlanetCaveComponent::setTunnelSlope(Ogre::Real degrees)
    {
        this->tunnelSlope->setValue(Ogre::Math::Clamp(degrees, 0.0f, 30.0f));
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getTunnelSlope(void) const
    {
        return this->tunnelSlope->getReal();
    }

    void PlanetCaveComponent::setTunnelWinding(Ogre::Real winding)
    {
        this->tunnelWinding->setValue(Ogre::Math::Clamp(winding, 0.0f, 1.0f));
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getTunnelWinding(void) const
    {
        return this->tunnelWinding->getReal();
    }

    void PlanetCaveComponent::setCaveDepth(Ogre::Real depth)
    {
        this->caveDepth->setValue(Ogre::Math::Clamp(depth, 0.0f, 500.0f));
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getCaveDepth(void) const
    {
        return this->caveDepth->getReal();
    }

    void PlanetCaveComponent::setHallRadius(Ogre::Real radius)
    {
        this->hallRadius->setValue(Ogre::Math::Clamp(radius, 2.0f, 100.0f));
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getHallRadius(void) const
    {
        return this->hallRadius->getReal();
    }

    void PlanetCaveComponent::setHallHeight(Ogre::Real height)
    {
        this->hallHeight->setValue(Ogre::Math::Clamp(height, 2.0f, 100.0f));
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getHallHeight(void) const
    {
        return this->hallHeight->getReal();
    }

    void PlanetCaveComponent::setWallRoughness(Ogre::Real roughness)
    {
        this->wallRoughness->setValue(Ogre::Math::Clamp(roughness, 0.0f, 5.0f));
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getWallRoughness(void) const
    {
        return this->wallRoughness->getReal();
    }

    void PlanetCaveComponent::setEntranceMinSlope(Ogre::Real degrees)
    {
        this->entranceMinSlope->setValue(Ogre::Math::Clamp(degrees, 0.0f, 70.0f));
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getEntranceMinSlope(void) const
    {
        return this->entranceMinSlope->getReal();
    }

    void PlanetCaveComponent::setPreferCanyonWalls(bool preferCanyonWalls)
    {
        this->preferCanyonWalls->setValue(preferCanyonWalls);
        this->generationRequested = true;
    }

    bool PlanetCaveComponent::getPreferCanyonWalls(void) const
    {
        return this->preferCanyonWalls->getBool();
    }

    void PlanetCaveComponent::setDatablockName(const Ogre::String& datablockName)
    {
        this->datablock->setValue(datablockName);
        this->generationRequested = true;
    }

    Ogre::String PlanetCaveComponent::getDatablockName(void) const
    {
        return this->datablock->getString();
    }

    void PlanetCaveComponent::setTextureScale(Ogre::Real scale)
    {
        this->textureScale->setValue(Ogre::Math::Clamp(scale, 0.25f, 100.0f));
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getTextureScale(void) const
    {
        return this->textureScale->getReal();
    }

    void PlanetCaveComponent::setViewDistance(Ogre::Real viewDistance)
    {
        this->viewDistance->setValue(std::max(0.0f, viewDistance));
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getViewDistance(void) const
    {
        return this->viewDistance->getReal();
    }

    Ogre::Real PlanetCaveComponent::getCaveDarkness(void) const
    {
        return this->currentDarkness;
    }

    void PlanetCaveComponent::setCaveDarkness(Ogre::Real caveDarkness)
    {
        this->caveDarkness->setValue(Ogre::Math::Clamp(caveDarkness, 0.0f, 1.0f));
    }

    Ogre::Real PlanetCaveComponent::getCaveDarknessStrength(void) const
    {
        return this->caveDarkness->getReal();
    }

    void PlanetCaveComponent::setDarknessDepth(Ogre::Real darknessDepth)
    {
        this->darknessDepth->setValue(Ogre::Math::Clamp(darknessDepth, 1.0f, 200.0f));
    }

    Ogre::Real PlanetCaveComponent::getDarknessDepth(void) const
    {
        return this->darknessDepth->getReal();
    }

    void PlanetCaveComponent::setTorchSpacing(Ogre::Real torchSpacing)
    {
        this->torchSpacing->setValue(Ogre::Math::Clamp(torchSpacing, 0.0f, 200.0f));
        // The torches are placed when a cave is built
        this->generationRequested = true;
    }

    Ogre::Real PlanetCaveComponent::getTorchSpacing(void) const
    {
        return this->torchSpacing->getReal();
    }

    void PlanetCaveComponent::setTorchColor(const Ogre::Vector3& torchColor)
    {
        this->torchColor->setValue(torchColor);
    }

    Ogre::Vector3 PlanetCaveComponent::getTorchColor(void) const
    {
        return this->torchColor->getVector3();
    }

    void PlanetCaveComponent::setTorchPower(Ogre::Real torchPower)
    {
        this->torchPower->setValue(Ogre::Math::Clamp(torchPower, 0.0f, 100.0f));
    }

    Ogre::Real PlanetCaveComponent::getTorchPower(void) const
    {
        return this->torchPower->getReal();
    }

    void PlanetCaveComponent::setTorchRange(Ogre::Real torchRange)
    {
        this->torchRange->setValue(Ogre::Math::Clamp(torchRange, 1.0f, 100.0f));
    }

    Ogre::Real PlanetCaveComponent::getTorchRange(void) const
    {
        return this->torchRange->getReal();
    }

    void PlanetCaveComponent::setMaxTorchLights(unsigned int maxTorchLights)
    {
        this->maxTorchLights->setValue(std::min(maxTorchLights, 16u));
    }

    unsigned int PlanetCaveComponent::getMaxTorchLights(void) const
    {
        return this->maxTorchLights->getUInt();
    }

    void PlanetCaveComponent::setCastShadows(bool castShadows)
    {
        this->castShadows->setValue(castShadows);
        this->generationRequested = true;
    }

    bool PlanetCaveComponent::getCastShadows(void) const
    {
        return this->castShadows->getBool();
    }

    // =========================================================================
    //  Lua
    // =========================================================================

    PlanetCaveComponent* getPlanetCaveComponent(GameObject* gameObject)
    {
        return NOWA::makeStrongPtr(gameObject->getComponent<PlanetCaveComponent>()).get();
    }

    PlanetCaveComponent* getPlanetCaveComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return NOWA::makeStrongPtr(gameObject->getComponentFromName<PlanetCaveComponent>(name)).get();
    }

    void PlanetCaveComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<PlanetCaveComponent, GameObjectComponent>("PlanetCaveComponent")
                .def("setActivated", &PlanetCaveComponent::setActivated)
                .def("isActivated", &PlanetCaveComponent::isActivated)
                .def("setCaveCount", &PlanetCaveComponent::setCaveCount)
                .def("getCaveCount", &PlanetCaveComponent::getCaveCount)
                .def("setSeed", &PlanetCaveComponent::setSeed)
                .def("getSeed", &PlanetCaveComponent::getSeed)
                .def("regenerate", &PlanetCaveComponent::regenerate)
                .def("getGeneratedCaveCount", &PlanetCaveComponent::getGeneratedCaveCount)
                .def("getEntrancePosition", &PlanetCaveComponent::getEntrancePosition)
                .def("getHallPosition", &PlanetCaveComponent::getHallPosition)
                .def("isInsideCave", &PlanetCaveComponent::isInsideCave)
                .def("getCaveDarkness", &PlanetCaveComponent::getCaveDarkness)];

        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "class inherits GameObjectComponent", getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "void setActivated(bool activated)", "Generates the caves (while simulating), or destroys all of them.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "bool isActivated()", "Gets whether the caves are generated.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "void setCaveCount(number count)", "Sets the number of caves and generates them again.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "number getCaveCount()", "Gets the wanted number of caves.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "void setSeed(number seed)", "Sets the seed of the caves and generates them again.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "number getSeed()", "Gets the seed of the caves.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "void regenerate()", "Destroys all caves, they are generated again.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "number getGeneratedCaveCount()", "Gets the number of caves that exist right now (fewer than wanted if no fitting place was found).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "Vector3 getEntrancePosition(number index)", "Gets the world position of the entrance floor of a cave (0 0 0 if the index does not exist).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "Vector3 getHallPosition(number index)", "Gets the world position of the floor in the middle of the hall of a cave (0 0 0 if the index does not exist).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "number getCaveDarkness()",
            "Gets how dark it is around the camera right now: 0 outside, up to 'Cave Darkness' deep in a cave (e.g. for music, sounds or the player's lamp).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetCaveComponent", "bool isInsideCave(Vector3 worldPosition)", "Gets whether the world position lies inside one of the caves (e.g. for darkness, music or sounds).");

        gameObjectClass.def("getPlanetCaveComponent", (PlanetCaveComponent * (*)(GameObject*)) & getPlanetCaveComponent);
        gameObjectClass.def("getPlanetCaveComponentFromName", &getPlanetCaveComponentFromName);
        gameObjectControllerClass.def("castPlanetCaveComponent", &GameObjectController::cast<PlanetCaveComponent>);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PlanetCaveComponent getPlanetCaveComponent()", "Gets the PlanetCaveComponent from this game object.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PlanetCaveComponent getPlanetCaveComponentFromName(String name)", "Gets the PlanetCaveComponent by its name.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "PlanetCaveComponent castPlanetCaveComponent(PlanetCaveComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool PlanetCaveComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Only on a planet, once
        auto planetTerraCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PlanetTerraComponent>());
        auto planetCaveCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PlanetCaveComponent>());
        return nullptr != planetTerraCompPtr && nullptr == planetCaveCompPtr;
    }

} // namespace NOWA
