#include "NOWAPrecompiled.h"
#include "UniversumComponent.h"

#include "../../AreaOfInterestComponent/code/AreaOfInterestComponent.h"
#include "../../AtmosphereComponent/code/AtmosphereComponent.h"
#include "../../PlanetOceanComponent/code/PlanetOceanComponent.h"
#include "../../PlanetSunComponent/code/PlanetSunComponent.h"
#include "../../PlanetSurfaceComponent/code/PlanetSurfaceComponent.h"
#include "../../PlanetTerraComponent/code/PlanetTerraComponent.h"
#include "../../ProceduralPlanetComponent/code/ProceduralPlanetComponent.h"
#include "Compositor/OgreCompositorShadowNodeDef.h"
#include "gameobject/CameraBehaviorComponents.h"
#include "gameobject/CameraComponent.h"
#include "gameobject/DatablockPbsComponent.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/InputDeviceComponent.h"
#include "gameobject/LightDirectionalComponent.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "gameobject/PhysicsActiveKinematicComponent.h"
#include "gameobject/PhysicsArtifactComponent.h"
#include "gameobject/PhysicsComponent.h"
#include "gameobject/WorkspaceComponents.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/EventManager.h"
#include "main/InputDeviceCore.h"
#include "modules/LuaScriptApi.h"
#include "modules/WorkspaceModule.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"
#include "OgreCamera.h"
#include "OgreMaterialManager.h"
#include "OgrePass.h"
#include "OgreTechnique.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <random>
#include <tuple>

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    UniversumComponent::PlanetOrbitObserver::PlanetOrbitObserver(UniversumComponent* owner, unsigned long planetId) : owner(owner), planetId(planetId)
    {
    }

    void UniversumComponent::PlanetOrbitObserver::onEnter(GameObject* gameObject)
    {
        if (gameObject->getId() != this->owner->getPlayerGameObjectId())
        {
            return;
        }

        this->owner->activeTriggerOverlaps.insert(this->planetId);

        if (false == this->owner->getAutoPauseOrbit())
        {
            this->owner->callPlanetEnteredFunction(this->planetId, gameObject->getId());
            return;
        }

        // Back into the body that was just left: its orbit is still paused (hysteresis), nothing to do
        if (this->owner->pendingResumeBodyId == this->planetId)
        {
            this->owner->pendingResumeBodyId = 0ul;
            return;
        }
        // Another body: the one that was left is resumed below like before (it is the currently paused one)
        this->owner->pendingResumeBodyId = 0ul;

        // Never interrupt an active landing/takeoff sequence.
        // The ship is mid-transition and AOI overlaps are transient.
        LandingState currentState = this->owner->getLandingState();
        if (currentState == LandingState::LANDING || currentState == LandingState::LANDED || currentState == LandingState::TAKING_OFF)
        {
            return;
        }

        // If already paused on a DIFFERENT body, resume it first
        unsigned long currentlyPaused = this->owner->getCurrentlyPausedBodyId();
        if (currentlyPaused != 0ul && currentlyPaused != this->planetId)
        {
            this->owner->resumePlanetOrbit(currentlyPaused, gameObject->getId());
        }

        this->owner->pausePlanetOrbit(this->planetId, gameObject->getId());
    }

    void UniversumComponent::PlanetOrbitObserver::onLeave(GameObject* gameObject)
    {
        if (gameObject->getId() != this->owner->getPlayerGameObjectId())
        {
            return;
        }

        this->owner->activeTriggerOverlaps.erase(this->planetId);

        if (false == this->owner->getAutoPauseOrbit())
        {
            this->owner->callPlanetLeftFunction(this->planetId, gameObject->getId());
            return;
        }

        // Never interrupt an active landing/takeoff sequence.
        // When taking off from moon, the ship leaves the moon AOI — but we must
        // NOT resume/reset the landing state machine. The TAKING_OFF state itself
        // transitions to APPROACHING when clearance altitude is reached.
        LandingState currentState = this->owner->getLandingState();
        if (currentState == LandingState::LANDING || currentState == LandingState::LANDED || currentState == LandingState::TAKING_OFF)
        {
            return;
        }

        // Hysteresis: the orbit is not resumed right at the edge of the area. Resumed at once, the planet moved on along its orbit, came into
        // the slow ship again (no boost near a planet), the orbit paused, the ship left again, ... the "Land" dialog came and went and the
        // ship could not get away. Now the orbit stays paused until the ship is clearly outside (updatePendingOrbitResume).
        if (0ul != this->owner->pendingResumeBodyId && this->owner->pendingResumeBodyId != this->planetId)
        {
            const unsigned long previousBodyId = this->owner->pendingResumeBodyId;
            this->owner->pendingResumeBodyId = 0ul;
            this->owner->finishOrbitResume(previousBodyId, gameObject->getId());
        }

        GameObjectPtr bodyGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->planetId);
        if (nullptr != bodyGo)
        {
            this->owner->pendingResumeBodyId = this->planetId;
            this->owner->pendingResumeDistance = (gameObject->getPosition() - bodyGo->getPosition()).length() * 1.15f;
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                "[UniversumComponent] Left area of body id=" + Ogre::StringConverter::toString(this->planetId) + ", orbit resumes at distance " + Ogre::StringConverter::toString(this->owner->pendingResumeDistance));
            return;
        }

        this->owner->finishOrbitResume(this->planetId, gameObject->getId());
    }

    void UniversumComponent::finishOrbitResume(unsigned long bodyId, unsigned long gameObjectId)
    {
        this->resumePlanetOrbit(bodyId, gameObjectId);

        // Only re-pause another body if we are fully in NONE state —
        // never auto-pause during any active state transition.
        if (this->getLandingState() == LandingState::NONE)
        {
            unsigned long fallbackId = this->getInnermostOverlapId();
            if (fallbackId != 0ul)
            {
                this->pausePlanetOrbit(fallbackId, gameObjectId);
            }
        }
    }

    void UniversumComponent::updatePendingOrbitResume(void)
    {
        if (0ul == this->pendingResumeBodyId)
        {
            return;
        }

        // A landing or takeoff has the say (and the leave/enter rules skip those states as well)
        if (LandingState::LANDING == this->landingState || LandingState::LANDED == this->landingState || LandingState::TAKING_OFF == this->landingState)
        {
            this->pendingResumeBodyId = 0ul;
            return;
        }

        const unsigned long bodyId = this->pendingResumeBodyId;
        const unsigned long playerId = this->playerGameObjectId->getULong();
        GameObjectPtr playerGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(playerId);
        GameObjectPtr bodyGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(bodyId);
        if (nullptr != playerGo && nullptr != bodyGo && (playerGo->getPosition() - bodyGo->getPosition()).length() < this->pendingResumeDistance)
        {
            return;
        }

        this->pendingResumeBodyId = 0ul;
        this->finishOrbitResume(bodyId, playerId);
    }

    // =========================================================================
    //  Constructor / Destructor
    // =========================================================================

    UniversumComponent::UniversumComponent() :
        GameObjectComponent(),
        name("UniversumComponent"),
        randomSeed(new Variant(UniversumComponent::AttrRandomSeed(), static_cast<unsigned int>(12345u), this->attributes)),
        solarSystemCount(new Variant(UniversumComponent::AttrSolarSystemCount(), static_cast<unsigned int>(1u), this->attributes)),
        solarSystemDistanceMin(new Variant(UniversumComponent::AttrSolarSystemDistanceMin(), 1000.0f, this->attributes)),
        solarSystemDistanceMax(new Variant(UniversumComponent::AttrSolarSystemDistanceMax(), 2000.0f, this->attributes)),
        planetsPerSystemMin(new Variant(UniversumComponent::AttrPlanetsPerSystemMin(), static_cast<unsigned int>(2u), this->attributes)),
        planetsPerSystemMax(new Variant(UniversumComponent::AttrPlanetsPerSystemMax(), static_cast<unsigned int>(6u), this->attributes)),
        useMoons(new Variant(UniversumComponent::AttrUseMoons(), true, this->attributes)),
        moonsPerPlanetMin(new Variant(UniversumComponent::AttrMoonsPerPlanetMin(), static_cast<unsigned int>(0u), this->attributes)),
        moonsPerPlanetMax(new Variant(UniversumComponent::AttrMoonsPerPlanetMax(), static_cast<unsigned int>(3u), this->attributes)),
        useMotion(new Variant(UniversumComponent::AttrUseMotion(), true, this->attributes)),
        useOcean(new Variant(UniversumComponent::AttrUseOcean(), true, this->attributes)),
        oceanProbability(new Variant(UniversumComponent::AttrOceanProbability(), 0.4f, this->attributes)),
        sunRadius(new Variant(UniversumComponent::AttrSunRadius(), 50.0f, this->attributes)),
        planetRadiusMin(new Variant(UniversumComponent::AttrPlanetRadiusMin(), 8.0f, this->attributes)),
        planetRadiusMax(new Variant(UniversumComponent::AttrPlanetRadiusMax(), 30.0f, this->attributes)),
        moonRadius(new Variant(UniversumComponent::AttrMoonRadius(), 5.0f, this->attributes)),
        orbitalDistanceMin(new Variant(UniversumComponent::AttrOrbitalDistanceMin(), 320.0f, this->attributes)),
        orbitalDistanceMax(new Variant(UniversumComponent::AttrOrbitalDistanceMax(), 800.0f, this->attributes)),
        moonOrbitalDistanceMin(new Variant(UniversumComponent::AttrMoonOrbitalDistanceMin(), 160.0f, this->attributes)),
        moonOrbitalDistanceMax(new Variant(UniversumComponent::AttrMoonOrbitalDistanceMax(), 320.0f, this->attributes)),
        orbitalSpeedMin(new Variant(UniversumComponent::AttrOrbitalSpeedMin(), 0.001f, this->attributes)),
        orbitalSpeedMax(new Variant(UniversumComponent::AttrOrbitalSpeedMax(), 0.0075f, this->attributes)),
        axialSpeedMin(new Variant(UniversumComponent::AttrAxialSpeedMin(), 0.0005f, this->attributes)),
        axialSpeedMax(new Variant(UniversumComponent::AttrAxialSpeedMax(), 0.0025f, this->attributes)),
        playerGameObjectId(new Variant(UniversumComponent::AttrPlayerGameObjectId(), static_cast<unsigned long>(0ul), this->attributes)),
        cameraGameObjectId(new Variant(UniversumComponent::AttrCameraGameObjectId(), static_cast<unsigned long>(GameObjectController::MAIN_CAMERA_ID), this->attributes)),
        sunLightGameObjectId(new Variant(UniversumComponent::AttrSunLightGameObjectId(), static_cast<unsigned long>(GameObjectController::MAIN_LIGHT_ID), this->attributes)),
        farClipSpace(new Variant(UniversumComponent::AttrFarClipSpace(), 1000000.0f, this->attributes)),
        farClipSurface(new Variant(UniversumComponent::AttrFarClipSurface(), 5000.0f, this->attributes)),
        farClipTransitionSpeed(new Variant(UniversumComponent::AttrFarClipTransitionSpeed(), 0.5f, this->attributes)),
        scale(new Variant(UniversumComponent::AttrScale(), 2.0f, this->attributes)),
        autoPauseOrbit(new Variant(UniversumComponent::AttrAutoPauseOrbit(), true, this->attributes)),
        landingCategories(new Variant(UniversumComponent::AttrLandingCategories(), Ogre::String("ALL"), this->attributes)),
        inverseFreeFlight(new Variant(UniversumComponent::AttrInverseFreeFlight(), false, this->attributes)),
        generate(new Variant(UniversumComponent::AttrGenerate(), Ogre::String("Generate"), this->attributes)),
        elapsedTime(0.0f),
        currentFarClip(1000000.0f),
        postInitDone(false),
        cachedSunLight(nullptr),
        currentLightColor(1.0f, 0.95f, 0.80f),
        currentLightPower(3.14159f),
        playerOnSurface(false),
        firstLightFrame(true),
        loadedFromFile(false),
        cachedAtmosphereComponent(nullptr),
        landingState(LandingState::NONE),
        landingBodyCentre(Ogre::Vector3::ZERO),
        landingBodyRadius(0.0f),
        landingCategoriesId(NOWA::GameObjectController::ALL_CATEGORIES_ID),
        landedOnBodyId(0ul),
        landingAltitudeThreshold(60.0f),
        takeoffClearanceAltitude(90.0f),
        takeoffSpeed(45.0f),
        landingInputLocked(false),
        landingFired(false),
        landingDebugTimer(0.0f),
        fakeLightElapsed(0.0f),
        fakeLightAxialSpeed(0.0f),
        shadowSunDirection(Ogre::Vector3::ZERO),
        landingSpinAxis(Ogre::Vector3::UNIT_Y),
        shadowsConfiguredForSurface(false),
        landingContactActive(false),
        landingContactTimer(0.0f),
        currentAmbientUpper(0.03f, 0.03f, 0.04f),
        currentAmbientLower(0.03f, 0.03f, 0.04f),
        landingRayQuery(nullptr),
        resolvedLandingTargetValid(false),
        currentLandingPlanetGradient(90.0f),
        surfaceBlend(0.0f)
    {
        this->generate->setDescription("Runs the full generation pipeline and applies the result to the "
                                       "sibling PlanetTerraComponent. The planet must already exist.");
        this->generate->addUserData(GameObject::AttrActionExec());
        this->generate->addUserData(GameObject::AttrActionNeedRefresh());
        this->generate->addUserData(GameObject::AttrActionExecId(), UniversumComponent::ActionGenerate());

        this->randomSeed->setDescription("Seed for reproducible universe generation. Change to explore different configurations.");
        this->solarSystemCount->setDescription("Number of solar systems to generate.");
        this->solarSystemDistanceMin->setDescription("Minimum world-unit distance between solar system centres.");
        this->solarSystemDistanceMax->setDescription("Maximum world-unit distance between solar system centres.");
        this->planetsPerSystemMin->setDescription("Minimum number of planets per solar system.");
        this->planetsPerSystemMax->setDescription("Maximum number of planets per solar system.");
        this->useMoons->setDescription("Whether planets can have moons.");
        this->moonsPerPlanetMin->setDescription("Minimum moons per planet (when Use Moons is checked).");
        this->moonsPerPlanetMax->setDescription("Maximum moons per planet.");
        this->useMotion->setDescription("Enable orbital motion. Planets and moons orbit their parents. "
                                        "PhysicsArtifactComponent is used for collision; setDynamic(true/false) "
                                        "switches between moving and static modes.");
        this->useOcean->setDescription("Allow planets to receive a PlanetOceanComponent based on Ocean Probability.");
        this->oceanProbability->setDescription("Probability [0,1] that a planet gets an ocean.");
        this->sunRadius->setDescription("Radius of the sun sphere in world units.");
        this->planetRadiusMin->setDescription("Minimum planet radius in world units.");
        this->planetRadiusMax->setDescription("Maximum planet radius in world units.");
        this->moonRadius->setDescription("Fixed moon radius in world units.");
        this->orbitalDistanceMin->setDescription("Minimum orbital radius of planets from their sun.");
        this->orbitalDistanceMax->setDescription("Maximum orbital radius of planets from their sun.");
        this->moonOrbitalDistanceMin->setDescription("Minimum orbital radius of moons from their planet.");
        this->moonOrbitalDistanceMax->setDescription("Maximum orbital radius of moons from their planet.");
        this->orbitalSpeedMin->setDescription("Minimum orbital angular speed in radians per second.");
        this->orbitalSpeedMax->setDescription("Maximum orbital angular speed in radians per second.");
        this->axialSpeedMin->setDescription("Minimum axial (self-rotation) angular speed in radians per second.");
        this->axialSpeedMax->setDescription("Maximum axial angular speed in radians per second.");
        this->playerGameObjectId->setDescription("Optional: Id of the player GameObject. Used for camera far-clip adaptation.");
        this->cameraGameObjectId->setDescription("Optional: Id of the camera GameObject whose far-clip distance is adapted.");
        this->sunLightGameObjectId->setDescription("Id of the scene directional light GameObject to steer as the sun light. "
                                                   "Defaults to MAIN_LIGHT_ID (the mandatory SunLight every scene has). "
                                                   "Only the nearest solar system to the camera drives this light at any time.");
        this->farClipSpace->setDescription("Camera far clip distance when the player is in open space.");
        this->farClipSurface->setDescription("Camera far clip distance when the player is on or near a planet surface.");
        this->farClipTransitionSpeed->setDescription("Lerp speed for far clip transitions between space and surface values.");
        this->scale->setDescription("Universe size scale. 1 = smallest units are ~10m. Each step multiplies all radii and distances by 10. "
                                    "scale=1: sun~25m, planets 8-30m. scale=2: sun~250m, planets 80-300m.");
        this->autoPauseOrbit->setDescription("When enabled, orbital motion of a planet or moon is automatically paused when "
                                             "any game object enters its AreaOfInterest zone, and resumed when it leaves. "
                                             "This freezes the surface geometry so buildings and props with TreeCollision "
                                             "remain physically valid while the player is on the surface. "
                                             "Day/night is faked via directional light rotation during the pause.");
        this->landingCategories->setDescription("Which GameObject categories count as a valid landing surface. Default \"ALL\" allows "
                                                "landing anywhere the terrain gradient permits. Combine categories with '+', e.g. "
                                                "\"Platform+Terrain\", to restrict landing to specific surfaces such as landing pads. "
                                                "If no object of an allowed category is found directly below the ship, landing is denied.");
        this->inverseFreeFlight->setDescription("When enabled, the ship body stays where it is during free flight in space and the whole universe "
                                                "(planets, moons, suns, sky) is moved and rotated around it instead. Needed to walk inside the flying ship. "
                                                "Switches off automatically while approaching, landing, on the surface and while any planet or moon orbit is paused. "
                                                "The ship script must check isFreeFlightActive() and then call setShipMotion() instead of moving its body.");
    }

    UniversumComponent::~UniversumComponent()
    {
    }

    // =========================================================================
    //  Ogre::Plugin
    // =========================================================================

    void UniversumComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<UniversumComponent>(UniversumComponent::getStaticClassId(), UniversumComponent::getStaticClassName());
    }

    void UniversumComponent::initialise()
    {
    }

    void UniversumComponent::shutdown()
    {
    }

    void UniversumComponent::uninstall()
    {
    }

    void UniversumComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    const Ogre::String& UniversumComponent::getName() const
    {
        return this->name;
    }

    // =========================================================================
    //  GameObjectComponent lifecycle
    // =========================================================================

    bool UniversumComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = GameObjectComponent::init(propertyElement);

        // Prevents duplicates when readXML fires multiple times in one reload cycle.
        this->solarSystems.clear();
        this->ownedGameObjectIds.clear();

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrRandomSeed())
        {
            this->randomSeed->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSolarSystemCount())
        {
            this->solarSystemCount->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSolarSystemDistanceMin())
        {
            this->solarSystemDistanceMin->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSolarSystemDistanceMax())
        {
            this->solarSystemDistanceMax->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrPlanetsPerSystemMin())
        {
            this->planetsPerSystemMin->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrPlanetsPerSystemMax())
        {
            this->planetsPerSystemMax->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrUseMoons())
        {
            this->useMoons->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrMoonsPerPlanetMin())
        {
            this->moonsPerPlanetMin->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrMoonsPerPlanetMax())
        {
            this->moonsPerPlanetMax->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrUseMotion())
        {
            this->useMotion->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrUseOcean())
        {
            this->useOcean->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrOceanProbability())
        {
            this->oceanProbability->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSunRadius())
        {
            this->sunRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrPlanetRadiusMin())
        {
            this->planetRadiusMin->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrPlanetRadiusMax())
        {
            this->planetRadiusMax->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrMoonRadius())
        {
            this->moonRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrOrbitalDistanceMin())
        {
            this->orbitalDistanceMin->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrOrbitalDistanceMax())
        {
            this->orbitalDistanceMax->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrMoonOrbitalDistanceMin())
        {
            this->moonOrbitalDistanceMin->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrMoonOrbitalDistanceMax())
        {
            this->moonOrbitalDistanceMax->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrOrbitalSpeedMin())
        {
            this->orbitalSpeedMin->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrOrbitalSpeedMax())
        {
            this->orbitalSpeedMax->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrAxialSpeedMin())
        {
            this->axialSpeedMin->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrAxialSpeedMax())
        {
            this->axialSpeedMax->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrPlayerGameObjectId())
        {
            this->playerGameObjectId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCameraGameObjectId())
        {
            this->cameraGameObjectId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSunLightGameObjectId())
        {
            this->sunLightGameObjectId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrFarClipSpace())
        {
            this->farClipSpace->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrFarClipSurface())
        {
            this->farClipSurface->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrFarClipTransitionSpeed())
        {
            this->farClipTransitionSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrScale())
        {
            this->scale->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrAutoPauseOrbit())
        {
            this->autoPauseOrbit->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLandingCategories())
        {
            this->landingCategories->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrInverseFreeFlight())
        {
            this->inverseFreeFlight->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        // ---- Restore solar systems from saved scene -------------------------
        // If saved system count > 0, rebuild solarSystems so orbital motion and
        // observer attachment work on reload without requiring Generate.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Saved System Count")
        {
            const unsigned int savedSystemCount = XMLConverter::getAttribUnsignedInt(propertyElement, "data");
            propertyElement = propertyElement->next_sibling("property");

            for (unsigned int si = 0u; si < savedSystemCount; ++si)
            {
                const Ogre::String sp = "Sys" + Ogre::StringConverter::toString(si) + "_";
                SolarSystem system;
                system.sunLightColor = Ogre::Vector3(1.0f, 0.95f, 0.80f);
                system.sunLightPower = 3.14159f;

                auto readUL = [&](const Ogre::String& key, unsigned long& out)
                {
                    if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == key)
                    {
                        out = XMLConverter::getAttribUnsignedLong(propertyElement, "data");
                        propertyElement = propertyElement->next_sibling("property");
                    }
                };
                auto readUInt = [&](const Ogre::String& key, unsigned int& out)
                {
                    if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == key)
                    {
                        out = XMLConverter::getAttribUnsignedInt(propertyElement, "data");
                        propertyElement = propertyElement->next_sibling("property");
                    }
                };
                auto readReal = [&](const Ogre::String& key, float& out)
                {
                    if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == key)
                    {
                        out = XMLConverter::getAttribReal(propertyElement, "data");
                        propertyElement = propertyElement->next_sibling("property");
                    }
                };

                readUL(sp + "SunId", system.sunId);
                // Sun must be in ownedGameObjectIds so destroyUniverse() can delete it
                // on the next Generate click. Without this, the old sun is never
                // cleaned up and a second sun is created at the same position.
                if (0ul != system.sunId)
                {
                    this->ownedGameObjectIds.push_back(system.sunId);
                }
                // Restore per-system star color and intensity saved at generation time.
                Ogre::Vector3 lightColor(1.0f, 0.95f, 0.80f);
                float lightPower = 3.14159f;
                if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == sp + "LightColor")
                {
                    lightColor = XMLConverter::getAttribVector3(propertyElement, "data");
                    propertyElement = propertyElement->next_sibling("property");
                }
                if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == sp + "LightPower")
                {
                    lightPower = XMLConverter::getAttribReal(propertyElement, "data");
                    propertyElement = propertyElement->next_sibling("property");
                }
                system.sunLightColor = lightColor;
                system.sunLightPower = lightPower;

                unsigned int planetCount = 0u;
                readUInt(sp + "PlanetCount", planetCount);

                for (unsigned int pi = 0u; pi < planetCount; ++pi)
                {
                    const Ogre::String pp = sp + "P" + Ogre::StringConverter::toString(pi) + "_";
                    OrbitalBody planet;
                    planet.orbitalElapsed = 0.0f;
                    planet.axialElapsed = 0.0f;
                    planet.orbitalPaused = false;
                    planet.currentPosition = Ogre::Vector3::ZERO;

                    readUL(pp + "Id", planet.gameObjectId);
                    readReal(pp + "OrbR", planet.orbitalRadius);
                    readReal(pp + "OrbS", planet.orbitalSpeed);
                    readReal(pp + "OrbT", planet.orbitalTilt);
                    readReal(pp + "Phase", planet.phaseOffset);
                    readReal(pp + "AxS", planet.axialSpeed);
                    readReal(pp + "Grav", planet.gravityStrength);
                    // OrbEl/Paused absent in old saves -- defaults are safe (backward compatible).
                    readReal(pp + "OrbEl", planet.orbitalElapsed);
                    if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == pp + "Paused")
                    {
                        planet.orbitalPaused = XMLConverter::getAttribBool(propertyElement, "data", false);
                        propertyElement = propertyElement->next_sibling("property");
                    }
                    // currentPosition is set in connect() once all GameObjects are available.
                    // The sun GO does not exist yet at init() time so we cannot compute it here.

                    // Restore this body to the ownedGameObjectIds list.
                    this->ownedGameObjectIds.push_back(planet.gameObjectId);
                    system.planets.push_back(planet);
                }

                unsigned int moonCount = 0u;
                readUInt(sp + "MoonCount", moonCount);

                for (unsigned int mi = 0u; mi < moonCount; ++mi)
                {
                    const Ogre::String mp = sp + "M" + Ogre::StringConverter::toString(mi) + "_";
                    unsigned int parentIdx = 0u;
                    readUInt(mp + "Parent", parentIdx);

                    OrbitalBody moon;
                    moon.orbitalElapsed = 0.0f;
                    moon.axialElapsed = 0.0f;
                    moon.orbitalPaused = false;
                    moon.currentPosition = Ogre::Vector3::ZERO;

                    readUL(mp + "Id", moon.gameObjectId);
                    readReal(mp + "OrbR", moon.orbitalRadius);
                    readReal(mp + "OrbS", moon.orbitalSpeed);
                    readReal(mp + "OrbT", moon.orbitalTilt);
                    readReal(mp + "Phase", moon.phaseOffset);
                    readReal(mp + "AxS", moon.axialSpeed);
                    readReal(mp + "Grav", moon.gravityStrength);
                    readReal(mp + "OrbEl", moon.orbitalElapsed);
                    if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == mp + "Paused")
                    {
                        moon.orbitalPaused = XMLConverter::getAttribBool(propertyElement, "data", false);
                        propertyElement = propertyElement->next_sibling("property");
                    }
                    // currentPosition is set in connect() once all GameObjects are available.

                    this->ownedGameObjectIds.push_back(moon.gameObjectId);
                    system.moons.push_back(std::make_pair(static_cast<size_t>(parentIdx), moon));
                }

                this->solarSystems.push_back(system);
            }

            // Restore landing state so connect() can re-pause the correct planet
            // orbit if the player was already landed when the scene was saved.
            // Absent in old saves -- defaults (NONE / 0) are safe.
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LandingState")
            {
                unsigned int savedState = XMLConverter::getAttribUnsignedInt(propertyElement, "data", 0);
                this->landingState = static_cast<LandingState>(savedState);
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LandedBodyId")
            {
                this->landedOnBodyId = XMLConverter::getAttribUnsignedLong(propertyElement, "data", 0ul);
                propertyElement = propertyElement->next_sibling("property");
            }

            // Skip "Owned GO Ids" (already rebuilt above).
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Owned GO Ids")
            {
                propertyElement = propertyElement->next_sibling("property");
            }

            if (false == this->solarSystems.empty())
            {
                this->loadedFromFile = true;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Restored " + Ogre::StringConverter::toString(savedSystemCount) + " solar system(s) from scene XML.");
            }
        }

        return success;
    }

    bool UniversumComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Init component for game object: " + this->gameObjectPtr->getName());

        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &UniversumComponent::handleSceneParsed), EventDataSceneParsed::getStaticEventType());

        this->currentFarClip = this->farClipSpace->getReal();
        this->postInitDone = true;

        this->landingRayQuery = this->gameObjectPtr->getSceneManager()->createRayQuery(Ogre::Ray(), NOWA::GameObjectController::ALL_CATEGORIES_ID);
        this->landingRayQuery->setSortByDistance(true);
        this->landingRayQuery->setQueryMask(this->landingCategoriesId);

        // If the universe was loaded from a saved scene, planet GOs already exist in the
        // scene. Re-attach PlanetOrbitObserver to each planet's AreaOfInterestComponent
        // so auto-pause works without the user clicking Generate again.
        return true;
    }

    bool UniversumComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->elapsedTime = 0.0f;

        // Cache the scene directional light raw pointer.
        // Default is MAIN_LIGHT_ID -- the mandatory SunLight every scene has.
        // The user can point sunLightGameObjectId at a different light if needed.
        this->cachedSunLight = nullptr;
        GameObjectPtr lightGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->sunLightGameObjectId->getULong());
        if (nullptr != lightGo)
        {
            auto lightComp = NOWA::makeStrongPtr(lightGo->getComponent<LightDirectionalComponent>());
            if (nullptr != lightComp)
            {
                this->cachedSunLight = lightComp->getOgreLight();

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Cached scene directional light from '" + lightGo->getName() + "'.");
            }
        }

        if (nullptr == this->cachedSunLight)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                "[UniversumComponent] No directional light found for sunLightGameObjectId=" + Ogre::StringConverter::toString(this->sunLightGameObjectId->getULong()) + " -- sun lighting will not be updated.");
        }

        // Start in space mode -- disable PSSM shadows until player lands on a planet.
        // With farClipSpace=1,000,000 the PSSM splits are useless (split 0 covers ~8km).
        // Shadows are re-enabled with tight split distances when pausePlanetOrbit fires.
        if (nullptr != this->cachedSunLight && false == this->playerOnSurface)
        {
            Ogre::Light* light = this->cachedSunLight;
            NOWA::GraphicsModule::RenderCommand shadowCmd = [light]
            {
                light->setCastShadows(false);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(shadowCmd), "UniversumComponent::connect::disableShadows");
        }

        // Ensure all planet/moon GOs and their sub-component items (PlanetTerra, PlanetOcean,
        // PlanetSun) are consistently SCENE_STATIC at simulation start. On scene load,
        // sub-component items may default to SCENE_DYNAMIC while the SceneNode is already
        // SCENE_STATIC (saved state), causing "movableobject is static while node is not" crash.
        if (false == this->solarSystems.empty())
        {
            this->registerAndHideSurfaceObjects();
        }

        // If the universe was loaded from a saved scene, planet GOs already exist in the
        // scene. Re-attach PlanetOrbitObserver to each planet's AreaOfInterestComponent

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[UniversumComponent] Restored from scene -- re-attaching observers for " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->solarSystems.size())) + " solar system(s).");

        // Planets/moons were always SCENE_STATIC -- nothing to reset.
        // They were set to SCENE_DYNAMIC in connect() for orbital motion.
        for (SolarSystem& system : this->solarSystems)
        {
            this->setBodyCastShadows(system.sunId, false, "UniversumComponent::connect::sunNoCastShadows");

            // Remember the suns in universe space, so the inverse free flight can place them through the frame.
            // Suns are static GOs with a static PhysicsArtifactComponent body: they are switched to dynamic once the free flight starts.
            GameObjectPtr frameSunGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(system.sunId);
            system.hasSunUniversePosition = (nullptr != frameSunGo);
            system.sunMadeDynamic = false;
            system.hasSunStartPose = (nullptr != frameSunGo);
            if (nullptr != frameSunGo)
            {
                system.sunStartPosition = frameSunGo->getPosition();
                system.sunStartOrientation = frameSunGo->getOrientation();
                system.sunUniversePosition = this->worldToUniversePosition(frameSunGo->getPosition());
                system.sunUniverseOrientation = this->worldToUniverseOrientation(frameSunGo->getOrientation());
            }

            for (OrbitalBody& planet : system.planets)
            {
                GameObjectPtr planetGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(planet.gameObjectId);
                if (nullptr != planetGo)
                {
                    // Sync currentPosition from the actual saved scene node position
                    // so update() does not snap the planet to its phase-offset spawn
                    // position on the first frame.
                    planet.currentPosition = planetGo->getPosition();
                    planet.orbitalElapsed = 0.0f;
                    planet.startPosition = planetGo->getPosition();
                    planet.startOrientation = planetGo->getOrientation();
                    planet.hasStartPose = true;

                    if (false == planet.orbitalPaused)
                    {
                        this->setPlanetDynamic(planetGo, true);
                    }

                    auto aoiComp = NOWA::makeStrongPtr(planetGo->getComponent<AreaOfInterestComponent>());
                    if (nullptr != aoiComp)
                    {
                        PlanetOrbitObserver* obs = new PlanetOrbitObserver(this, planet.gameObjectId);
                        this->planetObservers.push_back(obs);
                        aoiComp->attachTriggerObserver(obs);
                    }
                }
            }
            for (auto& moonPair : system.moons)
            {
                OrbitalBody& moon = moonPair.second;
                GameObjectPtr moonGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(moon.gameObjectId);
                if (nullptr != moonGo)
                {
                    // Initialize currentPosition from the actual saved scene node position.
                    moon.currentPosition = moonGo->getPosition();
                    moon.startPosition = moonGo->getPosition();
                    moon.startOrientation = moonGo->getOrientation();
                    moon.hasStartPose = true;

                    if (false == moonPair.second.orbitalPaused)
                    {
                        this->setPlanetDynamic(moonGo, true);
                    }

                    auto aoiComp = NOWA::makeStrongPtr(moonGo->getComponent<AreaOfInterestComponent>());
                    if (nullptr != aoiComp)
                    {
                        PlanetOrbitObserver* obs = new PlanetOrbitObserver(this, moon.gameObjectId);
                        this->planetObservers.push_back(obs);
                        aoiComp->attachTriggerObserver(obs);
                    }
                }
            }
        }

#if 0
        // --- DEBUG: log Eri's full transform state right before the test-pause call ---
        {
            GameObjectPtr debugPlanetGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(2490287205);
            if (nullptr != debugPlanetGo)
            {
                Ogre::SceneNode* n = debugPlanetGo->getSceneNode();
                Ogre::Vector3 nodePos = n->_getDerivedPositionUpdated();
                Ogre::Quaternion nodeRot = n->_getDerivedOrientationUpdated();

                Ogre::Vector3 physPos = Ogre::Vector3::ZERO;
                Ogre::Quaternion physRot = Ogre::Quaternion::IDENTITY;
                auto debugPhysComp = NOWA::makeStrongPtr(debugPlanetGo->getComponent<PhysicsArtifactComponent>());
                if (nullptr != debugPhysComp)
                {
                    physPos = debugPhysComp->getPosition();
                    physRot = debugPhysComp->getOrientation();
                }

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[UniversumComponent][DEBUG connect] Eri BEFORE pausePlanetOrbit -- "
                                                                                    "nodePos=" +
                                                                                        Ogre::StringConverter::toString(nodePos) + " nodeRot=" + Ogre::StringConverter::toString(nodeRot) + " physPos=" + Ogre::StringConverter::toString(physPos) +
                                                                                        " physRot=" + Ogre::StringConverter::toString(physRot));
            }
        }

        // Test to pause a specific planet:
        unsigned long playerGoId = this->playerGameObjectId->getULong();
        this->pausePlanetOrbit(2490287205, playerGoId);
#endif

        // If the player was already landed on a planet when the scene was saved,
        // restore the paused orbit immediately. The spaceship starts inside the AOI
        // sphere on load so onEnter never fires -- trigger pausePlanetOrbit manually.
        if (this->landingState == LandingState::LANDED || this->landingState == LandingState::LANDING)
        {
            if (this->landedOnBodyId != 0ul)
            {
                unsigned long playerGoId = this->playerGameObjectId->getULong();
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[UniversumComponent] Restoring landing state: planet id=" + Ogre::StringConverter::toString(this->landedOnBodyId) + " playerGoId=" + Ogre::StringConverter::toString(playerGoId));
                this->pausePlanetOrbit(this->landedOnBodyId, playerGoId);
            }
        }

        // Fire camera speed event so DesignState sets the editor camera speed correctly,
        // matching what generateUniverse() would have posted.
        // Formula mirrors generateUniverse: max orbital dist * 0.1 / 10s.
        const float scaleFactor = std::pow(10.0f, this->scale->getReal());
        const float approxMaxDist = this->orbitalDistanceMax->getReal() * scaleFactor;
        const float suggestedSpeed = std::max(10.0f, approxMaxDist * 0.1f);
        boost::shared_ptr<EventDataFeedback> speedEvent(boost::make_shared<EventDataFeedback>(true, "[UNIVERSUM_CAMSPEED:" + Ogre::StringConverter::toString(suggestedSpeed) + "]"));
        AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(speedEvent);

        return true;
    }

    bool UniversumComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->reset();

        return true;
    }

    void UniversumComponent::updateBodyNameOnClick(Ogre::Real dt)
    {
        OIS::Mouse* mouse = nullptr != InputDeviceCore::getSingletonPtr() ? InputDeviceCore::getSingletonPtr()->getMouse() : nullptr;
        if (nullptr != mouse)
        {
            const OIS::MouseState& mouseState = mouse->getMouseState();
            const bool mouseDown = mouseState.buttonDown(OIS::MB_Left);

            // Only the moment of the press, and not when a GUI element (button, window) was clicked
            if (true == mouseDown && false == this->bodyNameMouseDown && nullptr == NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget())
            {
                GameObject* bodyGameObject = this->getCelestialBodyAtScreenPosition(mouseState.X.abs, mouseState.Y.abs);
                if (nullptr != bodyGameObject)
                {
                    const Ogre::String bodyName = bodyGameObject->getName();
                    const int mouseX = mouseState.X.abs;
                    const int mouseY = mouseState.Y.abs;

                    NOWA::GraphicsModule::RenderCommand renderCommand = [this, bodyName, mouseX, mouseY]()
                    {
                        if (nullptr == this->bodyNameWidget)
                        {
                            this->bodyNameWidget = MyGUI::Gui::getInstancePtr()->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(0, 0, 400, 32), MyGUI::Align::Default, "Overlapped");
                            this->bodyNameWidget->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                            this->bodyNameWidget->setFontHeight(22);
                            this->bodyNameWidget->setTextColour(MyGUI::Colour::White);
                            this->bodyNameWidget->setTextShadow(true);
                            this->bodyNameWidget->setNeedMouseFocus(false);
                        }
                        this->bodyNameWidget->setCaption(bodyName);
                        // Right of the mouse, kept inside the window
                        const MyGUI::IntSize viewSize = MyGUI::RenderManager::getInstance().getViewSize();
                        const int textWidth = std::min(400, this->bodyNameWidget->getTextSize().width + 8);
                        const int x = std::max(0, std::min(mouseX + 18, viewSize.width - textWidth));
                        const int y = std::max(0, std::min(mouseY - 16, viewSize.height - 32));
                        this->bodyNameWidget->setCoord(x, y, textWidth, 32);
                        this->bodyNameWidget->setVisible(true);
                    };
                    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "UniversumComponent::showBodyName");
                    this->bodyNameTimeLeft = 3.0f;
                }
            }
            this->bodyNameMouseDown = mouseDown;
        }

        if (this->bodyNameTimeLeft > 0.0f)
        {
            this->bodyNameTimeLeft -= dt;
            if (this->bodyNameTimeLeft <= 0.0f)
            {
                this->bodyNameTimeLeft = 0.0f;
                NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
                {
                    if (nullptr != this->bodyNameWidget)
                    {
                        this->bodyNameWidget->setVisible(false);
                    }
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "UniversumComponent::hideBodyName");
            }
        }
    }

    void UniversumComponent::destroyBodyNameWidget(void)
    {
        this->bodyNameTimeLeft = 0.0f;
        this->bodyNameMouseDown = false;
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (nullptr != this->bodyNameWidget)
            {
                MyGUI::Gui::getInstancePtr()->destroyWidget(this->bodyNameWidget);
                this->bodyNameWidget = nullptr;
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "UniversumComponent::destroyBodyNameWidget");
    }

    void UniversumComponent::reset(void)
    {
        this->cachedAtmosphereComponent = nullptr;

        this->destroyBodyNameWidget();

        Ogre::String closureId = this->gameObjectPtr->getName() + "::sunLight";
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(closureId);

        // Atmosphere off in the sky material, sun visible again
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->gameObjectPtr->getName() + "::atmosphere");
        if (true == this->atmosphereShaderActive)
        {
            this->applyAtmosphereShaderConstants(false, Ogre::Vector3::ZERO, Ogre::Vector4::ZERO, Ogre::Vector3::UNIT_Y, 0.0f, Ogre::Vector3::ZERO, Ogre::Vector3::ZERO, 0.0f, std::vector<ExtraAtmosphere>());
            this->atmosphereShaderActive = false;
        }
        this->atmospherePlanetId = 0ul;
        this->atmosphereExtraPlanetIds.clear();
        this->atmosphereSearchTimer = 0.0f;
        if (false == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            // Phase 3: haze compositor node off again (editor shows the scene without it)
            this->updatePlanetHazeNode(false);
        }
        this->hazeWorkspace = nullptr;
        this->hazeNodeEnabled = false;
        this->hazeNodeMsaa = false;

        // Phase 4: clouds back to the old world-Y layer (all planet shell constants zero)
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->gameObjectPtr->getName() + "::clouds");
        if (true == this->cloudShellActive)
        {
            this->applyCloudShellConstants(Ogre::Vector4::ZERO, Ogre::Quaternion::IDENTITY, Ogre::Vector4::ZERO, false);
            this->cloudShellActive = false;
        }
        this->lastCloudShellState.clear();
        if (false == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            this->restoreHiddenSun();
        }
        this->hiddenSunGameObjectId = 0ul;

        // Walkable ship parts back to their parent node and their pose from simulation start, before the surface objects are restored
        this->restoreShipParts(AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying());

        // During destruction just unregister without touching physics or visibility.
        // restoreAllSurfaceObjects calls setActivated(true) which hangs if Newton is gone.
        if (AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            this->unregisterSurfaceObjects();
        }
        else
        {
            this->restoreAllSurfaceObjects();
        }

        for (SolarSystem& system : this->solarSystems)
        {
            for (OrbitalBody& planet : system.planets)
            {
                GameObjectPtr planetGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(planet.gameObjectId);
                if (nullptr != planetGo)
                {
                    auto aoiComp = NOWA::makeStrongPtr(planetGo->getComponent<AreaOfInterestComponent>());
                    if (nullptr != aoiComp)
                    {
                        aoiComp->attachTriggerObserver(nullptr);
                    }
                }
            }
            for (auto& moonPair : system.moons)
            {
                GameObjectPtr moonGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(moonPair.second.gameObjectId);
                if (nullptr != moonGo)
                {
                    auto aoiComp = NOWA::makeStrongPtr(moonGo->getComponent<AreaOfInterestComponent>());
                    if (nullptr != aoiComp)
                    {
                        aoiComp->attachTriggerObserver(nullptr);
                    }
                }
            }
        }

        // Delete any observers from a previous connect() cycle before creating new ones.
        // disconnect() nullifies the AOI pointer but does not delete the objects.
        // Without this cleanup planetObservers grows by N on every play/stop cycle.
        for (PlanetOrbitObserver* obs : this->planetObservers)
        {
            delete obs;
        }
        this->planetObservers.clear();

        // Restore all surface objects to original world positions and make visible.
        this->restoreAllSurfaceObjects();

        {
            const unsigned long shipGOId = this->playerGameObjectId->getULong();
            if (0ul != shipGOId)
            {
                GameObjectPtr shipGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(shipGOId);
                if (nullptr != shipGo)
                {
                    auto actComp = NOWA::makeStrongPtr(shipGo->getComponent<PhysicsActiveComponent>());
                    if (nullptr != actComp)
                    {
                        actComp->removeCppContactCallback();
                    }
                }
            }
            this->landingContactActive = false;
            this->landingContactTimer = 0.0f;
        }

        // Restore shadow casting -- editor and next simulation start from a clean state.
        if (nullptr != this->cachedSunLight)
        {
            if (false == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
            {
                Ogre::Light* light = this->cachedSunLight;

                NOWA::GraphicsModule::RenderCommand shadowCmd = [light]
                {
                    light->setCastShadows(true);
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(shadowCmd), "UniversumComponent::disconnect::restoreShadows");
            }
        }

        this->playerOnSurface = false;
        this->firstLightFrame = true;
        if (true == this->landingInputLocked)
        {
            this->setPlayerInputLock(false);
            this->landingInputLocked = false;
        }
        this->landingState = LandingState::NONE;
        this->landedOnBodyId = 0ul;
        this->landingFired = false;
        this->landingDebugTimer = 0.0f;
        this->pendingResumeBodyId = 0ul;
        this->fakeLightAxialSpeed = 0.0f;
        this->fakeLightElapsed = 0.0f;
        this->shadowsConfiguredForSurface = false;
        this->landingContactActive = false;
        this->landingContactTimer = 0.0f;
        this->currentAmbientUpper = Ogre::Vector3(0.03f, 0.03f, 0.04f);
        this->currentAmbientLower = Ogre::Vector3(0.03f, 0.03f, 0.04f);
        this->elapsedTime = 0.0f;
        this->resolvedLandingTargetValid = false;
        this->landingFitValid = false;
        this->landingPassThrough = false;
        this->shipLandedPoseValid = false;
        this->currentLandingPlanetGradient = 90.0f;
        this->surfaceBlend = 0.0f;

        GameObjectPtr shipGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->playerGameObjectId->getULong());
        if (nullptr != shipGo)
        {
            auto kinComp = NOWA::makeStrongPtr(shipGo->getComponent<PhysicsActiveKinematicComponent>());
            if (nullptr != kinComp)
            {
                kinComp->setActivated(true);
            }
            // Dynamic bodies use force-based setters.
            auto actComp = NOWA::makeStrongPtr(shipGo->getComponent<PhysicsActiveComponent>());
            if (nullptr != actComp)
            {
                actComp->setActivated(true);
            }
        }

        // Planets, moons and suns back to where they stood at simulation start. The undo system does not do it for them, so the next start
        // registered the surface objects against the moved planet and resumed its orbit from there (Eri turned another way, surface objects misplaced).
        if (false == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            this->restoreBodyStartPoses();
        }

        // The undo system puts every node back to its saved (identity frame) position, so the universe frame starts over too
        this->universeFramePositionX = 0.0;
        this->universeFramePositionY = 0.0;
        this->universeFramePositionZ = 0.0;
        this->universeFrameOrientation = Ogre::Quaternion::IDENTITY;
        this->freeFlightActive = false;
        this->shipMotionVelocity = Ogre::Vector3::ZERO;
        this->shipMotionOmega = Ogre::Vector3::ZERO;
        for (SolarSystem& system : this->solarSystems)
        {
            system.hasSunUniversePosition = false;
            system.sunMadeDynamic = false;
        }
        if (false == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            this->applySkyRotation();
        }

        // When simulation stops, the undo system resets all planet/moon SceneNodes back
        // to their spawn positions (t=0 state). We must reset the per-body timers to match,
        // otherwise on the next play the first update() computes a huge position delta
        // and the bodies jump.
        for (SolarSystem& system : this->solarSystems)
        {
            for (OrbitalBody& planet : system.planets)
            {
                planet.orbitalElapsed = 0.0f;
                planet.axialElapsed = 0.0f;
                planet.orbitalPaused = false;

                // Recompute currentPosition at t=0 so the first update() delta is near zero.
                // This must match what generateSolarSystem computed at spawn.
                const float angle = planet.phaseOffset;
                planet.currentPosition = Ogre::Vector3(system.position.x + std::cos(angle) * planet.orbitalRadius, system.position.y, system.position.z + std::sin(angle) * planet.orbitalRadius);
            }

            for (auto& moonPair : system.moons)
            {
                OrbitalBody& moon = moonPair.second;
                moon.orbitalElapsed = 0.0f;
                moon.axialElapsed = 0.0f;
                moon.orbitalPaused = false;

                // Moon spawn position is relative to its parent planet's spawn position.
                const size_t parentIdx = moonPair.first;
                if (parentIdx < system.planets.size())
                {
                    const Ogre::Vector3& parentSpawnPos = system.planets[parentIdx].currentPosition;
                    const float angle = moon.phaseOffset;
                    moon.currentPosition = Ogre::Vector3(parentSpawnPos.x + std::cos(angle) * moon.orbitalRadius, parentSpawnPos.y, parentSpawnPos.z + std::sin(angle) * moon.orbitalRadius);
                }
            }
        }
    }

    void UniversumComponent::onRemoveComponent(void)
    {
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &UniversumComponent::handleSceneParsed), EventDataSceneParsed::getStaticEventType());

        this->destroyUniverse();
        GameObjectComponent::onRemoveComponent();
    }

    void UniversumComponent::applyShipMovement(GameObjectPtr shipGo, const Ogre::Vector3& velocity, const Ogre::Quaternion& targetOrient, float orientStrength)
    {
        // Kinematic bodies use direct velocity setters -- no force accumulation.
        auto kinComp = NOWA::makeStrongPtr(shipGo->getComponent<PhysicsActiveKinematicComponent>());
        if (nullptr != kinComp)
        {
            kinComp->setVelocity(velocity);
            if (orientStrength > 0.0f)
            {
                kinComp->setOmegaVelocityRotateTo(targetOrient, Ogre::Vector3::UNIT_SCALE, orientStrength);
            }
            return;
        }
        // Dynamic bodies use force-based setters.
        auto actComp = NOWA::makeStrongPtr(shipGo->getComponent<PhysicsActiveComponent>());
        if (nullptr != actComp)
        {
            actComp->applyRequiredForceForVelocity(velocity);
            if (orientStrength > 0.0f)
            {
                actComp->applyOmegaForceRotateTo(targetOrient, Ogre::Vector3::UNIT_SCALE, orientStrength);
            }
            return;
        }
        // No physics component: approximate by direct node manipulation.
        // This branch is a safety fallback and won't look smooth.
        if (velocity.squaredLength() > 0.0f)
        {
            shipGo->setAttributePosition(shipGo->getPosition() + velocity * 0.016f);
        }
        if (orientStrength > 0.0f)
        {
            Ogre::Quaternion cur = shipGo->getOrientation();
            Ogre::Quaternion blended = Ogre::Quaternion::Slerp(std::min(orientStrength * 0.016f, 1.0f), cur, targetOrient, true);
            shipGo->setAttributeOrientation(blended);
        }
    }

    void UniversumComponent::setPlayerInputLock(bool locked)
    {
        const unsigned long playerGOId = this->playerGameObjectId->getULong();
        if (0ul == playerGOId)
        {
            return;
        }
        GameObjectPtr shipGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(playerGOId);
        if (nullptr == shipGo)
        {
            return;
        }
        auto inputComp = NOWA::makeStrongPtr(shipGo->getComponent<InputDeviceComponent>());
        if (nullptr != inputComp)
        {
            inputComp->lockDevice(locked);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Input device " + Ogre::String(locked ? "locked" : "unlocked") + " for GO id=" + Ogre::StringConverter::toString(playerGOId));
        }
    }

    // =========================================================================
    // updateLandingStateMachine -- called each frame from update()
    //
    // APPROACHING -> LANDING  when distToSurface <= landingAltitudeThreshold
    // LANDING     -> LANDED   when ship is close and aligned to surface normal
    // LANDED      -> (holds)  waiting for requestTakeoff()
    // TAKING_OFF  -> APPROACHING when distToSurface > takeoffClearanceAltitude
    // =========================================================================
    void UniversumComponent::updateLandingStateMachine(Ogre::Real dt)
    {
        if (this->landingState == LandingState::NONE)
        {
            return;
        }

        const unsigned long playerGOId = this->playerGameObjectId->getULong();
        if (0ul == playerGOId)
        {
            return;
        }

        GameObjectPtr shipGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(playerGOId);
        if (nullptr == shipGo)
        {
            return;
        }

        Ogre::Vector3 shipPos = shipGo->getPosition();
        Ogre::Vector3 toCenter = shipPos - this->landingBodyCentre;
        float distFromCenter = toCenter.length();
        Ogre::Vector3 surfaceNormal = (distFromCenter > 1e-4f) ? toCenter / distFromCenter : Ogre::Vector3::UNIT_Y;
        float distToSurface = distFromCenter - this->landingBodyRadius;
        Ogre::Quaternion currentOrient = shipGo->getOrientation();
        Ogre::Quaternion targetOrient = MathHelper::getInstance()->computeLandingOrientation(currentOrient, surfaceNormal, shipGo->getDefaultDirection());

        if (this->landingState == LandingState::APPROACHING)
        {
            if (false == this->landingFired && distToSurface <= this->landingAltitudeThreshold)
            {
                this->landingFired = true;
                this->callLandingFunction(this->landedOnBodyId, playerGOId);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] reactOnLanding fired, distToSurface=" + Ogre::StringConverter::toString(distToSurface));
            }
            if (true == this->landingFired && distToSurface > this->landingAltitudeThreshold * 2.0f)
            {
                this->landingFired = false;
            }
            return;
        }

        if (this->landingState == LandingState::LANDING)
        {
            // Ship half-height projected onto the surface normal.
            const Ogre::Vector3 shipSize = shipGo->getSize();
            const Ogre::Vector3 halfExtents = shipSize * 0.5f;
            // const float shipHalfHeight = std::abs(halfExtents.x * surfaceNormal.x) + std::abs(halfExtents.y * surfaceNormal.y) + std::abs(halfExtents.z * surfaceNormal.z);
            const float shipHalfHeight = halfExtents.y;
            // Walkable ship: its origin stands at the given height above the ground (e.g. landing gear below the hull)
            const bool useShipLandingHeight = this->shipLandingHeight > 0.0f && playerGOId == this->shipFlightGameObjectId;
            const float settleHeight = true == useShipLandingHeight ? this->shipLandingHeight : shipHalfHeight + 0.5f;

            // Per-frame raycast from ship straight toward planet centre.
            // This gives the TRUE distance from ship physics centre to terrain surface,
            // ignoring nominal radius entirely.
            float actualDistToSurface = distToSurface; // fallback to nominal if raycast fails
            {
                GameObjectPtr bodyGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->landedOnBodyId);
                Ogre::Camera* camera = nullptr;
                GameObjectPtr cameraGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->cameraGameObjectId->getULong());
                if (nullptr != cameraGo)
                {
                    auto cameraCompPtr = NOWA::makeStrongPtr(cameraGo->getComponent<CameraComponent>());
                    if (nullptr != cameraCompPtr)
                    {
                        camera = cameraCompPtr->getCamera();
                    }
                }
                if (nullptr != bodyGo && nullptr != camera)
                {
                    // Shoot ray from ship toward planet centre (-surfaceNormal = inward).
                    this->landingRayQuery->setRay(Ogre::Ray(shipPos, -surfaceNormal));

                    std::vector<Ogre::MovableObject*> excludeObjects;
                    excludeObjects.emplace_back(shipGo->getMovableObject());
                    // The rooms and the hull of an attached walkable ship are no ground
                    this->appendShipPartMovables(excludeObjects);

                    Ogre::Vector3 hitPoint = Ogre::Vector3::ZERO;
                    Ogre::Vector3 hitNormal = surfaceNormal;
                    Ogre::MovableObject* hitObj = nullptr;
                    Ogre::Real hitDist = 0.0f;

                    bool hit = MathHelper::getInstance()->getRaycastFromPoint(this->landingRayQuery, camera, hitPoint, (size_t&)hitObj, hitDist, hitNormal, &excludeObjects);

                    if (hit && hitDist > 0.0f && hitDist < this->landingBodyRadius * 3.0f)
                    {
                        actualDistToSurface = hitDist;
                    }
                }
            }

            if (false == this->resolvedLandingTargetValid)
            {
                bool canLand = false;
                float surfaceHeight = this->landingBodyRadius;
                this->findFlatLandingSpot(shipPos, this->landingBodyCentre, this->landingBodyRadius, canLand, surfaceHeight);

                if (!canLand)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] LANDING aborted: terrain too steep");
                    this->callCannotLandFunction(this->landedOnBodyId, playerGOId);
                    this->landingState = LandingState::APPROACHING;
                    this->resolvedLandingTargetValid = false;
                    this->setPlayerInputLock(false);
                    this->landingInputLocked = false;
                    return;
                }

                // Settle point: actual terrain surface + ship half-height.
                this->resolvedLandingTarget = this->landingBodyCentre + surfaceNormal * (surfaceHeight + settleHeight);
                this->resolvedLandingTargetValid = true;
                this->landingFitValid = false;
                this->shipLandedPoseValid = false;

                // Walkable ship with landing gear footprint: the ray below the centre may hit a tree, a rock or the character and the ship would
                // stay hanging in the air; on a slope the wide ship upright along the radial direction touches the hill with its hull edge first.
                // So the landing pose comes from the terrain under the 4 feet: tilted onto that ground, lowered until the highest foot stands on it.
                if (true == useShipLandingHeight)
                {
                    Ogre::Vector3 fitPosition = Ogre::Vector3::ZERO;
                    Ogre::Quaternion fitOrientation = Ogre::Quaternion::IDENTITY;
                    if (true == this->computeShipGroundPose(shipPos, targetOrient, surfaceNormal, settleHeight, fitPosition, fitOrientation))
                    {
                        this->resolvedLandingTarget = fitPosition;
                        this->landingFitOrientation = fitOrientation;
                        this->landingFitValid = true;
                    }
                }

                // Start of the descent: nothing blocked yet
                this->landingStallPosition = shipPos;
                this->landingStallTimer = 0.0f;

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] LANDING resolvedTarget=" + Ogre::StringConverter::toString(this->resolvedLandingTarget) +
                                                                                       " surfaceHeight=" + Ogre::StringConverter::toString(surfaceHeight) + " shipHalfHeight=" + Ogre::StringConverter::toString(shipHalfHeight) +
                                                                                       " settleHeight=" + Ogre::StringConverter::toString(settleHeight) + " actualDistToSurface=" + Ogre::StringConverter::toString(actualDistToSurface) +
                                                                                       " groundFit=" + Ogre::StringConverter::toString(this->landingFitValid));
            }

            // Ground fitted landing: the ship turns onto the slope while it comes down (its flat hull bottom stays parallel to the ground)
            if (true == this->landingFitValid)
            {
                targetOrient = this->landingFitOrientation;
            }

            Ogre::Vector3 toTarget = this->resolvedLandingTarget - shipPos;
            float distToTarget = toTarget.length();

            // Last metres of a ground fitted landing: the flight body (one big box around the ship) goes through trees, rocks and small ground bumps
            // that the landing gear stands between. Else it gets stuck on them and the ship stays hanging in the air.
            if (true == this->landingFitValid && false == this->landingPassThrough && distToTarget <= std::max(20.0f, settleHeight * 2.0f))
            {
                auto passThroughPhysicsComp = NOWA::makeStrongPtr(shipGo->getComponent<PhysicsComponent>());
                if (nullptr != passThroughPhysicsComp)
                {
                    passThroughPhysicsComp->setCollidable(false);
                    this->landingPassThrough = true;
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] LANDING pass through (flight body not collidable), distToTarget=" + Ogre::StringConverter::toString(distToTarget));
                }
            }

            this->landingDebugTimer += dt;
            if (this->landingDebugTimer >= 1.0f)
            {
                this->landingDebugTimer = 0.0f;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] LANDING tick:"
                                                                                   " distToTarget=" +
                                                                                       Ogre::StringConverter::toString(distToTarget) + " actualDistToSurface=" + Ogre::StringConverter::toString(actualDistToSurface) +
                                                                                       " shipHalfHeight=" + Ogre::StringConverter::toString(shipHalfHeight) + " settleHeight=" + Ogre::StringConverter::toString(settleHeight) +
                                                                                       " distFromCenter=" + Ogre::StringConverter::toString(distFromCenter) + " contactActive=" + Ogre::StringConverter::toString(this->landingContactActive));
            }

            // Never trust a raw physics contact alone as "landed" -- if the coarse
            // collision body Eri's contactCallback fired against has a larger radius
            // than the Terra-based landingBodyRadius/computedMaxRadius used for
            // altitude math, contactLanded can go true while the ship is still
            // hundreds of meters above the actual terrain (as measured by
            // actualDistToSurface). Require contact-based landing to also be
            // plausibly close to the resolved target before trusting it.
            if (true == this->landingContactActive)
            {
                this->landingContactTimer += dt;
            }
            else
            {
                this->landingContactTimer = 0.0f;
            }
            const bool contactLanded = this->landingContactActive && this->landingContactTimer >= 0.3f // sustained contact, not a single-frame graze
                                       && (distToTarget <= settleHeight + 1.0f) && (actualDistToSurface <= settleHeight + 1.0f);
            const bool distTargetLanded = (distToTarget <= 0.5f);
            // Raycast distance from ship centre to terrain <= ship half-height + small margin.
            const bool raycastLanded = (actualDistToSurface <= settleHeight + 0.5f);

            // Blocked descent: a wide ship (e.g. the walkable Minerva, 28 x 44 m) touches a hill, rocks or trees with the edge of its hull,
            // while the ground straight below its centre (where the ray goes) is still lower than the landing height. The autopilot always
            // commands at least 15 m/s towards the target, so a ship that has not moved for a while is standing on something.
            // Only near the ground, so that e.g. a contact with a coarse collision hull far above the terrain is no landing.
            if (shipPos.squaredDistance(this->landingStallPosition) > 0.25f * 0.25f)
            {
                this->landingStallPosition = shipPos;
                this->landingStallTimer = 0.0f;
            }
            else
            {
                this->landingStallTimer += dt;
            }
            const float blockedLandingMaxHeight = settleHeight + std::max(20.0f, shipHalfHeight * 2.0f);
            const bool blockedLanded = this->landingStallTimer >= 0.75f && actualDistToSurface <= blockedLandingMaxHeight;

            // Ground fitted landing: a contact or the centre ray (tree, rock, character below the ship) is no landing, only reaching the fitted pose
            // (or being stuck near it) is. The ship is then set exactly onto the fitted pose.
            const bool landedNow = true == this->landingFitValid ? (distTargetLanded || blockedLanded) : (contactLanded || distTargetLanded || raycastLanded || blockedLanded);

            if (true == landedNow)
            {
                if (true == this->landingFitValid)
                {
                    auto fitPhysicsComp = NOWA::makeStrongPtr(shipGo->getComponent<PhysicsActiveComponent>());
                    if (nullptr != fitPhysicsComp)
                    {
                        fitPhysicsComp->setVelocity(Ogre::Vector3::ZERO);
                        fitPhysicsComp->setOmegaVelocity(Ogre::Vector3::ZERO);
                        // Once at landing (no per frame placement)
                        fitPhysicsComp->setPositionOrientation(this->resolvedLandingTarget, this->landingFitOrientation);
                    }
                    // The parts are released at exactly this pose (the body may still move a bit in the next physics step)
                    this->shipLandedPosition = this->resolvedLandingTarget;
                    this->shipLandedOrientation = this->landingFitOrientation;
                    this->shipLandedPoseValid = true;
                    targetOrient = this->landingFitOrientation;
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] LANDED on ground fitted pose: position=" + Ogre::StringConverter::toString(this->resolvedLandingTarget) +
                                                                                           " tilt=" + Ogre::StringConverter::toString(Ogre::Degree((this->landingFitOrientation * Ogre::Vector3::UNIT_Y).angleBetween(surfaceNormal)).valueDegrees()) +
                                                                                           " deg, set down from distToTarget=" + Ogre::StringConverter::toString(distToTarget));
                }
                this->landingFitValid = false;
                this->endLandingPassThrough();

                this->applyShipMovement(shipGo, Ogre::Vector3::ZERO, targetOrient, 0.0f);
                this->landingState = LandingState::LANDED;
                this->landingDebugTimer = 0.0f;
                this->landingContactActive = false;
                this->resolvedLandingTargetValid = false;
                this->setPlayerInputLock(false);
                this->landingInputLocked = false;
                this->callLandedFunction(this->landedOnBodyId, playerGOId);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] LANDED:"
                                                                                   " contact=" +
                                                                                       Ogre::StringConverter::toString(contactLanded) + " distTarget=" + Ogre::StringConverter::toString(distTargetLanded) +
                                                                                       " raycast=" + Ogre::StringConverter::toString(raycastLanded) + " blocked=" + Ogre::StringConverter::toString(blockedLanded) +
                                                                                       " actualDistToSurface=" + Ogre::StringConverter::toString(actualDistToSurface) + " settleHeight=" + Ogre::StringConverter::toString(settleHeight) +
                                                                                       " distToTarget=" + Ogre::StringConverter::toString(distToTarget));
                return;
            }

            Ogre::Vector3 descentVelocity = Ogre::Vector3::ZERO;
            if (distToTarget > 0.5f)
            {
                const float maxDescentSpeed = 80.0f;
                const float minDescentSpeed = 15.0f;
                float speed = std::max(minDescentSpeed, std::min(distToTarget * 1.5f, maxDescentSpeed));
                descentVelocity = toTarget.normalisedCopy() * speed;
            }

            this->applyShipMovement(shipGo, descentVelocity, targetOrient, 5.0f);
            this->landingContactActive = false;
            return;
        }

        if (this->landingState == LandingState::LANDED)
        {
            this->applyShipMovement(shipGo, Ogre::Vector3::ZERO, targetOrient, 0.0f);
            return;
        }

        if (this->landingState == LandingState::TAKING_OFF)
        {
            this->applyShipMovement(shipGo, surfaceNormal * this->takeoffSpeed, targetOrient, 1.0f);
            if (distToSurface > this->takeoffClearanceAltitude)
            {
                this->landingState = LandingState::APPROACHING;
                this->landingFired = false;

                // Autopilot has stopped driving the ship's orientation as of this
                // frame -- applyShipMovement() above ran for the last time under
                // TAKING_OFF. Snap roll/pitch to zero (preserve yaw) exactly once,
                // then snap the camera to match, so neither one has to visibly
                // ease out of the tilted landing/ascent orientation.
                auto actComp = NOWA::makeStrongPtr(shipGo->getComponent<PhysicsActiveComponent>());
                if (nullptr != actComp)
                {
                    Ogre::Quaternion currentOrient = actComp->getOrientation();
                    Ogre::Vector3 defaultDir = shipGo->getDefaultDirection();
                    const Ogre::Vector3 worldUp = Ogre::Vector3::UNIT_Y;

                    Ogre::Vector3 forward = currentOrient * defaultDir;
                    forward.y = 0.0f;
                    if (forward.squaredLength() < 1e-4f)
                    {
                        forward = defaultDir;
                        forward.y = 0.0f;
                        if (forward.squaredLength() < 1e-4f)
                        {
                            forward = Ogre::Vector3::UNIT_Z;
                        }
                    }
                    forward.normalise();

                    Ogre::Vector3 right = forward.crossProduct(worldUp);
                    right.normalise();
                    Ogre::Vector3 cleanUp = right.crossProduct(forward);
                    cleanUp.normalise();

                    Ogre::Vector3 axisX, axisY, axisZ;
                    if (Ogre::Math::Abs(defaultDir.dotProduct(Ogre::Vector3::UNIT_Z)) > 0.9f)
                    {
                        axisX = right;
                        axisY = cleanUp;
                        axisZ = forward * defaultDir.dotProduct(Ogre::Vector3::UNIT_Z);
                    }
                    else if (Ogre::Math::Abs(defaultDir.dotProduct(Ogre::Vector3::UNIT_X)) > 0.9f)
                    {
                        axisZ = right;
                        axisY = cleanUp;
                        axisX = forward * defaultDir.dotProduct(Ogre::Vector3::UNIT_X);
                    }
                    else
                    {
                        axisX = right;
                        axisY = cleanUp;
                        axisZ = forward;
                    }

                    Ogre::Matrix3 mat;
                    mat.SetColumn(0, axisX);
                    mat.SetColumn(1, axisY);
                    mat.SetColumn(2, axisZ);
                    Ogre::Quaternion uprightOrient;
                    uprightOrient.FromRotationMatrix(mat);

                    actComp->setOrientation(uprightOrient);
                }

                auto cameraComp = NOWA::makeStrongPtr(shipGo->getComponent<CameraBehaviorComponent>());
                if (nullptr != cameraComp)
                {
                    cameraComp->snapToTarget();
                }

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Takeoff clearance reached, state=APPROACHING");
            }
        }
    }

    void UniversumComponent::requestTakeoff(void)
    {
        if (this->landingState != LandingState::LANDED)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] requestTakeoff ignored -- not in LANDED state (current=" + Ogre::StringConverter::toString(static_cast<unsigned int>(this->landingState)) + ")");
            return;
        }
        this->landingState = LandingState::TAKING_OFF;
        this->setPlayerInputLock(false);
        this->landingInputLocked = false;

        {
            const unsigned long shipGOId = this->playerGameObjectId->getULong();
            if (0ul != shipGOId)
            {
                GameObjectPtr shipGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(shipGOId);
                if (nullptr != shipGo)
                {
                    auto actComp = NOWA::makeStrongPtr(shipGo->getComponent<PhysicsActiveComponent>());
                    if (nullptr != actComp)
                    {
                        actComp->removeCppContactCallback();

                        // Snap the ship upright on takeoff: preserve only yaw,
                        // zero out roll and pitch that may have accumulated during landing.

                        Ogre::Quaternion currentOrient = actComp->getOrientation();
                        Ogre::Vector3 defaultDir = shipGo->getDefaultDirection();

                        // Get actual gravity direction — on a planet surface this points toward the planet
                        // center, not necessarily -Y
                        Ogre::Vector3 gravityDir = actComp->getGravityDirection();
                        if (gravityDir.isZeroLength())
                        {
                            gravityDir = Ogre::Vector3::NEGATIVE_UNIT_Y;
                        }

                        // World up = opposite of gravity
                        Ogre::Vector3 worldUp = -gravityDir.normalisedCopy();

                        // On a planet or moon up is away from its centre. A ship without a gravity source (e.g. the walkable ship,
                        // gravity 0 0 0) still reports -Y as gravity direction, which would tilt it on the side of a planet.
                        const Ogre::Vector3 awayFromBody = actComp->getPosition() - this->landingBodyCentre;
                        if (0ul != this->landedOnBodyId && awayFromBody.squaredLength() > 1e-4f)
                        {
                            worldUp = awayFromBody.normalisedCopy();
                        }

                        // Extract the ship's current forward in world space
                        Ogre::Vector3 forward = currentOrient * defaultDir;

                        // Project onto the plane perpendicular to worldUp — strips roll AND pitch
                        forward = forward - forward.dotProduct(worldUp) * worldUp;

                        if (forward.squaredLength() < 1e-4f)
                        {
                            // Ship pointing straight up/down — try using current right axis projected
                            Ogre::Vector3 right = currentOrient * Ogre::Vector3::UNIT_X;
                            forward = right - right.dotProduct(worldUp) * worldUp;
                            if (forward.squaredLength() < 1e-4f)
                            {
                                // Last resort — pick any stable reference
                                Ogre::Vector3 worldRef = (Ogre::Math::Abs(worldUp.dotProduct(Ogre::Vector3::UNIT_Z)) < 0.9f) ? Ogre::Vector3::UNIT_Z : Ogre::Vector3::UNIT_X;
                                forward = worldRef - worldRef.dotProduct(worldUp) * worldRef;
                            }
                        }
                        forward.normalise();

                        // Build clean orthogonal frame
                        Ogre::Vector3 right = forward.crossProduct(worldUp);
                        right.normalise();
                        Ogre::Vector3 cleanUp = right.crossProduct(forward);
                        cleanUp.normalise();

                        // Place axes into the correct matrix columns for this ship's default direction
                        Ogre::Vector3 axisX, axisY, axisZ;

                        if (Ogre::Math::Abs(defaultDir.dotProduct(Ogre::Vector3::UNIT_Z)) > 0.9f)
                        {
                            axisX = right;
                            axisY = cleanUp;
                            axisZ = forward * defaultDir.dotProduct(Ogre::Vector3::UNIT_Z);
                        }
                        else if (Ogre::Math::Abs(defaultDir.dotProduct(Ogre::Vector3::UNIT_X)) > 0.9f)
                        {
                            axisZ = right;
                            axisY = cleanUp;
                            axisX = forward * defaultDir.dotProduct(Ogre::Vector3::UNIT_X);
                        }
                        else
                        {
                            axisX = right;
                            axisY = cleanUp;
                            axisZ = forward;
                        }

                        Ogre::Matrix3 mat;
                        mat.SetColumn(0, axisX);
                        mat.SetColumn(1, axisY);
                        mat.SetColumn(2, axisZ);
                        Ogre::Quaternion uprightOrient;
                        uprightOrient.FromRotationMatrix(mat);
                        actComp->setOrientation(uprightOrient);
                    }
                }
            }
            this->landingContactActive = false;
            this->landingContactTimer = 0.0f;
            this->resolvedLandingTargetValid = false;
        }
        this->landingFitValid = false;
        this->shipLandedPoseValid = false;
        this->endLandingPassThrough();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Takeoff requested on body id=" + Ogre::StringConverter::toString(this->landedOnBodyId));
    }

    void UniversumComponent::requestLanding(void)
    {
        if (this->landingState != LandingState::APPROACHING)
        {
            return;
        }
        this->landingState = LandingState::LANDING;
        this->setPlayerInputLock(true);
        this->landingInputLocked = true;
        this->landingFired = false;
        this->landingContactActive = false;
        this->landingContactTimer = 0.0f;

        // Fire the reactOnLanding callback immediately so Lua can show
        // the approach fade-in regardless of whether APPROACHING threshold was reached.
        if (false == this->landingFired)
        {
            this->landingFired = true;
            const unsigned long playerGOId = this->playerGameObjectId->getULong();
            this->callLandingFunction(this->landedOnBodyId, playerGOId);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] reactOnLanding fired from requestLanding for body id=" + Ogre::StringConverter::toString(this->landedOnBodyId));
        }

        // Register contact callback on the ship so any collision with the
        // planet/moon surface sets the landingContactActive flag.
        const unsigned long shipGOId = this->playerGameObjectId->getULong();
        if (0ul != shipGOId)
        {
            GameObjectPtr shipGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(shipGOId);
            if (nullptr != shipGo)
            {
                auto actComp = NOWA::makeStrongPtr(shipGo->getComponent<PhysicsActiveComponent>());
                if (nullptr != actComp)
                {
                    const unsigned long bodyId = this->landedOnBodyId;
                    actComp->setCppContactCallback(
                        [this, bodyId](GameObjectPtr otherGo, const OgreNewt::ContactSnapshot&)
                        {
                            if (nullptr != otherGo && otherGo->getId() == bodyId)
                            {
                                Ogre::Vector3 shipPosNow = Ogre::Vector3::ZERO;
                                float distToSurfaceNow = -1.0f;
                                GameObjectPtr shipGoNow = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->playerGameObjectId->getULong());
                                if (nullptr != shipGoNow)
                                {
                                    shipPosNow = shipGoNow->getPosition();
                                    distToSurfaceNow = (shipPosNow - this->landingBodyCentre).length() - this->landingBodyRadius;
                                }
                                /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] contactCallback fired for body id=" + Ogre::StringConverter::toString(bodyId) +
                                                                                                        " landingState=" + Ogre::StringConverter::toString(static_cast<unsigned int>(this->landingState)) +
                                                                                                        " shipPos=" + Ogre::StringConverter::toString(shipPosNow) + " distToSurfaceNow=" + Ogre::StringConverter::toString(distToSurfaceNow));*/
                                this->landingContactActive = true;
                            }
                        });
                }
            }
        }

        this->setLandingState(LandingState::LANDING, "requestLanding");
    }

    void UniversumComponent::callLandedFunction(unsigned long bodyId, unsigned long shipId)
    {
        if (nullptr == this->gameObjectPtr->getLuaScript() || false == this->landedClosureFunction.is_valid())
        {
            return;
        }

        NOWA::AppStateManager::LogicCommand cmd = [this, bodyId, shipId]()
        {
            try
            {
                auto ctrl = AppStateManager::getSingletonPtr()->getGameObjectController();
                // Pass raw pointers — never GameObjectPtr to Lua (shared_ptr lifetime bug)
                auto bodyGameObjectPtr = ctrl->getGameObjectFromId(bodyId);
                auto shipGameObjectPtr = ctrl->getGameObjectFromId(shipId);

                GameObject* bodyGameObject = nullptr;
                GameObject* shipGameObject = nullptr;

                if (nullptr != bodyGameObjectPtr)
                {
                    bodyGameObject = bodyGameObjectPtr.get();
                }

                if (nullptr != shipGameObjectPtr)
                {
                    shipGameObject = shipGameObjectPtr.get();
                }

                luabind::call_function<void>(this->landedClosureFunction, bodyGameObject, shipGameObject);
            }
            catch (luabind::error& e)
            {
                luabind::object errMsg(luabind::from_stack(e.state(), -1));
                std::stringstream ss;
                ss << errMsg;
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] Lua error in reactOnLanded: " + Ogre::String(e.what()) + " details: " + ss.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(cmd));
    }

    void UniversumComponent::callLandingFunction(unsigned long bodyId, unsigned long shipId)
    {
        if (nullptr == this->gameObjectPtr->getLuaScript() || false == this->landingClosureFunction.is_valid())
        {
            return;
        }

        NOWA::AppStateManager::LogicCommand cmd = [this, bodyId, shipId]()
        {
            try
            {
                auto ctrl = AppStateManager::getSingletonPtr()->getGameObjectController();
                // Pass raw pointers — never GameObjectPtr to Lua (shared_ptr lifetime bug)
                auto bodyGameObjectPtr = ctrl->getGameObjectFromId(bodyId);
                auto shipGameObjectPtr = ctrl->getGameObjectFromId(shipId);

                GameObject* bodyGameObject = nullptr;
                GameObject* shipGameObject = nullptr;

                if (nullptr != bodyGameObjectPtr)
                {
                    bodyGameObject = bodyGameObjectPtr.get();
                }

                if (nullptr != shipGameObjectPtr)
                {
                    shipGameObject = shipGameObjectPtr.get();
                }

                luabind::call_function<void>(this->landingClosureFunction, bodyGameObject, shipGameObject);
            }
            catch (luabind::error& e)
            {
                luabind::object errMsg(luabind::from_stack(e.state(), -1));
                std::stringstream ss;
                ss << errMsg;
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] Lua error in reactOnLanding: " + Ogre::String(e.what()) + " details: " + ss.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(cmd));
    }

    void UniversumComponent::snapMoonToOrbit(OrbitalBody& moon, const OrbitalBody& parentPlanet)
    {
        // Orbits live in universe space (XZ plane of the universe), currentPosition is the world position
        const Ogre::Vector3 moonUniverse = this->worldToUniversePosition(moon.currentPosition);
        const Ogre::Vector3 parentUniverse = this->worldToUniversePosition(parentPlanet.currentPosition);
        Ogre::Vector3 offset = moonUniverse - parentUniverse;

        if (std::abs(moon.orbitalSpeed) > 1e-6f)
        {
            float newAngle = std::atan2(offset.z, offset.x);
            moon.orbitalElapsed = (newAngle - moon.phaseOffset) / moon.orbitalSpeed;
        }

        float angle = moon.orbitalElapsed * moon.orbitalSpeed + moon.phaseOffset;
        const Ogre::Vector3 newUniverse(parentUniverse.x + std::cos(angle) * moon.orbitalRadius, parentUniverse.y, parentUniverse.z + std::sin(angle) * moon.orbitalRadius);
        moon.currentPosition = this->universeToWorldPosition(newUniverse);
    }

    void UniversumComponent::snapPlanetToOrbit(OrbitalBody& planet, const Ogre::Vector3& sunPos)
    {
        // Re-derive orbitalElapsed from the planet's current world position so
        // the orbit resumes from exactly where the planet was frozen, with no jump.
        // Mirrors snapMoonToOrbit but the reference point is the sun, not a parent.
        // sunPos and currentPosition are world positions, the orbit lives in universe space.
        const Ogre::Vector3 sunUniverse = this->worldToUniversePosition(sunPos);
        Ogre::Vector3 offset = this->worldToUniversePosition(planet.currentPosition) - sunUniverse;
        if (std::abs(planet.orbitalSpeed) > 1e-6f)
        {
            float newAngle = std::atan2(offset.z, offset.x);
            planet.orbitalElapsed = (newAngle - planet.phaseOffset) / planet.orbitalSpeed;
        }
        // Recompute currentPosition from the formula for floating-point consistency.
        float angle = planet.orbitalElapsed * planet.orbitalSpeed + planet.phaseOffset;
        const Ogre::Vector3 newUniverse(sunUniverse.x + std::cos(angle) * planet.orbitalRadius, sunUniverse.y, sunUniverse.z + std::sin(angle) * planet.orbitalRadius);
        planet.currentPosition = this->universeToWorldPosition(newUniverse);
    }

    // ============================================================
    // Refactored -- duplications removed, helpers extracted.
    // Logic is identical to the original; only structure changed.
    // ============================================================

    // ---------------------------------------------------------------
    // Private helpers -- add declarations to the .h
    // ---------------------------------------------------------------

    // Restore PSSM lambda to compositor defaults (space mode).
    void UniversumComponent::restoreSpaceShadowSettings()
    {
        const Ogre::String& shadowNodeName = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;
        Ogre::CompositorShadowNodeDef* shadowDef = Ogre::Root::getSingleton().getCompositorManager2()->getShadowNodeDefinitionNonConst(shadowNodeName);
        if (nullptr == shadowDef)
        {
            return;
        }
        const bool isEsm = (shadowNodeName.find("ESM") != Ogre::String::npos);
        const float defaultLambda = isEsm ? 0.70f : 0.95f;
        const size_t numDefs = shadowDef->getNumShadowTextureDefinitions();
        for (size_t si = 0u; si < numDefs; ++si)
        {
            shadowDef->getShadowTextureDefinitionNonConst(si)->pssmLambda = defaultLambda;
        }
    }

    // Set shadow casting on any body GO's movable, dispatched to render thread.
    void UniversumComponent::setBodyCastShadows(unsigned long bodyGoId, bool castShadows, const Ogre::String& tag)
    {
        GameObjectPtr bodyGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(bodyGoId);
        if (nullptr == bodyGo)
        {
            return;
        }

        Ogre::MovableObject* movable = bodyGo->getMovableObject();

        if (nullptr == movable)
        {
            return;
        }

        NOWA::GraphicsModule::RenderCommand cmd = [movable, castShadows]
        {
            movable->setCastShadows(castShadows);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), Ogre::String(tag).c_str());
    }

    // Shared setup called from both planet and moon branches of pausePlanetOrbit.
    void UniversumComponent::setupLandingState(OrbitalBody& body, unsigned long bodyGoId,
        float axialSpeedOverride, // planet.axialSpeed or moon.orbitalSpeed
        unsigned long playerGoId)
    {
        this->playerOnSurface = true;
        this->landedOnBodyId = bodyGoId;
        this->landingBodyCentre = body.currentPosition;
        this->landingBodyRadius = 0.0f;
        this->landingFired = false;
        this->landingDebugTimer = 0.0f;
        this->fakeLightAxialSpeed = axialSpeedOverride;
        this->fakeLightElapsed = 0.0f;
        this->landingState = LandingState::APPROACHING;

        // Day/night: the frozen body keeps its current spin, so the sun stands where it really is (real time of day at landing).
        // From then on the light turns around the spin axis of the body (frame Y of the orbit formula) with the day length of the planet.
        this->landingSpinAxis = body.currentOrientation * Ogre::Vector3::UNIT_Y;
        if (this->landingSpinAxis.squaredLength() < 1e-6f)
        {
            this->landingSpinAxis = Ogre::Vector3::UNIT_Y;
        }
        this->landingSpinAxis.normalise();

        GameObjectPtr bodyGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(bodyGoId);
        if (nullptr != bodyGo)
        {
            auto proceduralPlanetComp = NOWA::makeStrongPtr(bodyGo->getComponent<ProceduralPlanetComponent>());
            if (nullptr != proceduralPlanetComp && proceduralPlanetComp->getDayLength() > 0.0f)
            {
                this->fakeLightAxialSpeed = Ogre::Math::TWO_PI / (proceduralPlanetComp->getDayLength() * 60.0f);
            }
        }
        if (nullptr != bodyGo)
        {
            auto terraComp = NOWA::makeStrongPtr(bodyGo->getComponent<PlanetTerraComponent>());
            if (nullptr != terraComp)
            {
                // Use computedMaxRadius which equals base sphere radius + max(heightData[i]).
                // This is the actual outermost vertex of the terrain mesh after procedural
                // generation and any brush edits. Using just getRadius() (the base sphere)
                // means distToSurface is too large by the hill amplitude, causing the
                // approach threshold to fire far too late (ship visually grazes hilltops
                // while we still report hundreds of units of altitude).
                this->landingBodyRadius = terraComp->getComputedMaxRadius();
            }

            // Scale the approach threshold with body size so the Land button fires
            // at a comfortable altitude regardless of planet/moon size.
            // Rule: max(80, radius * 0.04) capped at 500. For radius=2630 -> ~105 m.
            this->landingAltitudeThreshold = Ogre::Math::Clamp(this->landingBodyRadius * 0.04f, 80.0f, 500.0f);

            // Takeoff clearance = 1.5x approach threshold.
            this->takeoffClearanceAltitude = this->landingAltitudeThreshold * 1.5f;

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] setupLandingState bodyId=" + Ogre::StringConverter::toString(bodyGoId) + " computedMaxRadius=" +
                                                                                   Ogre::StringConverter::toString(this->landingBodyRadius) + " landingAltitudeThreshold=" + Ogre::StringConverter::toString(this->landingAltitudeThreshold));
        }

        this->currentFarClip = this->farClipSurface->getReal();

        // Enable shadow casting on the directional light so the ship shadow
        // is visible on the moon surface.
        if (nullptr != this->cachedSunLight)
        {
            Ogre::Light* light = this->cachedSunLight;
            NOWA::GraphicsModule::RenderCommand shadowCmd = [light]
            {
                const Ogre::String& shadowNodeName = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;
                Ogre::CompositorShadowNodeDef* shadowDef = Ogre::Root::getSingleton().getCompositorManager2()->getShadowNodeDefinitionNonConst(shadowNodeName);
                if (nullptr != shadowDef)
                {
                    const size_t numDefs = shadowDef->getNumShadowTextureDefinitions();
                    for (size_t si = 0u; si < numDefs; ++si)
                    {
                        shadowDef->getShadowTextureDefinitionNonConst(si)->pssmLambda = 0.95f;
                    }
                }

                light->setCastShadows(true);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(shadowCmd), "UniversumComponent::setupLandingState::enableShadows");
        }

        // Disable shadow CASTING on the moon mesh only.
        // The moon still RECEIVES shadows (ship shadow falls on it correctly).
        // Without this, the moon sphere projects its circular silhouette onto
        // its own surface via the PSSM shadow map = the black hole artifact.
        this->setBodyCastShadows(bodyGoId, false, "UniversumComponent::setupLandingState::bodyCastShadowsFalse");
    }

    // Shared teardown called from both planet and moon branches of resumePlanetOrbit.
    // Returns true if no body is still paused (fully back in space).
    bool UniversumComponent::teardownLandingState(unsigned long planetGameObjectId, unsigned long gameObjectId, OrbitalBody& body, bool isHideSurface, SolarSystem& system)
    {
        body.orbitalPaused = false;

        this->shadowsConfiguredForSurface = false;
        this->restoreSpaceShadowSettings();
        this->setBodyCastShadows(this->landedOnBodyId, true, "UniversumComponent::teardownLandingState::bodyCastShadowsTrue");

        if (isHideSurface)
        {
            this->hideSurfaceObjects(body);
        }
        this->callPlanetLeftFunction(planetGameObjectId, gameObjectId);

        // Check if any other body is still paused.
        bool anyPaused = false;
        for (const OrbitalBody& p : system.planets)
        {
            if (true == p.orbitalPaused)
            {
                anyPaused = true;
                break;
            }
        }
        if (false == anyPaused)
        {
            for (const auto& mp : system.moons)
            {
                if (true == mp.second.orbitalPaused)
                {
                    anyPaused = true;
                    break;
                }
            }
        }
        this->playerOnSurface = anyPaused;

        if (false == anyPaused)
        {
            this->firstLightFrame = true;
            this->currentFarClip = this->farClipSpace->getReal();

            if (nullptr != this->cachedSunLight)
            {
                Ogre::Light* light = this->cachedSunLight;
                NOWA::GraphicsModule::RenderCommand shadowCmd = [light]
                {
                    light->setCastShadows(false);
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(shadowCmd), "UniversumComponent::teardownLandingState::disableShadows");
            }

            this->restoreSpaceShadowSettings();

            if (nullptr != this->cachedAtmosphereComponent)
            {
                this->cachedAtmosphereComponent->setActivated(false);
                this->cachedAtmosphereComponent->setExternalLightMode(false);
                this->cachedAtmosphereComponent = nullptr;
            }
        }

        return !anyPaused;
    }

    UniversumComponent::LandingState UniversumComponent::getLandingState(void) const
    {
        return this->landingState;
    }

    void UniversumComponent::findFlatLandingSpot(const Ogre::Vector3& shipPos, const Ogre::Vector3& bodyCentre, Ogre::Real bodyRadius, bool& outCanLand, float& outSurfaceHeight)
    {
        outCanLand = false;
        outSurfaceHeight = bodyRadius;
        this->currentLandingPlanetGradient = 90.0f;

        GameObjectPtr bodyGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->landedOnBodyId);
        if (nullptr == bodyGo)
        {
            outCanLand = true;
            outSurfaceHeight = bodyRadius;
            this->currentLandingPlanetGradient = 0.0f;
            return;
        }

        // ---------------------------------------------------------------
        // PART 1: Gradient via PlanetTerra API (correct normals, O(1))
        // ---------------------------------------------------------------
        auto terraComp = NOWA::makeStrongPtr(bodyGo->getComponent<PlanetTerraComponent>());
        if (nullptr == terraComp)
        {
            outCanLand = true;
            outSurfaceHeight = bodyRadius;
            this->currentLandingPlanetGradient = 0.0f;
            return;
        }

        const Ogre::Vector3 outwardDir = (shipPos - bodyCentre).normalisedCopy();
        Ogre::Vector3 tangentA = outwardDir.perpendicular().normalisedCopy();
        Ogre::Vector3 tangentB = outwardDir.crossProduct(tangentA).normalisedCopy();

        // tan(1 deg) = 0.01746 — tight footprint, local slope only
        const float coneHalfAngleTan = 0.01746f;

        Ogre::Vector3 sampleDirs[5];
        sampleDirs[0] = outwardDir;
        sampleDirs[1] = (outwardDir + tangentA * coneHalfAngleTan).normalisedCopy();
        sampleDirs[2] = (outwardDir + tangentA * -coneHalfAngleTan).normalisedCopy();
        sampleDirs[3] = (outwardDir + tangentB * coneHalfAngleTan).normalisedCopy();
        sampleDirs[4] = (outwardDir + tangentB * -coneHalfAngleTan).normalisedCopy();

        float radialHeights[5];
        int validCount = 0;
        bool groundBelowShipValid = false;
        Ogre::Vector3 groundBelowShip = Ogre::Vector3::ZERO;

        for (int i = 0; i < 5; ++i)
        {
            Ogre::Vector3 outWorldPos, outWorldNormal;
            if (terraComp->sampleHeightAndNormalAtDirection(sampleDirs[i], outWorldPos, outWorldNormal))
            {
                radialHeights[validCount++] = (outWorldPos - bodyCentre).length();
                if (0 == i)
                {
                    groundBelowShip = outWorldPos;
                    groundBelowShipValid = true;
                }
            }
        }

        if (validCount < 3)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[findFlatLandingSpot] Not enough Terra samples (" + Ogre::StringConverter::toString(validCount) + "), denying land");
            outCanLand = false;
            return;
        }

        float minH = radialHeights[0], maxH = radialHeights[0];
        for (int i = 1; i < validCount; ++i)
        {
            minH = std::min(minH, radialHeights[i]);
            maxH = std::max(maxH, radialHeights[i]);
        }
        float heightDelta = maxH - minH;
        float footprintArc = radialHeights[0] * coneHalfAngleTan;
        float slopeAngleDeg = Ogre::Math::ATan2(heightDelta, footprintArc).valueDegrees();

        this->currentLandingPlanetGradient = slopeAngleDeg;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[findFlatLandingSpot] GRADIENT: validCount=" + Ogre::StringConverter::toString(validCount) + " heightDelta=" + Ogre::StringConverter::toString(heightDelta) +
                                                                               " footprintArc=" + Ogre::StringConverter::toString(footprintArc) + " slopeAngleDeg=" + Ogre::StringConverter::toString(slopeAngleDeg));

        const float maxSlopeAngleDeg = 35.0f;
        if (slopeAngleDeg > maxSlopeAngleDeg)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[findFlatLandingSpot] Too steep: " + Ogre::StringConverter::toString(slopeAngleDeg) + " deg");
            outCanLand = false;
            return;
        }

        // No landing in the sea: the ground below the ship lies under (or just above) the water surface of the planet ocean.
        // The water is scenery only (no swimming), the ship would sink to the sea floor.
        auto oceanComp = NOWA::makeStrongPtr(bodyGo->getComponent<PlanetOceanComponent>());
        if (nullptr != oceanComp && nullptr != oceanComp->getOcean() && true == groundBelowShipValid)
        {
            const Ogre::Real minHeightAboveWater = 0.5f;
            const Ogre::Real groundDepth = oceanComp->getWaterDepthAt(groundBelowShip);
            if (groundDepth > -minHeightAboveWater)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[findFlatLandingSpot] Water below the ship (ground " + Ogre::StringConverter::toString(groundDepth) + " m under the water surface), denying land");
                outCanLand = false;
                return;
            }
        }

        // ---------------------------------------------------------------
        // PART 2: Exact surface distance via raycast (correct distance)
        // ---------------------------------------------------------------
        Ogre::Camera* camera = nullptr;
        GameObjectPtr cameraGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->cameraGameObjectId->getULong());
        if (nullptr != cameraGo)
        {
            auto cameraCompPtr = NOWA::makeStrongPtr(cameraGo->getComponent<CameraComponent>());
            if (nullptr != cameraCompPtr)
            {
                camera = cameraCompPtr->getCamera();
            }
        }

        if (nullptr == camera)
        {
            // No camera — fall back to Terra radial height
            outSurfaceHeight = radialHeights[0];
            outCanLand = true;
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[findFlatLandingSpot] No camera, using Terra height=" + Ogre::StringConverter::toString(outSurfaceHeight));
            return;
        }

        // Ray from ship straight toward planet centre.
        const Ogre::Vector3 rayDir = -outwardDir;
        this->landingRayQuery->setRay(Ogre::Ray(shipPos, rayDir));

        GameObjectPtr shipGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->playerGameObjectId->getULong());

        std::vector<Ogre::MovableObject*> excludeObjects;
        if (nullptr != shipGo)
        {
            excludeObjects.emplace_back(shipGo->getMovableObject());
        }
        // The rooms and the hull of an attached walkable ship are no ground
        this->appendShipPartMovables(excludeObjects);

        Ogre::Vector3 hitPoint = Ogre::Vector3::ZERO;
        Ogre::Vector3 hitNormal = outwardDir;
        Ogre::MovableObject* hitObj = nullptr;
        Ogre::Real hitDist = 0.0f;

        bool hit = MathHelper::getInstance()->getRaycastFromPoint(this->landingRayQuery, camera, hitPoint, (size_t&)hitObj, hitDist, hitNormal, &excludeObjects);

        if (hit && hitDist > 0.0f && hitDist < bodyRadius * 3.0f)
        {
            // hitDist = exact distance from ship physics centre to terrain surface.
            // outSurfaceHeight = radial distance of hit point from planet centre.
            outSurfaceHeight = (hitPoint - bodyCentre).length();
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                "[findFlatLandingSpot] RAYCAST hit: dist=" + Ogre::StringConverter::toString(hitDist) + " hitPoint=" + Ogre::StringConverter::toString(hitPoint) + " outSurfaceHeight=" + Ogre::StringConverter::toString(outSurfaceHeight));
        }
        else
        {
            // Raycast missed under the current landingRayQuery mask. If landing
            // categories are restricted (not ALL), a miss means there is no object of
            // an allowed category directly below the ship - e.g. it's hovering over
            // open terrain while only "Platform" is permitted. Deny landing instead
            // of silently falling back to raw Terra height, which would otherwise let
            // the ship land anywhere regardless of the category restriction.
            if (NOWA::GameObjectController::ALL_CATEGORIES_ID != this->landingCategoriesId)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[findFlatLandingSpot] RAYCAST missed within landing categories '" + this->landingCategories->getString() + "', denying land");
                outCanLand = false;
                return;
            }

            // ALL categories (default): fall back to Terra radial height as before.
            outSurfaceHeight = radialHeights[0];
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[findFlatLandingSpot] RAYCAST missed, fallback Terra height=" + Ogre::StringConverter::toString(outSurfaceHeight));
        }

        outCanLand = true;
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[findFlatLandingSpot] Flat enough: " + Ogre::StringConverter::toString(slopeAngleDeg) + " deg, outSurfaceHeight=" + Ogre::StringConverter::toString(outSurfaceHeight));
    }

    void UniversumComponent::setLandingState(LandingState newState, const Ogre::String& reason)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[UniversumComponent] landingState " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->landingState)) + " -> " + Ogre::StringConverter::toString(static_cast<unsigned int>(newState)) + " (" + reason + ")");
        this->landingState = newState;
    }

    void UniversumComponent::pausePlanetOrbit(unsigned long planetGameObjectId, unsigned long gameObjectId)
    {
        const unsigned long playerGoId = gameObjectId;

        for (SolarSystem& system : this->solarSystems)
        {
            for (OrbitalBody& planet : system.planets)
            {
                if (planet.gameObjectId != planetGameObjectId)
                {
                    continue;
                }

                planet.orbitalPaused = true;
                this->setupLandingState(planet, planetGameObjectId, planet.axialSpeed, playerGoId);

                // FIRST: Freeze the planet physics completely so it cannot drift or update transforms
                {
                    GameObjectPtr planetGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(planetGameObjectId);
                    if (nullptr != planetGo)
                    {
                        this->setPlanetDynamic(planetGo, false);
                    }
                }

                // SECOND: Now that the host origin is completely static, restore the surface objects
                this->showSurfaceObjects(planet);
                this->callPlanetEnteredFunction(planetGameObjectId, gameObjectId);

                // Also pause all moons orbiting this planet so they cannot
                // collide with the ship/player or exit their AOI unexpectedly
                // while the player is on the surface.
                for (auto& moonPair : system.moons)
                {
                    // moonPair.first is the parent planet index; find which index this planet is.
                    // We match by iterating planets to find the index.
                    size_t planetIdx = 0u;
                    bool foundIdx = false;
                    for (size_t pi = 0u; pi < system.planets.size(); ++pi)
                    {
                        if (system.planets[pi].gameObjectId == planetGameObjectId)
                        {
                            planetIdx = pi;
                            foundIdx = true;
                            break;
                        }
                    }
                    if (false == foundIdx || moonPair.first != planetIdx)
                    {
                        continue;
                    }
                    if (false == moonPair.second.orbitalPaused)
                    {
                        moonPair.second.orbitalPaused = true;
                        GameObjectPtr moonGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(moonPair.second.gameObjectId);
                        if (nullptr != moonGo)
                        {
                            this->setPlanetDynamic(moonGo, false);
                        }
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Moon id=" + Ogre::StringConverter::toString(moonPair.second.gameObjectId) + " also paused while player is on parent planet.");
                    }
                }

                // Disable shadow casting on all distant bodies in one batched RenderCommand.
                // Previously this was one enqueue() per body (~20 calls), each triggering
                // a separate Hlms shadow-shader permutation lookup/compile on the render thread.
                // Bundling them into a single lambda eliminates that per-body overhead.
                {
                    std::vector<Ogre::MovableObject*> distantCasters;
                    distantCasters.reserve(32);
                    for (SolarSystem& sys : this->solarSystems)
                    {
                        for (OrbitalBody& otherPlanet : sys.planets)
                        {
                            if (otherPlanet.gameObjectId != planetGameObjectId)
                            {
                                GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(otherPlanet.gameObjectId);
                                if (nullptr != go)
                                {
                                    Ogre::MovableObject* movable = go->getMovableObject();
                                    if (nullptr != movable)
                                    {
                                        distantCasters.emplace_back(movable);
                                    }
                                }
                            }
                        }
                        for (auto& moonPair : sys.moons)
                        {
                            if (moonPair.second.gameObjectId != planetGameObjectId)
                            {
                                GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(moonPair.second.gameObjectId);
                                if (nullptr != go)
                                {
                                    Ogre::MovableObject* movable = go->getMovableObject();
                                    if (nullptr != movable)
                                    {
                                        distantCasters.emplace_back(movable);
                                    }
                                }
                            }
                        }
                    }
                    if (false == distantCasters.empty())
                    {
                        NOWA::GraphicsModule::RenderCommand cmd = [distantCasters]()
                        {
                            for (Ogre::MovableObject* movable : distantCasters)
                            {
                                movable->setCastShadows(false);
                            }
                        };
                        NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "UniversumComponent::pausePlanetOrbit::disableDistantShadows");
                    }
                }

                // Enable shadows for surface mode. The shadow far distance is the one of the scene (scene settings, e.g. 500 m), not the camera
                // far clip on the surface (Far Clip Surface, e.g. 5000 m): with 5000 m the first PSSM split reached ~87 m, a shadow texel was
                // ~10 cm wide and the shadows of grass, leaves and the player flickered on every tiny camera or sun movement.
                if (nullptr != this->cachedSunLight)
                {
                    Ogre::Light* light = this->cachedSunLight;
                    NOWA::GraphicsModule::RenderCommand cmd = [light]()
                    {
                        light->setCastShadows(true);
                        light->resetShadowFarDistance();
                    };
                    NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "UniversumComponent::pausePlanetOrbit::enableShadows");
                }

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[UniversumComponent] Orbital motion paused for planet id=" + Ogre::StringConverter::toString(planetGameObjectId) + " -- landing state=APPROACHING, bodyRadius=" + Ogre::StringConverter::toString(this->landingBodyRadius));
                return;
            }

            for (auto& moonPair : system.moons)
            {
                if (moonPair.second.gameObjectId != planetGameObjectId)
                {
                    continue;
                }

                OrbitalBody& moon = moonPair.second;
                moon.orbitalPaused = true;
                this->setupLandingState(moon, planetGameObjectId, moon.axialSpeed, playerGoId);

                // FIRST: Freeze the moon physics completely
                {
                    GameObjectPtr moonGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(planetGameObjectId);
                    if (nullptr != moonGo)
                    {
                        this->setPlanetDynamic(moonGo, false);
                    }
                }

                // SECOND: Now place the objects on the frozen moon coordinate baseline
                this->showSurfaceObjects(moon);
                this->callPlanetEnteredFunction(planetGameObjectId, gameObjectId);

                // Also pause the parent planet (and all sibling moons of this moon) so
                // they cannot collide with the frozen moon while the player is on its surface.
                const size_t parentIdx = moonPair.first;
                if (parentIdx < system.planets.size())
                {
                    OrbitalBody& parentPlanet = system.planets[parentIdx];
                    if (false == parentPlanet.orbitalPaused)
                    {
                        parentPlanet.orbitalPaused = true;
                        GameObjectPtr parentGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(parentPlanet.gameObjectId);
                        if (nullptr != parentGo)
                        {
                            this->setPlanetDynamic(parentGo, false);
                        }
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Parent planet id=" + Ogre::StringConverter::toString(parentPlanet.gameObjectId) + " also paused while player is on moon.");
                    }

                    // Pause all sibling moons of this parent as well
                    for (auto& siblingPair : system.moons)
                    {
                        if (siblingPair.first == parentIdx && siblingPair.second.gameObjectId != planetGameObjectId)
                        {
                            if (false == siblingPair.second.orbitalPaused)
                            {
                                siblingPair.second.orbitalPaused = true;
                                GameObjectPtr siblingGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(siblingPair.second.gameObjectId);
                                if (nullptr != siblingGo)
                                {
                                    this->setPlanetDynamic(siblingGo, false);
                                }
                                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Sibling moon id=" + Ogre::StringConverter::toString(siblingPair.second.gameObjectId) + " also paused while player is on moon.");
                            }
                        }
                    }
                }

                // Disable shadow casting on all distant bodies in one batched RenderCommand.
                {
                    std::vector<Ogre::MovableObject*> distantCasters;
                    distantCasters.reserve(32);
                    for (SolarSystem& sys : this->solarSystems)
                    {
                        for (OrbitalBody& otherPlanet : sys.planets)
                        {
                            GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(otherPlanet.gameObjectId);
                            if (nullptr != go)
                            {
                                Ogre::MovableObject* movable = go->getMovableObject();
                                if (nullptr != movable)
                                {
                                    distantCasters.emplace_back(movable);
                                }
                            }
                        }
                        for (auto& otherMoonPair : sys.moons)
                        {
                            if (otherMoonPair.second.gameObjectId != planetGameObjectId)
                            {
                                GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(otherMoonPair.second.gameObjectId);
                                if (nullptr != go)
                                {
                                    Ogre::MovableObject* movable = go->getMovableObject();
                                    if (nullptr != movable)
                                    {
                                        distantCasters.emplace_back(movable);
                                    }
                                }
                            }
                        }
                    }
                    if (false == distantCasters.empty())
                    {
                        NOWA::GraphicsModule::RenderCommand cmd = [distantCasters]()
                        {
                            for (Ogre::MovableObject* movable : distantCasters)
                            {
                                movable->setCastShadows(false);
                            }
                        };
                        NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "UniversumComponent::pausePlanetOrbit::disableDistantShadows");
                    }
                }

                // Enable shadows for surface mode. The shadow far distance is the one of the scene (scene settings, e.g. 500 m), not the camera
                // far clip on the surface (Far Clip Surface, e.g. 5000 m): with 5000 m the first PSSM split reached ~87 m, a shadow texel was
                // ~10 cm wide and the shadows of grass, leaves and the player flickered on every tiny camera or sun movement.
                if (nullptr != this->cachedSunLight)
                {
                    Ogre::Light* light = this->cachedSunLight;
                    NOWA::GraphicsModule::RenderCommand cmd = [light]()
                    {
                        light->setCastShadows(true);
                        light->resetShadowFarDistance();
                    };
                    NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "UniversumComponent::pausePlanetOrbit::enableShadows");
                }

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[UniversumComponent] Orbital motion paused for moon id=" + Ogre::StringConverter::toString(planetGameObjectId) + " -- landing state=APPROACHING, bodyRadius=" + Ogre::StringConverter::toString(this->landingBodyRadius));
                return;
            }
        }
    }

    void UniversumComponent::resumePlanetOrbit(unsigned long planetGameObjectId, unsigned long gameObjectId)
    {
        if (this->pendingResumeBodyId == planetGameObjectId)
        {
            this->pendingResumeBodyId = 0ul;
        }

        // Always reset landing state at the top regardless of which branch fires.
        if (true == this->landingInputLocked)
        {
            this->setPlayerInputLock(false);
            this->landingInputLocked = false;
        }
        this->landingState = LandingState::NONE;
        this->landedOnBodyId = 0ul;
        this->landingBodyRadius = 0.0f;
        this->landingFired = false;
        this->landingFitValid = false;
        this->shipLandedPoseValid = false;
        this->endLandingPassThrough();
        this->fakeLightElapsed = 0.0f;
        this->currentAmbientUpper = Ogre::Vector3(0.03f, 0.03f, 0.04f);
        this->currentAmbientLower = Ogre::Vector3(0.03f, 0.03f, 0.04f);

        {
            const unsigned long shipGOId = this->playerGameObjectId->getULong();
            if (0ul != shipGOId)
            {
                GameObjectPtr shipGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(shipGOId);
                if (nullptr != shipGo)
                {
                    auto actComp = NOWA::makeStrongPtr(shipGo->getComponent<PhysicsActiveComponent>());
                    if (nullptr != actComp)
                    {
                        actComp->removeCppContactCallback();
                    }
                }
            }
            this->landingContactActive = false;
            this->landingContactTimer = 0.0f;
        }

        // Restore shadow casting on all bodies in one batched RenderCommand.
        // Sun is kept in a separate command since it always stays false.
        {
            std::vector<Ogre::MovableObject*> restoreCasters;
            restoreCasters.reserve(32);
            std::vector<Ogre::MovableObject*> sunMovables;
            sunMovables.reserve(8);

            for (SolarSystem& sys : this->solarSystems)
            {
                for (OrbitalBody& planet : sys.planets)
                {
                    GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(planet.gameObjectId);
                    if (nullptr != go)
                    {
                        Ogre::MovableObject* movable = go->getMovableObject();
                        if (nullptr != movable)
                        {
                            restoreCasters.emplace_back(movable);
                        }
                    }
                }
                for (auto& moonPair : sys.moons)
                {
                    GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(moonPair.second.gameObjectId);
                    if (nullptr != go)
                    {
                        Ogre::MovableObject* movable = go->getMovableObject();
                        if (nullptr != movable)
                        {
                            restoreCasters.emplace_back(movable);
                        }
                    }
                }
                // Sun never casts shadows — collect separately
                {
                    GameObjectPtr sunGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(sys.sunId);
                    if (nullptr != sunGo)
                    {
                        Ogre::MovableObject* movable = sunGo->getMovableObject();
                        if (nullptr != movable)
                        {
                            sunMovables.emplace_back(movable);
                        }
                    }
                }
            }

            if (false == restoreCasters.empty())
            {
                NOWA::GraphicsModule::RenderCommand cmd = [restoreCasters]()
                {
                    for (Ogre::MovableObject* movable : restoreCasters)
                    {
                        movable->setCastShadows(true);
                    }
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "UniversumComponent::resumePlanetOrbit::restoreShadows");
            }

            if (false == sunMovables.empty())
            {
                NOWA::GraphicsModule::RenderCommand cmd = [sunMovables]()
                {
                    for (Ogre::MovableObject* movable : sunMovables)
                    {
                        movable->setCastShadows(false);
                    }
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "UniversumComponent::resumePlanetOrbit::sunNoCastShadows");
            }
        }

        // Disable shadows and reset far distance for space mode
        if (nullptr != this->cachedSunLight)
        {
            Ogre::Light* light = this->cachedSunLight;
            NOWA::GraphicsModule::RenderCommand cmd = [light]()
            {
                light->setCastShadows(false);
                light->setShadowFarDistance(0.0f); // 0 = use scene default / disabled
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "UniversumComponent::resumePlanetOrbit::disableShadows");
        }

        for (SolarSystem& system : this->solarSystems)
        {
            for (OrbitalBody& planet : system.planets)
            {
                if (planet.gameObjectId != planetGameObjectId)
                {
                    continue;
                }

                GameObjectPtr planetGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(planetGameObjectId);
                if (nullptr != planetGo)
                {
                    this->setPlanetDynamic(planetGo, true);
                }

                // The moons of this planet that were force-paused during the landing are released BEFORE teardownLandingState:
                // it sets playerOnSurface = "any body still paused". With the moon still flagged the player stayed "on the surface"
                // for good after leaving the planet, so the inverse free flight never started again (log 2026-12-16: moon resumed
                // after the teardown, no "Inverse free flight started"). They are placed on their orbit below, once the planet is.
                std::vector<OrbitalBody*> resumedMoons;
                size_t planetIdx = 0u;
                bool foundIdx = false;
                for (size_t pi = 0u; pi < system.planets.size(); ++pi)
                {
                    if (system.planets[pi].gameObjectId == planetGameObjectId)
                    {
                        planetIdx = pi;
                        foundIdx = true;
                        break;
                    }
                }
                if (true == foundIdx)
                {
                    for (auto& moonPair : system.moons)
                    {
                        if (moonPair.first == planetIdx && true == moonPair.second.orbitalPaused)
                        {
                            moonPair.second.orbitalPaused = false;
                            resumedMoons.push_back(&moonPair.second);
                        }
                    }
                }

                this->teardownLandingState(planetGameObjectId, gameObjectId, planet, true, system);

                GameObjectPtr sunGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(system.sunId);
                if (nullptr != sunGo)
                {
                    this->snapPlanetToOrbit(planet, this->getSunWorldPosition(system, sunGo));
                }

                // Resume all moons of this planet that were force-paused during landing.
                for (OrbitalBody* resumedMoon : resumedMoons)
                {
                    GameObjectPtr moonGo2 = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(resumedMoon->gameObjectId);
                    if (nullptr != moonGo2)
                    {
                        this->setPlanetDynamic(moonGo2, true);
                    }
                    this->snapMoonToOrbit(*resumedMoon, planet);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Moon id=" + Ogre::StringConverter::toString(resumedMoon->gameObjectId) + " resumed after player left parent planet.");
                }

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Orbital motion resumed for planet id=" + Ogre::StringConverter::toString(planetGameObjectId));
                return;
            }

            for (auto& moonPair : system.moons)
            {
                if (moonPair.second.gameObjectId != planetGameObjectId)
                {
                    continue;
                }

                OrbitalBody& moon = moonPair.second;
                const size_t parentIdx = moonPair.first;

                GameObjectPtr moonGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(planetGameObjectId);
                if (nullptr != moonGo)
                {
                    this->setPlanetDynamic(moonGo, true);
                }

                // Parent planet and sibling moons that were frozen for this moon are released BEFORE teardownLandingState,
                // otherwise playerOnSurface stays true ("any body still paused") and the free flight never starts again.
                bool parentWasPaused = false;
                std::vector<OrbitalBody*> resumedSiblings;
                if (parentIdx < system.planets.size())
                {
                    if (true == system.planets[parentIdx].orbitalPaused)
                    {
                        system.planets[parentIdx].orbitalPaused = false;
                        parentWasPaused = true;
                    }
                    for (auto& siblingPair : system.moons)
                    {
                        if (siblingPair.first == parentIdx && siblingPair.second.gameObjectId != planetGameObjectId && true == siblingPair.second.orbitalPaused)
                        {
                            siblingPair.second.orbitalPaused = false;
                            resumedSiblings.push_back(&siblingPair.second);
                        }
                    }
                }

                this->teardownLandingState(planetGameObjectId, gameObjectId, moon, true, system);

                if (parentIdx < system.planets.size())
                {
                    this->snapMoonToOrbit(moon, system.planets[parentIdx]);

                    // Resume the parent planet that was frozen when we landed on this moon.
                    OrbitalBody& parentPlanet = system.planets[parentIdx];
                    if (true == parentWasPaused)
                    {
                        GameObjectPtr parentGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(parentPlanet.gameObjectId);
                        if (nullptr != parentGo)
                        {
                            this->setPlanetDynamic(parentGo, true);
                        }
                        GameObjectPtr sunGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(system.sunId);
                        if (nullptr != sunGo)
                        {
                            this->snapPlanetToOrbit(parentPlanet, this->getSunWorldPosition(system, sunGo));
                        }
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Parent planet id=" + Ogre::StringConverter::toString(parentPlanet.gameObjectId) + " resumed after player left moon.");
                    }

                    // Resume sibling moons of this parent that were force-paused.
                    for (OrbitalBody* resumedSibling : resumedSiblings)
                    {
                        GameObjectPtr siblingGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(resumedSibling->gameObjectId);
                        if (nullptr != siblingGo)
                        {
                            this->setPlanetDynamic(siblingGo, true);
                        }
                        this->snapMoonToOrbit(*resumedSibling, parentPlanet);
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Sibling moon id=" + Ogre::StringConverter::toString(resumedSibling->gameObjectId) + " resumed after player left moon.");
                    }
                }

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Orbital motion resumed for moon id=" + Ogre::StringConverter::toString(planetGameObjectId));
                return;
            }
        }
    }

    // ---------------------------------------------------------------
    // update
    // ---------------------------------------------------------------
    void UniversumComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating)
        {
            return;
        }

        this->elapsedTime += dt;

        this->updateBodyNameOnClick(dt);

        // ---- Diagnostic: second log of the surface objects about one second after they were shown ----
        if (this->surfaceDiagFramesLeft > 0)
        {
            --this->surfaceDiagFramesLeft;
            if (0 == this->surfaceDiagFramesLeft)
            {
                for (SolarSystem& system : this->solarSystems)
                {
                    for (OrbitalBody& planet : system.planets)
                    {
                        if (planet.gameObjectId == this->surfaceDiagBodyId)
                        {
                            this->logSurfaceObjectsRenderState(planet, "1s later");
                        }
                    }
                    for (auto& moonPair : system.moons)
                    {
                        if (moonPair.second.gameObjectId == this->surfaceDiagBodyId)
                        {
                            this->logSurfaceObjectsRenderState(moonPair.second, "1s later");
                        }
                    }
                }
            }
        }

        // ---- Left a planet or moon: its orbit resumes once the player is clearly outside its area ----
        this->updatePendingOrbitResume();

        // ---- Inverse free flight: move the universe frame around the ship before the orbits are placed with it ----
        this->updateFreeFlight(dt);

        // ---- Walkable ship: parts follow the flight body while it flies near a planet, released when it stands still ----
        // (before the orbits: levelling the ship for the free flight turns the universe frame, the planets are placed with it below)
        this->updateShipParts();

        // ---- Orbital motion ----
        if (true == this->useMotion->getBool())
        {
            for (SolarSystem& system : this->solarSystems)
            {
                GameObjectPtr sunGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(system.sunId);
                if (nullptr == sunGo)
                {
                    continue;
                }
                // Orbits are computed in universe space and then placed into the world through the universe frame
                const Ogre::Vector3 sunPos = true == system.hasSunUniversePosition ? system.sunUniversePosition : this->worldToUniversePosition(sunGo->getPosition());

                for (OrbitalBody& planet : system.planets)
                {
                    if (true == planet.orbitalPaused)
                    {
                        continue;
                    }
                    GameObjectPtr planetGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(planet.gameObjectId);
                    if (nullptr == planetGo)
                    {
                        continue;
                    }
                    auto physComp = NOWA::makeStrongPtr(planetGo->getComponent<PhysicsArtifactComponent>());
                    if (nullptr == physComp)
                    {
                        continue;
                    }

                    planet.orbitalElapsed += dt;
                    planet.axialElapsed += dt;
                    float angle = planet.orbitalElapsed * planet.orbitalSpeed + planet.phaseOffset;
                    // Orbits are in the XZ plane only -- Y stays at sun level.
                    // The tilt term (sin * 0.1) was wrong: it caused a Y jump on the first
                    // update frame because the saved scene node Y=0 differed from the
                    // formula Y. Solar system ecliptic is XZ; inclination is not modelled.
                    const Ogre::Vector3 newUniversePos(sunPos.x + std::cos(angle) * planet.orbitalRadius, sunPos.y, sunPos.z + std::sin(angle) * planet.orbitalRadius);
                    const Ogre::Vector3 newPos = this->universeToWorldPosition(newUniversePos);
                    planet.currentPosition = newPos;
                    Ogre::Radian axialAngle(planet.axialElapsed * planet.axialSpeed);
                    const Ogre::Quaternion axialRot = this->universeToWorldOrientation(Ogre::Quaternion(axialAngle, Ogre::Vector3::UNIT_Y));
                    planet.currentOrientation = axialRot;
                    // Do set lots of positions without enqueue and wait, but use lock free queue without interpolation
                    physComp->setKinematicPositionOrientation(newPos, axialRot);

#if 0
                    // --- DEBUG: track Eri every frame ---
                    if (planet.gameObjectId == 2490287205)
                    {
                        Ogre::SceneNode* n = planetGo->getSceneNode();
                        Ogre::Vector3 nodePos = n->_getDerivedPositionUpdated();
                        Ogre::Quaternion nodeRot = n->_getDerivedOrientationUpdated();
                        Ogre::Vector3 physPos = physComp->getPosition();
                        Ogre::Quaternion physRot = physComp->getOrientation();

                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent][DEBUG update] Eri -- cachedPos=" + Ogre::StringConverter::toString(newPos) + " cachedRot=" + Ogre::StringConverter::toString(axialRot) +
                                                                                               " nodePos=" + Ogre::StringConverter::toString(nodePos) + " nodeRot=" + Ogre::StringConverter::toString(nodeRot) +
                                                                                               " physPos=" + Ogre::StringConverter::toString(physPos) + " physRot=" + Ogre::StringConverter::toString(physRot));
                    }
#endif
                }

                for (auto& moonPair : system.moons)
                {
                    const size_t parentIdx = moonPair.first;
                    OrbitalBody& moon = moonPair.second;

                    if (true == moon.orbitalPaused || parentIdx >= system.planets.size())
                    {
                        continue;
                    }
                    moon.orbitalElapsed += dt;
                    moon.axialElapsed += dt;
                    const Ogre::Vector3 parentPos = this->worldToUniversePosition(system.planets[parentIdx].currentPosition);
                    float angle = moon.orbitalElapsed * moon.orbitalSpeed + moon.phaseOffset;
                    // Orbits are in the XZ plane of the universe only -- Y stays at parent planet level.
                    const Ogre::Vector3 newUniversePos(parentPos.x + std::cos(angle) * moon.orbitalRadius, parentPos.y, parentPos.z + std::sin(angle) * moon.orbitalRadius);
                    const Ogre::Vector3 newPos = this->universeToWorldPosition(newUniversePos);
                    moon.currentPosition = newPos;

                    GameObjectPtr moonGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(moon.gameObjectId);
                    if (nullptr == moonGo)
                    {
                        continue;
                    }
                    auto physComp = NOWA::makeStrongPtr(moonGo->getComponent<PhysicsArtifactComponent>());
                    if (nullptr == physComp)
                    {
                        continue;
                    }
                    Ogre::Radian axialAngle(moon.axialElapsed * moon.axialSpeed);
                    const Ogre::Quaternion axialRot = this->universeToWorldOrientation(Ogre::Quaternion(axialAngle, Ogre::Vector3::UNIT_Y));
                    moon.currentOrientation = axialRot;
                    // Do set lots of positions without enqueue and wait, but use lock free queue without interpolation
                    physComp->setKinematicPositionOrientation(newPos, axialRot);
                }
            }
        }

        this->updateLandingStateMachine(dt);

        // ---- Far-clip adaptation (space only) ----
        if (false == this->playerOnSurface)
        {
            const unsigned long playerGOId = this->playerGameObjectId->getULong();
            const unsigned long cameraGOId = this->cameraGameObjectId->getULong();
            if (0ul != playerGOId && 0ul != cameraGOId)
            {
                GameObjectPtr playerGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(playerGOId);
                GameObjectPtr cameraGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(cameraGOId);
                if (nullptr != playerGo && nullptr != cameraGo)
                {
                    Ogre::Vector3 playerPos = playerGo->getPosition();
                    float nearestSurface = std::numeric_limits<float>::max();

                    for (const unsigned long ownedId : this->ownedGameObjectIds)
                    {
                        GameObjectPtr ownedGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(ownedId);
                        if (nullptr == ownedGo)
                        {
                            continue;
                        }
                        auto terraComp = NOWA::makeStrongPtr(ownedGo->getComponent<PlanetTerraComponent>());
                        if (nullptr != terraComp)
                        {
                            float dist = (playerPos - ownedGo->getPosition()).length() - terraComp->getRadius();
                            if (dist < nearestSurface)
                            {
                                nearestSurface = dist;
                            }
                        }
                    }

                    const float surfaceThreshold = 50.0f;
                    float targetFarClip = (nearestSurface < surfaceThreshold) ? this->farClipSurface->getReal() : this->farClipSpace->getReal();
                    this->currentFarClip = this->currentFarClip + (targetFarClip - this->currentFarClip) * dt * this->farClipTransitionSpeed->getReal();
                }
            }
        }

        // ---- Sun light steering ----
        if (nullptr == this->cachedSunLight || 0ul == this->cameraGameObjectId->getULong())
        {
            this->logCloudShellState((nullptr == this->cachedSunLight) ? "not updated: no sun light (atmosphere and clouds are not steered)" : "not updated: Camera GameObject Id is 0 (atmosphere and clouds are not steered)");
            return;
        }

        GameObjectPtr cameraGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->cameraGameObjectId->getULong());
        if (nullptr == cameraGo)
        {
            this->logCloudShellState("not updated: camera game object " + Ogre::StringConverter::toString(this->cameraGameObjectId->getULong()) + " not found");
            return;
        }

        Ogre::Vector3 camPos = cameraGo->getPosition();

        // Find nearest solar system by actual sun GO position.
        float nearestDist = std::numeric_limits<float>::max();
        SolarSystem* nearestSystem = nullptr;
        for (SolarSystem& system : this->solarSystems)
        {
            GameObjectPtr testSun = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(system.sunId);
            if (nullptr == testSun)
            {
                continue;
            }
            float dist = (this->getSunWorldPosition(system, testSun) - camPos).length();
            if (dist < nearestDist)
            {
                nearestDist = dist;
                nearestSystem = &system;
            }
        }
        if (nullptr == nearestSystem)
        {
            this->logCloudShellState("not updated: no solar system with a sun game object");
            return;
        }

        GameObjectPtr sunGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(nearestSystem->sunId);
        if (nullptr == sunGo)
        {
            this->logCloudShellState("not updated: sun game object of the nearest solar system not found");
            return;
        }

        const Ogre::Vector3 sunPos = this->getSunWorldPosition(*nearestSystem, sunGo);

        // Resolve ship GO once -- used for both playerActuallyOnSurface and shipPos.
        GameObjectPtr shipGo;
        {
            const unsigned long shipGoId = this->playerGameObjectId->getULong();
            if (0ul != shipGoId)
            {
                shipGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(shipGoId);
            }
        }

        // playerActuallyOnSurface: ship (not camera) must be within 20 units of surface.
        bool playerActuallyOnSurface = false;

        Ogre::Real targetSurfaceBlend = 0.0f;

        if (true == this->playerOnSurface && this->landingBodyRadius > 0.0f && nullptr != shipGo)
        {
            float distToSurface = (shipGo->getPosition() - this->landingBodyCentre).length() - this->landingBodyRadius;

            targetSurfaceBlend = 1.0f - Ogre::Math::Clamp(distToSurface / 50.0f, 0.0f, 1.0f);
        }

        // smooth transition using your helper
        this->surfaceBlend = MathHelper::getInstance()->lowPassFilter(targetSurfaceBlend, this->surfaceBlend, dt * 3.0f);

        if (true == this->playerOnSurface && this->landingBodyRadius > 0.0f && nullptr != shipGo)
        {
            float distToSurface = (shipGo->getPosition() - this->landingBodyCentre).length() - this->landingBodyRadius;
            playerActuallyOnSurface = (distToSurface <= 20.0f);
        }

        // Light color: lerped further below towards the space colour or the surface colour (sunrise/sunset tint)

        // Power lerp only in space/approach mode.
        if (this->surfaceBlend < 0.5f)
        {
            if (true == this->firstLightFrame)
            {
                this->currentLightPower = nearestSystem->sunLightPower;
                this->firstLightFrame = false;
            }
            else
            {
                this->currentLightPower = this->currentLightPower + (nearestSystem->sunLightPower - this->currentLightPower) * dt * 0.5f;
            }
        }

        Ogre::Vector3 dir;
        Ogre::Vector3 ambientUpper = Ogre::Vector3(0.03f, 0.03f, 0.04f);
        Ogre::Vector3 ambientLower = Ogre::Vector3(0.03f, 0.03f, 0.04f);
        Ogre::Real spacePower = this->currentLightPower;
        Ogre::Real surfacePower = this->currentLightPower;

        Ogre::Real finalLightPower = MathHelper::getInstance()->lowPassFilter(spacePower * (1.0f - this->surfaceBlend) + surfacePower * this->surfaceBlend, this->currentLightPower, dt * 5.0f);

        // ------------------------------
        // SURFACE BLEND (already computed earlier)
        // ------------------------------

        const Ogre::Real blend = this->surfaceBlend;

        // ------------------------------
        // SPACE MODE BASE
        // ------------------------------
        const Ogre::Vector3 spaceAmbUpper(0.03f, 0.03f, 0.04f);
        const Ogre::Vector3 spaceAmbLower(0.03f, 0.03f, 0.04f);

        // ------------------------------
        // SURFACE MODE COMPUTATION
        // ------------------------------
        Ogre::Vector3 surfaceDir;
        Ogre::Vector3 surfaceAmbUpper;
        Ogre::Vector3 surfaceAmbLower;

        // ---- surface logic (your existing code) ----
        this->fakeLightElapsed += dt;

        Ogre::Vector3 baseDir = (this->landingBodyCentre - sunPos).normalisedCopy();

        // Day/night: the light turns around the SPIN axis of the planet (before it turned around the planet->sun axis, which is the light
        // direction itself: nothing moved, the sun stood still). The planet spins positive around its axis, so the sun moves the other way.
        Ogre::Radian fakeAngle(-this->fakeLightElapsed * this->fakeLightAxialSpeed);
        Ogre::Quaternion fakeRot(fakeAngle, this->landingSpinAxis);

        surfaceDir = fakeRot * baseDir;

        if (surfaceDir.squaredLength() < 1e-6f)
        {
            surfaceDir = Ogre::Vector3::UNIT_Y;
        }

        const Ogre::Vector3 shipPos = (nullptr != shipGo) ? shipGo->getPosition() : this->landingBodyCentre;

        const Ogre::Vector3 surfaceNormal = (shipPos - this->landingBodyCentre).normalisedCopy();

        const float sunElevation = surfaceNormal.dotProduct(-surfaceDir.normalisedCopy());

        float dayFactor = Ogre::Math::Clamp((sunElevation + 0.15f) / 0.30f, 0.0f, 1.0f);
        dayFactor = dayFactor * dayFactor * (3.0f - 2.0f * dayFactor);

        // Per planet values (ProceduralPlanetComponent): sky colour for the ambient, sunset tint, night brightness
        Ogre::Vector3 atmosphereColor(0.22f, 0.48f, 1.0f);
        Ogre::Vector3 sunsetColor(1.0f, 0.45f, 0.18f);
        Ogre::Real nightBrightness = 0.15f;
        bool hasAtmosphere = false;
        // Inside a cave (PlanetCaveComponent): sun and ambient are taken away by this amount
        Ogre::Real caveShelter = 0.0f;
        {
            GameObjectPtr landedBodyGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->landedOnBodyId);
            if (nullptr != landedBodyGo)
            {
                auto planetTerraComp = NOWA::makeStrongPtr(landedBodyGo->getComponent<PlanetTerraComponent>());
                if (nullptr != planetTerraComp)
                {
                    caveShelter = Ogre::Math::Clamp(planetTerraComp->getCaveShelter(), 0.0f, 1.0f);
                }
                auto proceduralPlanetComp = NOWA::makeStrongPtr(landedBodyGo->getComponent<ProceduralPlanetComponent>());
                if (nullptr != proceduralPlanetComp)
                {
                    hasAtmosphere = proceduralPlanetComp->getAtmosphereEnabled();
                    atmosphereColor = proceduralPlanetComp->getAtmosphereColor();
                    sunsetColor = proceduralPlanetComp->getSunsetColor();
                    nightBrightness = proceduralPlanetComp->getNightBrightness();
                }
            }
        }

        // Night: darker but playable (the character and the ships have lights). Faint sky coloured light from above.
        const Ogre::Vector3 nightUpper = Ogre::Vector3(0.02f, 0.02f, 0.035f) + atmosphereColor * (0.25f * nightBrightness);
        const Ogre::Vector3 nightLower = nightUpper * 0.4f;

        // Day: sun colour plus the sky colour from above (with atmosphere), ground bounce below
        Ogre::Vector3 dayUpper = nearestSystem->sunLightColor * 0.4f;
        Ogre::Vector3 dayLower = nearestSystem->sunLightColor * 0.15f;
        if (true == hasAtmosphere)
        {
            dayUpper = nearestSystem->sunLightColor * 0.2f + atmosphereColor * 0.3f;
        }

        surfaceAmbUpper = nightUpper + (dayUpper - nightUpper) * dayFactor;
        surfaceAmbLower = nightLower + (dayLower - nightLower) * dayFactor;

        surfacePower = nearestSystem->sunLightPower * dayFactor;

        // Sunrise / sunset: the sun light takes the sunset tint while it is low (only with atmosphere: no air, no reddening)
        Ogre::Vector3 surfaceLightColor = nearestSystem->sunLightColor;
        if (true == hasAtmosphere)
        {
            Ogre::Real lowSun = 1.0f - Ogre::Math::Clamp(sunElevation / 0.35f, 0.0f, 1.0f);
            lowSun = lowSun * lowSun * (3.0f - 2.0f * lowSun);
            const Ogre::Vector3 tinted = nearestSystem->sunLightColor * sunsetColor;
            surfaceLightColor = nearestSystem->sunLightColor + (tinted - nearestSystem->sunLightColor) * lowSun;
            // The ambient of dusk takes a little of the sunset colour as well
            surfaceAmbUpper += sunsetColor * (0.08f * lowSun * dayFactor);
        }
        // Cave: the sun does not reach in (the cave mesh casts no shadow), the ambient sinks to a faint rest of the night light
        if (caveShelter > 0.0f)
        {
            const Ogre::Vector3 caveAmbient = nightUpper * 0.25f;
            surfacePower *= 1.0f - caveShelter;
            surfaceAmbUpper = surfaceAmbUpper + (caveAmbient - surfaceAmbUpper) * caveShelter;
            surfaceAmbLower = surfaceAmbLower + (caveAmbient * 0.5f - surfaceAmbLower) * caveShelter;
        }
        // Space colour <-> surface colour (the lerp above ran towards the plain sun colour)
        const Ogre::Vector3 targetLightColor = nearestSystem->sunLightColor * (1.0f - this->surfaceBlend) + surfaceLightColor * this->surfaceBlend;
        this->currentLightColor = MathHelper::getInstance()->lowPassFilter(targetLightColor, this->currentLightColor, dt * 2.0f);

        // ------------------------------
        // BLEND SPACE <-> SURFACE
        // ------------------------------

        // direction blend (important: prevents lighting snap). Both normalised: (camPos - sunPos) is thousands of metres long and outweighed
        // the unit surface direction during the whole blend.
        dir = (camPos - sunPos).normalisedCopy() * (1.0f - blend) + surfaceDir.normalisedCopy() * blend;

        // ambient blend
        Ogre::Vector3 targetUpper = spaceAmbUpper * (1.0f - blend) + surfaceAmbUpper * blend;

        Ogre::Vector3 targetLower = spaceAmbLower * (1.0f - blend) + surfaceAmbLower * blend;

        // smooth final result (low-pass filter = stabilizer)
        this->currentAmbientUpper = MathHelper::getInstance()->lowPassFilter(targetUpper, this->currentAmbientUpper, dt * 3.0f);

        this->currentAmbientLower = MathHelper::getInstance()->lowPassFilter(targetLower, this->currentAmbientLower, dt * 3.0f);

        // light power smoothing
        this->currentLightPower = MathHelper::getInstance()->lowPassFilter(surfacePower, this->currentLightPower, dt * 2.0f);

        finalLightPower = this->currentLightPower;
        ambientUpper = this->currentAmbientUpper;
        ambientLower = this->currentAmbientLower;

        if (dir.squaredLength() <= 0.0f)
        {
            return;
        }

        dir.normalise();

        // Phase 2: sky of the nearest planet with atmosphere, lit by the same (faked) sun direction.
        // Atmosphere, haze and clouds are drawn for the camera that renders: its real position, not the position of the camera game object
        // (a camera behavior may move the rendering camera away from it).
        Ogre::Vector3 renderCameraPosition = camPos;
        Ogre::Camera* activeCamera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        if (nullptr != activeCamera)
        {
            renderCameraPosition = activeCamera->getDerivedPosition();
        }
        this->diagCameraGameObjectPosition = camPos;
        this->updatePlanetAtmosphere(renderCameraPosition, -dir, dt);

        // The light follows the sun on every frame, like the AtmosphereComponent does. Steps (formerly 0.25 degree) made all shadows jump at once
        // every second or so, which looked like flickering. A continuous, very slow turn only lets the shadow edges crawl unnoticeably.
        // Shimmering when the camera turns is handled by the stable PSSM splits (WorkspaceBaseComponent 'Shadow Stable Splits').
        const Ogre::Vector3 lightDirection = dir;

        Ogre::Light* light = this->cachedSunLight;
        Ogre::Vector3 color = this->currentLightColor;
        float power = finalLightPower;
        Ogre::Vector3 ambUpper = ambientUpper;
        Ogre::Vector3 ambLower = ambientLower;

        // Totally expensive and does freeze for half second the scene
        auto closureFunction = [light, dir, lightDirection, color, power, ambUpper, ambLower](Ogre::Real)
        {
            light->setDirection(lightDirection);
            light->setDiffuseColour(color.x, color.y, color.z);
            light->setPowerScale(power);
            light->_getManager()->setAmbientLight(Ogre::ColourValue(ambUpper.x, ambUpper.y, ambUpper.z), Ogre::ColourValue(ambLower.x, ambLower.y, ambLower.z), -dir, 1.0f,
                0xffffffff); // must match pre-warm value exactly
        };

        Ogre::String closureId = this->gameObjectPtr->getName() + "::sunLight";
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(closureId, closureFunction, false);
    }

    // =========================================================================
    //  actualizeValue
    // =========================================================================

    void UniversumComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (UniversumComponent::AttrRandomSeed() == attribute->getName())
        {
            this->setRandomSeed(attribute->getUInt());
        }
        else if (UniversumComponent::AttrSolarSystemCount() == attribute->getName())
        {
            this->setSolarSystemCount(attribute->getUInt());
        }
        else if (UniversumComponent::AttrSolarSystemDistanceMin() == attribute->getName())
        {
            this->setSolarSystemDistanceMin(attribute->getReal());
        }
        else if (UniversumComponent::AttrSolarSystemDistanceMax() == attribute->getName())
        {
            this->setSolarSystemDistanceMax(attribute->getReal());
        }
        else if (UniversumComponent::AttrPlanetsPerSystemMin() == attribute->getName())
        {
            this->setPlanetsPerSystemMin(attribute->getUInt());
        }
        else if (UniversumComponent::AttrPlanetsPerSystemMax() == attribute->getName())
        {
            this->setPlanetsPerSystemMax(attribute->getUInt());
        }
        else if (UniversumComponent::AttrUseMoons() == attribute->getName())
        {
            this->setUseMoons(attribute->getBool());
        }
        else if (UniversumComponent::AttrMoonsPerPlanetMin() == attribute->getName())
        {
            this->setMoonsPerPlanetMin(attribute->getUInt());
        }
        else if (UniversumComponent::AttrMoonsPerPlanetMax() == attribute->getName())
        {
            this->setMoonsPerPlanetMax(attribute->getUInt());
        }
        else if (UniversumComponent::AttrUseMotion() == attribute->getName())
        {
            this->setUseMotion(attribute->getBool());
        }
        else if (UniversumComponent::AttrUseOcean() == attribute->getName())
        {
            this->setUseOcean(attribute->getBool());
        }
        else if (UniversumComponent::AttrOceanProbability() == attribute->getName())
        {
            this->setOceanProbability(attribute->getReal());
        }
        else if (UniversumComponent::AttrSunRadius() == attribute->getName())
        {
            this->setSunRadius(attribute->getReal());
        }
        else if (UniversumComponent::AttrPlanetRadiusMin() == attribute->getName())
        {
            this->setPlanetRadiusMin(attribute->getReal());
        }
        else if (UniversumComponent::AttrPlanetRadiusMax() == attribute->getName())
        {
            this->setPlanetRadiusMax(attribute->getReal());
        }
        else if (UniversumComponent::AttrMoonRadius() == attribute->getName())
        {
            this->setMoonRadius(attribute->getReal());
        }
        else if (UniversumComponent::AttrOrbitalDistanceMin() == attribute->getName())
        {
            this->setOrbitalDistanceMin(attribute->getReal());
        }
        else if (UniversumComponent::AttrOrbitalDistanceMax() == attribute->getName())
        {
            this->setOrbitalDistanceMax(attribute->getReal());
        }
        else if (UniversumComponent::AttrMoonOrbitalDistanceMin() == attribute->getName())
        {
            this->setMoonOrbitalDistanceMin(attribute->getReal());
        }
        else if (UniversumComponent::AttrMoonOrbitalDistanceMax() == attribute->getName())
        {
            this->setMoonOrbitalDistanceMax(attribute->getReal());
        }
        else if (UniversumComponent::AttrOrbitalSpeedMin() == attribute->getName())
        {
            this->setOrbitalSpeedMin(attribute->getReal());
        }
        else if (UniversumComponent::AttrOrbitalSpeedMax() == attribute->getName())
        {
            this->setOrbitalSpeedMax(attribute->getReal());
        }
        else if (UniversumComponent::AttrAxialSpeedMin() == attribute->getName())
        {
            this->setAxialSpeedMin(attribute->getReal());
        }
        else if (UniversumComponent::AttrAxialSpeedMax() == attribute->getName())
        {
            this->setAxialSpeedMax(attribute->getReal());
        }
        else if (UniversumComponent::AttrPlayerGameObjectId() == attribute->getName())
        {
            this->setPlayerGameObjectId(attribute->getULong());
        }
        else if (UniversumComponent::AttrCameraGameObjectId() == attribute->getName())
        {
            this->setCameraGameObjectId(attribute->getULong());
        }
        else if (UniversumComponent::AttrSunLightGameObjectId() == attribute->getName())
        {
            this->setSunLightGameObjectId(attribute->getULong());
        }
        else if (UniversumComponent::AttrFarClipSpace() == attribute->getName())
        {
            this->setFarClipSpace(attribute->getReal());
        }
        else if (UniversumComponent::AttrFarClipSurface() == attribute->getName())
        {
            this->setFarClipSurface(attribute->getReal());
        }
        else if (UniversumComponent::AttrFarClipTransitionSpeed() == attribute->getName())
        {
            this->setFarClipTransitionSpeed(attribute->getReal());
        }
        else if (UniversumComponent::AttrScale() == attribute->getName())
        {
            this->setScale(attribute->getReal());
        }
        else if (UniversumComponent::AttrAutoPauseOrbit() == attribute->getName())
        {
            this->setAutoPauseOrbit(attribute->getBool());
        }
        else if (UniversumComponent::AttrLandingCategories() == attribute->getName())
        {
            this->setLandingCategories(attribute->getString());
        }
        else if (UniversumComponent::AttrInverseFreeFlight() == attribute->getName())
        {
            this->setInverseFreeFlight(attribute->getBool());
        }
    }

    // =========================================================================
    //  executeAction -- Generate button
    // =========================================================================

    bool UniversumComponent::executeAction(const Ogre::String& actionId, NOWA::Variant* attribute)
    {
        if (UniversumComponent::ActionGenerate() == actionId)
        {
            this->generateUniverse();
        }
        return true;
    }

    // =========================================================================
    //  writeXML
    // =========================================================================

    void UniversumComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2=uint, 6=real, 7=string, 12=bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = nullptr;

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Random Seed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->randomSeed->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Solar System Count"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->solarSystemCount->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Solar System Distance Min"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->solarSystemDistanceMin->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Solar System Distance Max"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->solarSystemDistanceMax->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Planets Per System Min"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->planetsPerSystemMin->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Planets Per System Max"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->planetsPerSystemMax->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Use Moons"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useMoons->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Moons Per Planet Min"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->moonsPerPlanetMin->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Moons Per Planet Max"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->moonsPerPlanetMax->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Use Motion"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useMotion->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Use Ocean"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useOcean->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Ocean Probability"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->oceanProbability->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Sun Radius"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->sunRadius->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Planet Radius Min"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->planetRadiusMin->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Planet Radius Max"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->planetRadiusMax->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Moon Radius"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->moonRadius->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Orbital Distance Min"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->orbitalDistanceMin->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Orbital Distance Max"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->orbitalDistanceMax->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Moon Orbital Distance Min"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->moonOrbitalDistanceMin->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Moon Orbital Distance Max"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->moonOrbitalDistanceMax->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Orbital Speed Min"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->orbitalSpeedMin->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Orbital Speed Max"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->orbitalSpeedMax->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Axial Speed Min"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->axialSpeedMin->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Axial Speed Max"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->axialSpeedMax->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Player GameObject Id"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->playerGameObjectId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Camera GameObject Id"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->cameraGameObjectId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Sun Light GameObject Id"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->sunLightGameObjectId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Far Clip Space"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->farClipSpace->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Far Clip Surface"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->farClipSurface->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Far Clip Transition Speed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->farClipTransitionSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Scale"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->scale->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Auto Pause Orbit On Surface"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->autoPauseOrbit->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Landing Categories"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->landingCategories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Inverse Free Flight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->inverseFreeFlight->getBool())));
        propertiesXML->append_node(propertyXML);

        // ---- Save solar systems so scene reload restores orbital motion --------

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Saved System Count"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, static_cast<unsigned int>(this->solarSystems.size()))));
        propertiesXML->append_node(propertyXML);

        for (size_t si = 0u; si < this->solarSystems.size(); ++si)
        {
            const SolarSystem& sys = this->solarSystems[si];
            const Ogre::String sp = "Sys" + Ogre::StringConverter::toString(static_cast<unsigned int>(si)) + "_";

            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
            propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((sp + "SunId").c_str())));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, sys.sunId)));
            propertiesXML->append_node(propertyXML);

            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
            propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((sp + "LightColor").c_str())));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, sys.sunLightColor)));
            propertiesXML->append_node(propertyXML);

            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
            propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((sp + "LightPower").c_str())));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, sys.sunLightPower)));
            propertiesXML->append_node(propertyXML);

            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
            propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((sp + "PlanetCount").c_str())));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, static_cast<unsigned int>(sys.planets.size()))));
            propertiesXML->append_node(propertyXML);

            for (size_t pi = 0u; pi < sys.planets.size(); ++pi)
            {
                const OrbitalBody& p = sys.planets[pi];
                const Ogre::String pp = sp + "P" + Ogre::StringConverter::toString(static_cast<unsigned int>(pi)) + "_";

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((pp + "Id").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, p.gameObjectId)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((pp + "OrbR").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, p.orbitalRadius)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((pp + "OrbS").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, p.orbitalSpeed)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((pp + "OrbT").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, p.orbitalTilt)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((pp + "Phase").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, p.phaseOffset)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((pp + "AxS").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, p.axialSpeed)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((pp + "Grav").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, p.gravityStrength)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((pp + "OrbEl").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, p.orbitalElapsed)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((pp + "Paused").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, p.orbitalPaused)));
                propertiesXML->append_node(propertyXML);
            }

            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
            propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((sp + "MoonCount").c_str())));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, static_cast<unsigned int>(sys.moons.size()))));
            propertiesXML->append_node(propertyXML);

            for (size_t mi = 0u; mi < sys.moons.size(); ++mi)
            {
                const Ogre::String mp = sp + "M" + Ogre::StringConverter::toString(static_cast<unsigned int>(mi)) + "_";

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((mp + "Parent").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, static_cast<unsigned int>(sys.moons[mi].first))));
                propertiesXML->append_node(propertyXML);

                const OrbitalBody& m = sys.moons[mi].second;

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((mp + "Id").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, m.gameObjectId)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((mp + "OrbR").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, m.orbitalRadius)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((mp + "OrbS").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, m.orbitalSpeed)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((mp + "OrbT").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, m.orbitalTilt)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((mp + "Phase").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, m.phaseOffset)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((mp + "AxS").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, m.axialSpeed)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((mp + "Grav").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, m.gravityStrength)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((mp + "OrbEl").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, m.orbitalElapsed)));
                propertiesXML->append_node(propertyXML);

                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
                propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string((mp + "Paused").c_str())));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, m.orbitalPaused)));
                propertiesXML->append_node(propertyXML);
            }
        }

        // Save owned GO ids so destroyUniverse can find them for .ptd file management.
        Ogre::String ownedIds;
        for (size_t i = 0u; i < this->ownedGameObjectIds.size(); ++i)
        {
            if (i > 0u)
            {
                ownedIds += ",";
            }
            ownedIds += Ogre::StringConverter::toString(this->ownedGameObjectIds[i]);
        }

        // Save landing state so on scene reload the player resumes landed on the
        // correct planet -- onEnter never fires when the ship starts already inside the AOI.
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LandingState"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, static_cast<unsigned int>(this->landingState))));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LandedBodyId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->landedOnBodyId)));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Owned GO Ids"));
        propertyXML->append_attribute(doc.allocate_attribute("data", doc.allocate_string(ownedIds.c_str())));
        propertiesXML->append_node(propertyXML);
    }

    // =========================================================================
    //  clone
    // =========================================================================

    GameObjectCompPtr UniversumComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        // UniversumComponent owns a procedural solar system with dozens of generated
        // GameObjects, observers, and runtime state. Cloning it would duplicate all of
        // that into the same scene which makes no sense. Return nullptr to prevent it.
        return nullptr;
    }

    // =========================================================================
    //  getClassName / getParentClassName
    // =========================================================================

    Ogre::String UniversumComponent::getClassName(void) const
    {
        return "UniversumComponent";
    }

    Ogre::String UniversumComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    // =========================================================================
    //  Universe generation
    // =========================================================================

    // =========================================================================
    //  buildTexturePools
    //
    //  Scans the "TerrainTextures" resource group for files matching *_d.* (diffuse).
    //  Categorises by name fragment:
    //    contains "sun"  -> sunTextures
    //    contains "moon" -> moonTextures
    //    everything else -> planetTextures
    //
    //  Pattern mirrors the particle scanning code: openResource is not needed;
    //  findResourceNames returns the filename list directly.
    // =========================================================================

    // =========================================================================
    //  computeGravity
    //
    //  Surface gravity scales with planet radius via the shell theorem approximation:
    //    g = g_ref * (radius / ref_radius)
    //  Reference: 50m planet = 19.8 m/s^2 (feels like heavy Earth).
    //  Moon (5m) -> ~2 m/s^2 (floaty). Large planet (300m) -> ~120 m/s^2 (crushing).
    //  Clamped to [2, 150] so extremes stay playable.
    // =========================================================================

    float UniversumComponent::computeGravity(float radius) const
    {
        const float refRadius = 50.0f;
        const float refGravity = 19.8f;
        float g = refGravity * (radius / refRadius);
        return std::max(2.0f, std::min(150.0f, g));
    }

    // =========================================================================
    //  pausePlanetOrbit / resumePlanetOrbit
    //  Called by AreaOfInterestComponent Lua callbacks.
    // =========================================================================

    void UniversumComponent::setPlanetDynamic(GameObjectPtr goPtr, bool isDynamic)
    {
        if (nullptr == goPtr)
        {
            return;
        }
        // Primary GO setDynamic updates only the primary movableObject (the GO's own item).
        goPtr->setDynamic(isDynamic);

        // PlanetTerraComponent, PlanetOceanComponent, and PlanetSunComponent each own a
        // separate Ogre::Item. All items on a SceneNode MUST share the same static state
        // or Ogre asserts. Call setDynamic() on each sub-component explicitly.
        auto terraComp = NOWA::makeStrongPtr(goPtr->getComponent<PlanetTerraComponent>());
        if (nullptr != terraComp)
        {
            terraComp->setDynamic(isDynamic);
        }

        auto oceanComp = NOWA::makeStrongPtr(goPtr->getComponent<PlanetOceanComponent>());
        if (nullptr != oceanComp)
        {
            oceanComp->setDynamic(isDynamic);
        }

        auto sunComp = NOWA::makeStrongPtr(goPtr->getComponent<PlanetSunComponent>());
        if (nullptr != sunComp)
        {
            sunComp->setDynamic(isDynamic);
        }

        auto physComp = NOWA::makeStrongPtr(goPtr->getComponent<PhysicsArtifactComponent>());
        if (nullptr != physComp)
        {
            physComp->getBody()->setSleep(!isDynamic);
        }
    }

    // =========================================================================
    //  deriveNormalTextureName
    //
    //  Given a diffuse texture filename (e.g. "adesert_mntn2_d.jpg"), returns
    //  the matching normal map name ("adesert_mntn2_n.dds") if it exists in the
    //  provided pool. Returns empty string if no match is found.
    //
    //  Convention: replace "_d." with "_n." and change extension to ".dds".
    //  This matches the TerrainTextures naming scheme throughout.
    // =========================================================================

    static Ogre::String deriveNormalTextureName(const Ogre::String& diffuseName, const std::vector<Ogre::String>& normalPool)
    {
        const size_t pos = diffuseName.find("_d.");
        if (Ogre::String::npos == pos)
        {
            return "";
        }
        // Replace "_d.<ext>" with "_n.dds"
        const Ogre::String baseName = diffuseName.substr(0u, pos);
        const Ogre::String candidate = baseName + "_n.dds";

        // Check if it exists in the pool (case-sensitive -- filenames are lowercase)
        for (const Ogre::String& n : normalPool)
        {
            if (n == candidate)
            {
                return candidate;
            }
        }
        return "";
    }

    // =========================================================================
    //  Surface object management
    // =========================================================================

    void UniversumComponent::registerAndHideSurfaceObjects(void)
    {
        // Clear any previous surface object lists on all bodies.
        for (SolarSystem& system : this->solarSystems)
        {
            for (OrbitalBody& planet : system.planets)
            {
                planet.surfaceObjects.clear();
            }
            for (auto& moonPair : system.moons)
            {
                moonPair.second.surfaceObjects.clear();
            }
        }

        // Scan ALL GameObjects in the scene for PlanetSurfaceComponent.
        auto allGOs = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();
        for (auto& goPair : *allGOs)
        {
            auto surfComp = NOWA::makeStrongPtr(goPair.second->getComponent<PlanetSurfaceComponent>());
            if (nullptr == surfComp)
            {
                continue;
            }
            const unsigned long targetId = surfComp->getTargetPlanetId();
            if (0ul == targetId)
            {
                continue;
            }

            // Find the OrbitalBody with this id and register the surface object.
            bool registered = false;
            for (SolarSystem& system : this->solarSystems)
            {
                if (true == registered)
                {
                    break;
                }
                for (OrbitalBody& planet : system.planets)
                {
                    if (planet.gameObjectId == targetId)
                    {
                        GameObjectPtr planetGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(targetId);
                        if (nullptr != planetGo)
                        {
                            SurfaceObject so;
                            so.gameObjectId = goPair.second->getId();

                            // Use the physical SceneNode positions
                            Ogre::SceneNode* surfNode = goPair.second->getSceneNode();
                            Ogre::SceneNode* planetNode = planetGo->getSceneNode();

                            so.savedWorldPosition = surfNode->_getDerivedPositionUpdated();
                            so.savedWorldOrientation = surfNode->_getDerivedOrientationUpdated();

                            Ogre::Quaternion planetRot = planetNode->_getDerivedOrientationUpdated();
                            Ogre::Vector3 planetPos = planetNode->_getDerivedPositionUpdated();

                            Ogre::Vector3 worldOffset = so.savedWorldPosition - planetPos;
                            so.localPosition = planetRot.Inverse() * worldOffset;
                            so.localOrientation = planetRot.Inverse() * so.savedWorldOrientation;
                            if (true == this->bShowDebugData)
                            {
                                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] registerAndHideSurfaceObjects\n"
                                                                                                    "  gameObjectId: " +
                                                                                                        Ogre::StringConverter::toString(so.gameObjectId) +
                                                                                                        "\n"
                                                                                                        "  savedWorldPosition: " +
                                                                                                        Ogre::StringConverter::toString(so.savedWorldPosition) +
                                                                                                        "\n"
                                                                                                        "  savedWorldOrientation: " +
                                                                                                        Ogre::StringConverter::toString(so.savedWorldOrientation) +
                                                                                                        "\n"
                                                                                                        "  planetRotation: " +
                                                                                                        Ogre::StringConverter::toString(planetRot) +
                                                                                                        "\n"
                                                                                                        "  planetPosition: " +
                                                                                                        Ogre::StringConverter::toString(planetPos) +
                                                                                                        "\n"
                                                                                                        "  worldOffset: " +
                                                                                                        Ogre::StringConverter::toString(worldOffset) +
                                                                                                        "\n"
                                                                                                        "  localPosition: " +
                                                                                                        Ogre::StringConverter::toString(so.localPosition) +
                                                                                                        "\n"
                                                                                                        "  localOrientation: " +
                                                                                                        Ogre::StringConverter::toString(so.localOrientation));
                            }

                            planet.surfaceObjects.push_back(so);
                            registered = true;
                        }
                        break;
                    }
                }
                if (true == registered)
                {
                    break;
                }
                for (auto& moonPair : system.moons)
                {
                    if (moonPair.second.gameObjectId == targetId)
                    {
                        GameObjectPtr moonGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(targetId);
                        if (nullptr != moonGo)
                        {
                            SurfaceObject so;
                            so.gameObjectId = goPair.second->getId();
                            so.savedWorldPosition = goPair.second->getPosition();
                            so.savedWorldOrientation = goPair.second->getOrientation();

                            Ogre::Quaternion moonRot = moonGo->getOrientation();
                            Ogre::Vector3 moonPos = moonGo->getPosition();
                            Ogre::Vector3 worldOffset = so.savedWorldPosition - moonPos;
                            so.localPosition = moonRot.Inverse() * worldOffset;
                            so.localOrientation = moonRot.Inverse() * so.savedWorldOrientation;

                            moonPair.second.surfaceObjects.push_back(so);
                            registered = true;
                        }
                        break;
                    }
                }
            }
        }

        // Hide and disable physics for every body's now-COMPLETE surfaceObjects
        // list, exactly once per body - not once per object registered onto it.
        // Calling hideSurfaceObjects(body) once per object (as before) re-ran it
        // over every already-registered object each time, re-capturing
        // bWasVisible from whatever the PREVIOUS call had already set it to
        // (false), silently corrupting it for every object except the last one
        // registered on that body.
        for (SolarSystem& system : this->solarSystems)
        {
            for (OrbitalBody& planet : system.planets)
            {
                if (false == planet.surfaceObjects.empty())
                {
                    this->hideSurfaceObjects(planet);
                }
            }
            for (auto& moonPair : system.moons)
            {
                if (false == moonPair.second.surfaceObjects.empty())
                {
                    this->hideSurfaceObjects(moonPair.second);
                }
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Surface objects registered and hidden.");
    }

    void UniversumComponent::unregisterSurfaceObjects(void)
    {
        for (SolarSystem& system : this->solarSystems)
        {
            for (OrbitalBody& planet : system.planets)
            {
                planet.surfaceObjects.clear();
            }
            for (auto& moonPair : system.moons)
            {
                moonPair.second.surfaceObjects.clear();
            }
        }
    }

    void UniversumComponent::showSurfaceObjects(OrbitalBody& body)
    {
        GameObjectPtr hostGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(body.gameObjectId);
        if (nullptr == hostGo)
        {
            return;
        }

        // Use the authoritative CPU-side transform that update() last sent to physics,
        // not the SceneNode's derived transform -- setKinematicPositionOrientation()
        // goes through a lock-free queue without interpolation, so the SceneNode can
        // still be a frame (or a fraction of a degree of axial rotation) behind
        // body.currentOrientation at the exact moment pausePlanetOrbit() fires mid-flight.
        // Reading the stale node caused surface objects (e.g. the dungeon) to be placed
        // using an orientation slightly older than the planet's true current spin,
        // clipping them into the terrain.
        const Ogre::Vector3 hostPos = body.currentPosition;
        const Ogre::Quaternion hostRot = body.currentOrientation;

        // Onto the LOD ground that is rendered while simulating (the objects were placed on the editor mesh)
        this->computeSurfaceGroundShift(body);

        std::vector<unsigned long> movedGameObjectIds;
        movedGameObjectIds.reserve(body.surfaceObjects.size());

        for (SurfaceObject& so : body.surfaceObjects)
        {
            GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(so.gameObjectId);
            if (nullptr == go)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] showSurfaceObjects: GameObject not found id=" + Ogre::StringConverter::toString(so.gameObjectId));
                continue;
            }

            // 1. Position remains perfectly relative to the planetary center point
            Ogre::Vector3 worldPos = hostPos + (hostRot * (so.localPosition + so.groundShift));

            // 2. Isolate the orientation so it rotates perfectly alongside the planet
            Ogre::Quaternion worldRot = hostRot * so.localOrientation;

            if (true == this->bShowDebugData)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] Restoring SurfaceObject\n"
                                                                                    "  gameObjectId: " +
                                                                                        Ogre::StringConverter::toString(so.gameObjectId) +
                                                                                        "\n"
                                                                                        "  storedLocalPosition: " +
                                                                                        Ogre::StringConverter::toString(so.localPosition) +
                                                                                        "\n"
                                                                                        "  storedLocalOrientation: " +
                                                                                        Ogre::StringConverter::toString(so.localOrientation) +
                                                                                        "\n"
                                                                                        "  hostPosition: " +
                                                                                        Ogre::StringConverter::toString(hostPos) +
                                                                                        "\n"
                                                                                        "  hostRotation: " +
                                                                                        Ogre::StringConverter::toString(hostRot) +
                                                                                        "\n"
                                                                                        "  calculatedWorldPosition: " +
                                                                                        Ogre::StringConverter::toString(worldPos) +
                                                                                        "\n"
                                                                                        "  calculatedWorldOrientation: " +
                                                                                        Ogre::StringConverter::toString(worldRot));
            }

            // A game object with 'HideOnConnect' (e.g. an invisible collision helper like the Minerva stair ramp) stays hidden while the
            // simulation runs; restoreAllSurfaceObjects() gives it its configured visibility back for the editor.
            go->setVisible(so.bWasVisible && false == go->getHideOnConnect());
            go->restoreComponentActivationStates(so.componentActivationStates);
            so.hidden = false;

            // The released flight body of the ship stays out of the Newton world, even if its physics was active when it was hidden
            if (so.gameObjectId == this->shipFlightGameObjectId && false == this->shipPartsAttached)
            {
                this->setShipFlightBodyInWorld(go.get(), false);
            }

            // A node that still owns an active interpolation slot of the GraphicsModule (moved via updateNode*/teleportNode* before: physics move callback,
            // editor gizmo or undo sync) gets that buffered OLD transform re-applied by updateAllTransforms() every frame. setNodeTransform/setNodePosition
            // do not touch the buffer, so the object jumped straight back to where it was before the planet orbited away: physics and the game object
            // position were correct (collision, minimap), the mesh was rendered far away. The slot is released, the next updateNode* acquires a new one.
            NOWA::GraphicsModule::getInstance()->removeTrackedNode(go->getSceneNode());

            auto physComp = NOWA::makeStrongPtr(go->getComponent<PhysicsComponent>());
            if (nullptr != physComp)
            {
                NOWA::GraphicsModule::getInstance()->setNodeTransform(go->getSceneNode(), worldPos, worldRot, Ogre::Vector3::UNIT_SCALE, true);

                physComp->setPosition(worldPos);
                physComp->setOrientation(worldRot);
                if (nullptr != physComp->getBody())
                {
                    physComp->setActivated(true);

                    physComp->setPosition(worldPos);
                    physComp->setOrientation(worldRot);
                }
            }
            else
            {
                go->setAttributePosition(worldPos);
                go->setAttributeOrientation(worldRot);
            }
            movedGameObjectIds.push_back(so.gameObjectId);
        }

        // Static surface objects (e.g. the Minerva parts) stayed invisible: their node was moved, but Ogre kept the old transform and culling bounds
        this->notifyStaticNodesDirty(movedGameObjectIds);

        this->logSurfaceObjectsRenderState(body, "shown");
        this->surfaceDiagBodyId = body.gameObjectId;
        this->surfaceDiagFramesLeft = 120;
    }

    void UniversumComponent::hideSurfaceObjects(OrbitalBody& body)
    {
        for (SurfaceObject& so : body.surfaceObjects)
        {
            GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(so.gameObjectId);
            if (nullptr == go)
            {
                continue;
            }

            // Already hidden: keep the states captured by the first hide
            if (true == so.hidden)
            {
                continue;
            }
            so.hidden = true;

            so.bWasVisible = go->isVisible();

            // Snapshot per-component activation state BEFORE deactivating anything,
            // so showSurfaceObjects()/restoreAllSurfaceObjects() can restore each
            // component to whatever activation state it individually had, not just
            // a single blanket flag for the whole GameObject.
            so.componentActivationStates = go->captureComponentActivationStates();

            go->setVisible(false);
            go->setActivated(false);

            // Force physics to sleep so it doesn't affect the world while hidden.
            auto physComp = NOWA::makeStrongPtr(go->getComponent<PhysicsComponent>());
            if (nullptr != physComp && nullptr != physComp->getBody())
            {
                physComp->setActivated(false);
            }
        }
    }

    void UniversumComponent::restoreAllSurfaceObjects(void)
    {
        std::vector<unsigned long> movedGameObjectIds;

        for (SolarSystem& system : this->solarSystems)
        {
            for (OrbitalBody& planet : system.planets)
            {
                for (const SurfaceObject& so : planet.surfaceObjects)
                {
                    GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(so.gameObjectId);
                    if (nullptr == go)
                    {
                        continue;
                    }
                    go->setVisible(so.bWasVisible);
                    go->restoreComponentActivationStates(so.componentActivationStates);
                    // Same as showSurfaceObjects: a stale interpolation slot would put the node back every frame
                    NOWA::GraphicsModule::getInstance()->removeTrackedNode(go->getSceneNode());
                    auto physComp = NOWA::makeStrongPtr(go->getComponent<PhysicsComponent>());
                    if (nullptr != physComp)
                    {
                        physComp->setPosition(so.savedWorldPosition);
                        physComp->setOrientation(so.savedWorldOrientation);
                        if (nullptr != physComp->getBody())
                        {
                            // physComp->setActivated(true);
                        }
                    }
                    else
                    {
                        go->setAttributePosition(so.savedWorldPosition);
                        go->setAttributeOrientation(so.savedWorldOrientation);
                    }
                    movedGameObjectIds.push_back(so.gameObjectId);
                }
                planet.surfaceObjects.clear();
            }
            for (auto& moonPair : system.moons)
            {
                for (const SurfaceObject& so : moonPair.second.surfaceObjects)
                {
                    GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(so.gameObjectId);
                    if (nullptr == go)
                    {
                        continue;
                    }
                    go->setVisible(so.bWasVisible);
                    go->restoreComponentActivationStates(so.componentActivationStates);
                    // Same as showSurfaceObjects: a stale interpolation slot would put the node back every frame
                    NOWA::GraphicsModule::getInstance()->removeTrackedNode(go->getSceneNode());
                    auto physComp = NOWA::makeStrongPtr(go->getComponent<PhysicsComponent>());
                    if (nullptr != physComp)
                    {
                        physComp->setPosition(so.savedWorldPosition);
                        physComp->setOrientation(so.savedWorldOrientation);
                        if (nullptr != physComp->getBody())
                        {
                            physComp->setActivated(true);
                        }
                    }
                    else
                    {
                        go->setAttributePosition(so.savedWorldPosition);
                        go->setAttributeOrientation(so.savedWorldOrientation);
                    }
                    movedGameObjectIds.push_back(so.gameObjectId);
                }
                moonPair.second.surfaceObjects.clear();
            }
        }

        if (false == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying())
        {
            this->notifyStaticNodesDirty(movedGameObjectIds);
        }
    }

    void UniversumComponent::notifyStaticNodesDirty(const std::vector<unsigned long>& gameObjectIds)
    {
        std::vector<Ogre::SceneNode*> sceneNodes;
        sceneNodes.reserve(gameObjectIds.size());
        for (const unsigned long gameObjectId : gameObjectIds)
        {
            GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(gameObjectId);
            if (nullptr != go && nullptr != go->getSceneNode())
            {
                sceneNodes.push_back(go->getSceneNode());
            }
        }

        if (true == sceneNodes.empty())
        {
            return;
        }

        // Enqueued after the node transforms of the caller (commands run in order), so Ogre takes the new transforms
        NOWA::GraphicsModule::RenderCommand renderCommand = [sceneNodes]()
        {
            for (Ogre::SceneNode* sceneNode : sceneNodes)
            {
                if (true == sceneNode->isStatic() && nullptr != sceneNode->getCreator())
                {
                    sceneNode->getCreator()->notifyStaticDirty(sceneNode);
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "UniversumComponent::notifyStaticNodesDirty");
    }

    void UniversumComponent::computeSurfaceGroundShift(OrbitalBody& body)
    {
        bool anyMissing = false;
        for (const SurfaceObject& so : body.surfaceObjects)
        {
            if (false == so.groundShiftComputed)
            {
                anyMissing = true;
                break;
            }
        }
        if (false == anyMissing)
        {
            return;
        }

        GameObjectPtr bodyGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(body.gameObjectId);
        if (nullptr == bodyGo)
        {
            return;
        }
        auto planetTerraCompPtr = NOWA::makeStrongPtr(bodyGo->getComponent<PlanetTerraComponent>());
        if (nullptr == planetTerraCompPtr || false == planetTerraCompPtr->isLodActive())
        {
            // No LOD terrain: the editor mesh is rendered, the objects stand where they were placed
            return;
        }

        // Parts of one ship / building group are at most a few dozen metres apart, separate places on a planet much further
        const Ogre::Real clusterDistance = 60.0f;
        // Groups with at least this many objects (ships, buildings) are turned upright (radial) when they are tilted more than uprightMinAngle.
        // Single objects (characters, rocks, trees) keep their orientation.
        const size_t uprightMinObjects = 10;
        const Ogre::Radian uprightMinAngle = Ogre::Degree(2.0f);
        const Ogre::Radian uprightMaxAngle = Ogre::Degree(45.0f);

        const size_t count = body.surfaceObjects.size();

        // Height of every object above the editor ground (64x64 mesh it was placed on), at its ORIGINAL place. It keeps at least this clearance
        // above the LOD ground that is rendered while simulating.
        std::vector<Ogre::Real> clearance(count, 0.0f);
        std::vector<bool> hasClearance(count, false);
        for (size_t i = 0; i < count; ++i)
        {
            const SurfaceObject& so = body.surfaceObjects[i];
            if (true == so.groundShiftComputed)
            {
                continue;
            }
            Ogre::Vector3 editorGround = Ogre::Vector3::ZERO;
            if (true == planetTerraCompPtr->sampleEditorSurfaceLocal(so.localPosition, editorGround))
            {
                clearance[i] = std::max(so.localPosition.length() - editorGround.length(), 0.0f);
                hasClearance[i] = true;
            }
        }

        // Clusters (union find over the objects that still need a shift)
        std::vector<size_t> parent(count);
        for (size_t i = 0; i < count; ++i)
        {
            parent[i] = i;
        }
        auto findRoot = [&parent](size_t i) -> size_t
        {
            while (parent[i] != i)
            {
                parent[i] = parent[parent[i]];
                i = parent[i];
            }
            return i;
        };
        for (size_t i = 0; i < count; ++i)
        {
            if (true == body.surfaceObjects[i].groundShiftComputed)
            {
                continue;
            }
            for (size_t j = i + 1; j < count; ++j)
            {
                if (true == body.surfaceObjects[j].groundShiftComputed)
                {
                    continue;
                }
                if (body.surfaceObjects[i].localPosition.squaredDistance(body.surfaceObjects[j].localPosition) < clusterDistance * clusterDistance)
                {
                    const size_t rootI = findRoot(i);
                    const size_t rootJ = findRoot(j);
                    if (rootI != rootJ)
                    {
                        parent[rootJ] = rootI;
                    }
                }
            }
        }

        std::map<size_t, Ogre::Vector3> clusterCentre;
        std::map<size_t, unsigned int> clusterCount;
        for (size_t i = 0; i < count; ++i)
        {
            if (true == body.surfaceObjects[i].groundShiftComputed)
            {
                continue;
            }
            const size_t root = findRoot(i);
            // Ogre::Vector3 has no initialising default constructor: insert with zero first
            auto centreIt = clusterCentre.emplace(root, Ogre::Vector3::ZERO).first;
            centreIt->second += body.surfaceObjects[i].localPosition;
            ++clusterCount[root];
        }
        for (auto& centre : clusterCentre)
        {
            centre.second /= static_cast<Ogre::Real>(clusterCount[centre.first]);
        }

        // Upright: the up axis of the object nearest to the cluster centre (for a ship the hull / a room, origin = ship origin) is turned onto the
        // radial direction, the whole cluster rigidly around that object (planet-local space, the planet centre is the origin)
        for (const auto& centre : clusterCentre)
        {
            if (clusterCount[centre.first] < uprightMinObjects)
            {
                continue;
            }
            size_t reference = centre.first;
            Ogre::Real bestDistance = std::numeric_limits<Ogre::Real>::max();
            for (size_t i = 0; i < count; ++i)
            {
                if (false == body.surfaceObjects[i].groundShiftComputed && findRoot(i) == centre.first)
                {
                    const Ogre::Real distance = body.surfaceObjects[i].localPosition.squaredDistance(centre.second);
                    if (distance < bestDistance)
                    {
                        bestDistance = distance;
                        reference = i;
                    }
                }
            }

            const Ogre::Vector3 pivot = body.surfaceObjects[reference].localPosition;
            const Ogre::Vector3 up = body.surfaceObjects[reference].localOrientation * Ogre::Vector3::UNIT_Y;
            const Ogre::Vector3 radial = pivot.normalisedCopy();
            const Ogre::Radian tilt = up.angleBetween(radial);
            if (tilt < uprightMinAngle || tilt > uprightMaxAngle)
            {
                continue;
            }

            const Ogre::Quaternion uprightRotation = up.getRotationTo(radial);
            for (size_t i = 0; i < count; ++i)
            {
                SurfaceObject& so = body.surfaceObjects[i];
                if (false == so.groundShiftComputed && findRoot(i) == centre.first)
                {
                    so.localPosition = pivot + uprightRotation * (so.localPosition - pivot);
                    so.localOrientation = uprightRotation * so.localOrientation;
                }
            }

            GameObjectPtr referenceGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(body.surfaceObjects[reference].gameObjectId);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[UniversumComponent] Surface cluster around '" + (nullptr != referenceGo ? referenceGo->getName() : Ogre::String("?")) + "' objects=" +
                                                                                  Ogre::StringConverter::toString(clusterCount[centre.first]) + " turned upright by " + Ogre::StringConverter::toString(Ogre::Degree(tilt).valueDegrees()) + " deg");
        }

        // Per object: how far it must go up so that it is as high above the LOD ground as it was above the editor ground (at the new place, after the upright).
        // Per cluster the largest value (no part closer to the ground than placed), along the radial direction of the cluster centre (rigid).
        std::map<size_t, Ogre::Real> clusterMaxDelta;
        for (size_t i = 0; i < count; ++i)
        {
            const SurfaceObject& so = body.surfaceObjects[i];
            if (true == so.groundShiftComputed || false == hasClearance[i])
            {
                continue;
            }
            Ogre::Vector3 lodGround = Ogre::Vector3::ZERO;
            Ogre::Vector3 lodNormal = Ogre::Vector3::UNIT_Y;
            if (false == planetTerraCompPtr->sampleSurfaceLocal(so.localPosition, lodGround, lodNormal))
            {
                continue;
            }
            const Ogre::Real delta = lodGround.length() + clearance[i] - so.localPosition.length();
            const size_t root = findRoot(i);
            auto it = clusterMaxDelta.find(root);
            if (it == clusterMaxDelta.end() || delta > it->second)
            {
                clusterMaxDelta[root] = delta;
            }
        }

        for (size_t i = 0; i < count; ++i)
        {
            SurfaceObject& so = body.surfaceObjects[i];
            if (true == so.groundShiftComputed)
            {
                continue;
            }
            const size_t root = findRoot(i);
            auto it = clusterMaxDelta.find(root);
            if (it != clusterMaxDelta.end())
            {
                so.groundShift = clusterCentre[root].normalisedCopy() * it->second;
            }
            so.groundShiftComputed = true;
        }

        for (const auto& cluster : clusterMaxDelta)
        {
            GameObjectPtr firstGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(body.surfaceObjects[cluster.first].gameObjectId);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Surface cluster '" + (nullptr != firstGo ? firstGo->getName() : Ogre::String("?")) +
                                                                                   "' objects=" + Ogre::StringConverter::toString(clusterCount[cluster.first]) + " moved onto LOD ground by " + Ogre::StringConverter::toString(cluster.second) + " m");
        }
    }

    void UniversumComponent::logSurfaceObjectsRenderState(const OrbitalBody& body, const Ogre::String& tag)
    {
        struct DiagEntry
        {
            Ogre::String name;
            Ogre::SceneNode* sceneNode = nullptr;
            Ogre::MovableObject* movableObject = nullptr;
            Ogre::Vector3 targetPosition = Ogre::Vector3::ZERO;
            Ogre::Vector3 attributePosition = Ogre::Vector3::ZERO;
            bool visibleAttribute = true;
            bool hidden = false;
            bool hasGround = false;
            Ogre::Real aboveGround = 0.0f; // Distance of the object origin above the LOD terrain that is rendered while simulating (negative = under ground)
        };

        // The LOD terrain (only while simulating) is not the 64x64 mesh the object was placed on in the editor: check whether the object ends up under it
        PlanetTerraComponent* planetTerraComponent = nullptr;
        GameObjectPtr bodyGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(body.gameObjectId);
        if (nullptr != bodyGo)
        {
            auto planetTerraCompPtr = NOWA::makeStrongPtr(bodyGo->getComponent<PlanetTerraComponent>());
            if (nullptr != planetTerraCompPtr && true == planetTerraCompPtr->isLodActive())
            {
                planetTerraComponent = planetTerraCompPtr.get();
            }
        }

        std::vector<DiagEntry> entries;
        entries.reserve(body.surfaceObjects.size());
        for (const SurfaceObject& so : body.surfaceObjects)
        {
            GameObjectPtr go = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(so.gameObjectId);
            if (nullptr == go || nullptr == go->getSceneNode())
            {
                continue;
            }
            DiagEntry entry;
            entry.name = go->getName();
            entry.sceneNode = go->getSceneNode();
            entry.movableObject = go->getMovableObject();
            const Ogre::Vector3 shiftedLocalPosition = so.localPosition + so.groundShift;
            entry.targetPosition = body.currentPosition + (body.currentOrientation * shiftedLocalPosition);
            entry.attributePosition = go->getPosition();
            entry.visibleAttribute = go->isVisible();
            entry.hidden = so.hidden;
            if (nullptr != planetTerraComponent)
            {
                Ogre::Vector3 groundLocalPosition = Ogre::Vector3::ZERO;
                Ogre::Vector3 groundLocalNormal = Ogre::Vector3::UNIT_Y;
                if (true == planetTerraComponent->sampleSurfaceLocal(shiftedLocalPosition, groundLocalPosition, groundLocalNormal))
                {
                    entry.hasGround = true;
                    entry.aboveGround = shiftedLocalPosition.length() - groundLocalPosition.length();
                }
            }
            entries.push_back(entry);
        }

        if (true == entries.empty())
        {
            return;
        }

        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        const Ogre::Vector3 bodyCentre = body.currentPosition;
        const unsigned long bodyId = body.gameObjectId;

        // Read on the render thread: only there the node and the culling data are what Ogre really renders. Cached getters only (no *Updated), so the
        // log shows exactly what the culling sees and changes nothing.
        NOWA::GraphicsModule::RenderCommand renderCommand = [entries, camera, bodyCentre, bodyId, tag]()
        {
            Ogre::Vector3 cameraPosition = Ogre::Vector3::ZERO;
            if (nullptr != camera)
            {
                cameraPosition = camera->getDerivedPosition();
            }
            const Ogre::Real cameraRadius = (cameraPosition - bodyCentre).length();

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SURFACE-DIAG] " + tag + " body id=" + Ogre::StringConverter::toString(bodyId) + " objects=" + Ogre::StringConverter::toString(entries.size()) +
                                                                                    " camera=" + Ogre::StringConverter::toString(cameraPosition) + " cameraRadius=" + Ogre::StringConverter::toString(cameraRadius));

            unsigned int nodeOffCount = 0;
            unsigned int aabbOffCount = 0;
            unsigned int invisibleCount = 0;
            unsigned int underGroundCount = 0;
            for (const DiagEntry& entry : entries)
            {
                if (true == entry.hasGround && entry.aboveGround < -1.0f)
                {
                    ++underGroundCount;
                }

                const Ogre::Vector3 nodePosition = entry.sceneNode->getPosition();
                const Ogre::Real nodeError = (nodePosition - entry.targetPosition).length();

                Ogre::String movableText = "no movable";
                bool aabbOff = false;
                bool invisible = false;
                if (nullptr != entry.movableObject)
                {
                    const Ogre::Aabb worldAabb = entry.movableObject->getWorldAabb();
                    const Ogre::Real aabbError = (worldAabb.mCenter - entry.targetPosition).length();
                    aabbOff = aabbError > worldAabb.getRadius() + 1.0f;
                    invisible = false == entry.movableObject->isVisible();
                    movableText = "visible=" + Ogre::StringConverter::toString(entry.movableObject->isVisible()) + " getVisible=" + Ogre::StringConverter::toString(entry.movableObject->getVisible()) +
                                  " flags=" + Ogre::StringConverter::toString(entry.movableObject->getVisibilityFlags()) + " static=" + Ogre::StringConverter::toString(entry.movableObject->isStatic()) +
                                  " renderDist=" + Ogre::StringConverter::toString(entry.movableObject->getRenderingDistance()) + " aabbCentre=" + Ogre::StringConverter::toString(worldAabb.mCenter) +
                                  " aabbRadius=" + Ogre::StringConverter::toString(worldAabb.getRadius()) + " aabbError=" + Ogre::StringConverter::toString(aabbError) +
                                  " queue=" + Ogre::StringConverter::toString(static_cast<int>(entry.movableObject->getRenderQueueGroup()));
                }

                if (nodeError > 1.0f)
                {
                    ++nodeOffCount;
                }
                if (true == aabbOff)
                {
                    ++aabbOffCount;
                }
                if (true == invisible)
                {
                    ++invisibleCount;
                }

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[SURFACE-DIAG]   " + entry.name + " hidden=" + Ogre::StringConverter::toString(entry.hidden) + " visibleAttr=" + Ogre::StringConverter::toString(entry.visibleAttribute) +
                        " nodeStatic=" + Ogre::StringConverter::toString(entry.sceneNode->isStatic()) + " parent=" + (nullptr != entry.sceneNode->getParent() ? entry.sceneNode->getParent()->getName() : Ogre::String("none")) +
                        " target=" + Ogre::StringConverter::toString(entry.targetPosition) + " node=" + Ogre::StringConverter::toString(nodePosition) + " nodeError=" + Ogre::StringConverter::toString(nodeError) +
                        " attrError=" + Ogre::StringConverter::toString((entry.attributePosition - entry.targetPosition).length()) + " heightOverCamera=" + Ogre::StringConverter::toString((entry.targetPosition - bodyCentre).length() - cameraRadius) +
                        " aboveLodGround=" + (true == entry.hasGround ? Ogre::StringConverter::toString(entry.aboveGround) : Ogre::String("n/a")) + " cameraDist=" + Ogre::StringConverter::toString((entry.targetPosition - cameraPosition).length()) +
                        " " + movableText);
            }

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SURFACE-DIAG] " + tag + " summary: nodeNotAtTarget=" + Ogre::StringConverter::toString(nodeOffCount) +
                                                                                    " aabbNotAtTarget=" + Ogre::StringConverter::toString(aabbOffCount) + " movableInvisible=" + Ogre::StringConverter::toString(invisibleCount) +
                                                                                    " underLodGround=" + Ogre::StringConverter::toString(underGroundCount) + " of " + Ogre::StringConverter::toString(entries.size()));
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "UniversumComponent::logSurfaceObjectsRenderState");
    }

    void UniversumComponent::buildTexturePools(void)
    {
        this->sunTextures.clear();
        this->moonTextures.clear();
        this->planetTextures.clear();
        this->sunNormalTextures.clear();
        this->moonNormalTextures.clear();
        this->planetNormalTextures.clear();

        const Ogre::String resourceGroup = "TerrainTextures";

        Ogre::ResourceGroupManager& rgm = Ogre::ResourceGroupManager::getSingleton();

        if (false == rgm.resourceGroupExists(resourceGroup))
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Resource group '" + resourceGroup + "' not found -- texture pools empty.");
            return;
        }

        Ogre::StringVectorPtr allFiles = rgm.findResourceNames(resourceGroup, "*");

        for (const Ogre::String& filename : *allFiles)
        {
            Ogre::String lower = filename;
            Ogre::StringUtil::toLowerCase(lower);

            // Diffuse: _d. files
            if (Ogre::String::npos != filename.find("_d."))
            {
                if (Ogre::String::npos != lower.find("sun"))
                {
                    this->sunTextures.push_back(filename);
                }
                else if (Ogre::String::npos != lower.find("moon"))
                {
                    this->moonTextures.push_back(filename);
                }
                else
                {
                    this->planetTextures.push_back(filename);
                }
            }
            // Normal: _n. files
            else if (Ogre::String::npos != filename.find("_n."))
            {
                if (Ogre::String::npos != lower.find("sun"))
                {
                    this->sunNormalTextures.push_back(filename);
                }
                else if (Ogre::String::npos != lower.find("moon"))
                {
                    this->moonNormalTextures.push_back(filename);
                }
                else
                {
                    this->planetNormalTextures.push_back(filename);
                }
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[UniversumComponent] Texture pools -- "
            "sun diffuse: " +
                Ogre::StringConverter::toString(static_cast<unsigned int>(this->sunTextures.size())) + " sun normal: " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->sunNormalTextures.size())) +
                " | moon diffuse: " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->moonTextures.size())) + " moon normal: " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->moonNormalTextures.size())) +
                " | planet diffuse: " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->planetTextures.size())) + " planet normal: " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->planetNormalTextures.size())));
    }

    void UniversumComponent::destroyUniverse(void)
    {
        this->reset();

        if (nullptr != this->landingRayQuery)
        {
            this->gameObjectPtr->getSceneManager()->destroyQuery(this->landingRayQuery);
            this->landingRayQuery = nullptr;
        }

        // Now destroy all owned game objects.
        for (const unsigned long id : this->ownedGameObjectIds)
        {
            AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObject(id);
        }
        this->ownedGameObjectIds.clear();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Universe destroyed.");
    }

    void UniversumComponent::generateUniverse(void)
    {
        this->destroyUniverse();

        std::mt19937 rng(static_cast<unsigned int>(this->randomSeed->getUInt()));

        this->buildTexturePools();

        const float scaleFactor = std::pow(10.0f, this->scale->getReal());

        const unsigned int systemCount = this->solarSystemCount->getUInt();

        const float distMin = this->solarSystemDistanceMin->getReal();
        const float distMax = this->solarSystemDistanceMax->getReal();
        const float scaledDistMin = distMin * scaleFactor;
        const float scaledDistMax = distMax * scaleFactor;

        for (unsigned int s = 0u; s < systemCount; ++s)
        {
            float progress = (systemCount > 1u) ? static_cast<float>(s) / static_cast<float>(systemCount - 1u) : 1.0f;
            Ogre::String progressText = "Generating Universe: " + Ogre::StringConverter::toString(static_cast<int>(progress * 100.0f)) + "%";

            // Always consume both RNG values so the sequence for s>0 is deterministic.
            float angle = static_cast<float>(s) * 2.399f;
            float radDist = this->randFloat(rng, scaledDistMin, scaledDistMax) * static_cast<float>(s);
            float yVar = this->randFloat(rng, -distMin * 0.1f, distMin * 0.1f);

            Ogre::Vector3 systemPos;
            if (0u == s)
            {
                // First solar system sits at the scene origin so the player
                // spawns inside it. Subsequent systems spiral outward.
                systemPos = Ogre::Vector3::ZERO;
            }
            else
            {
                systemPos = Ogre::Vector3(std::cos(angle) * radDist, yVar, std::sin(angle) * radDist);
            }

            this->generateSolarSystem(s, systemPos, scaleFactor, rng);
        }

        const float approxMaxDist = this->orbitalDistanceMax->getReal() * scaleFactor;
        const float suggestedSpeed = std::max(10.0f, approxMaxDist * 0.1f);

        boost::shared_ptr<EventDataFeedback> speedEvent(boost::make_shared<EventDataFeedback>(true, "[UNIVERSUM_CAMSPEED:" + Ogre::StringConverter::toString(suggestedSpeed) + "]"));
        AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(speedEvent);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Universe generated: " + Ogre::StringConverter::toString(systemCount) + " solar system(s), " +
                                                                               Ogre::StringConverter::toString(static_cast<unsigned int>(this->ownedGameObjectIds.size())) +
                                                                               " bodies."
                                                                               " Suggested camera speed: " +
                                                                               Ogre::StringConverter::toString(suggestedSpeed));
    }

    void UniversumComponent::generateSolarSystem(size_t systemIndex, const Ogre::Vector3& systemPosition, float scaleFactor, std::mt19937& rng)
    {
        SolarSystem system;
        system.position = systemPosition;

        // Pick a random star type -- this drives the directional light color when
        // the camera is in this solar system.
        static const Ogre::Vector3 sunColors[] = {
            Ogre::Vector3(1.0f, 0.95f, 0.80f), // G-type: warm yellow (like our sun)
            Ogre::Vector3(1.0f, 1.0f, 0.90f),  // F-type: white-yellow
            Ogre::Vector3(1.0f, 0.75f, 0.50f), // K-type: orange
            Ogre::Vector3(1.0f, 0.50f, 0.30f), // M-type: red-orange (red dwarf)
            Ogre::Vector3(0.80f, 0.90f, 1.0f), // B-type: blue-white
        };
        std::uniform_int_distribution<int> colorPick(0, 4);
        system.sunLightColor = sunColors[colorPick(rng)];
        system.sunLightPower = this->randFloat(rng, 2.5f, 5.0f);

        // Create sun.
        system.sunId = this->createSun(systemPosition, scaleFactor, rng);
        if (0ul != system.sunId)
        {
            this->ownedGameObjectIds.push_back(system.sunId);
        }

        // Create planets.
        const int planetCount = this->randInt(rng, static_cast<int>(this->planetsPerSystemMin->getUInt()), static_cast<int>(this->planetsPerSystemMax->getUInt()));

        // const float sunScaledRadius = this->sunRadius->getReal() * scaleFactor;
        // const float planetMaxRadius = this->planetRadiusMax->getReal() * scaleFactor;

        //// Planet orbits must start outside the sun: enforce hard clearance.
        // const float minPlanetOrbit = sunScaledRadius + planetMaxRadius + sunScaledRadius * 0.5f;
        // const float configOrbMin = this->orbitalDistanceMin->getReal() * scaleFactor;
        // const float configOrbMax = this->orbitalDistanceMax->getReal() * scaleFactor;
        // const float safeOrbMin = std::max(configOrbMin, minPlanetOrbit);
        // const float safeOrbMax = std::max(configOrbMax, safeOrbMin + planetMaxRadius * 2.0f * static_cast<float>(planetCount));
        // const float orbitalStep = (safeOrbMax - safeOrbMin) / static_cast<float>(std::max(1, planetCount));

        // float currentOrbitalRadius = safeOrbMin;

        const float sunScaledRadius = this->sunRadius->getReal() * scaleFactor;
        const float planetMaxRadius = this->planetRadiusMax->getReal() * scaleFactor;

        // --- Worst-case moon system extent -------------------------------------
        // A planet's moons can orbit as far out as moonOrbMax + one moon radius.
        // We must reserve this room on BOTH sides of every planet lane, otherwise
        // the outer moons of planet N can reach into planet N+1 (and vice versa).
        float moonSystemReach = 0.0f;
        if (true == this->useMoons->getBool())
        {
            const int maxMoonCount = static_cast<int>(this->moonsPerPlanetMax->getUInt());
            const float moonScaledRadius = this->moonRadius->getReal() * scaleFactor;
            // Mirror the per-planet moon orbit math using the largest planet so the
            // reserved gap is a safe upper bound for every planet in the system.
            const float moonClearance = planetMaxRadius + moonScaledRadius + planetMaxRadius * 0.3f;
            const float moonOrbMin = std::max(this->moonOrbitalDistanceMin->getReal() * scaleFactor, moonClearance);
            const float moonOrbMax = std::max(this->moonOrbitalDistanceMax->getReal() * scaleFactor, moonOrbMin + moonScaledRadius * 3.0f * static_cast<float>(std::max(1, maxMoonCount)));
            moonSystemReach = moonOrbMax + moonScaledRadius;
        }

        // Total radial half-width a single planet occupies: its own body plus its
        // moon system, with a little breathing room.
        const float planetHalfWidth = planetMaxRadius + moonSystemReach;
        const float laneClearance = planetMaxRadius; // extra gap between neighbours
        const float requiredStep = 2.0f * planetHalfWidth + laneClearance;

        // Planet orbits must start outside the sun AND leave room for the innermost
        // planet's inner moons.
        const float minPlanetOrbit = sunScaledRadius + planetHalfWidth + sunScaledRadius * 0.5f;
        const float configOrbMin = this->orbitalDistanceMin->getReal() * scaleFactor;
        const float configOrbMax = this->orbitalDistanceMax->getReal() * scaleFactor;
        const float safeOrbMin = std::max(configOrbMin, minPlanetOrbit);

        // Ensure the span is large enough that every lane is at least requiredStep
        // wide, so neighbouring moon systems can never overlap.
        const float neededSpan = requiredStep * static_cast<float>(std::max(1, planetCount));
        const float safeOrbMax = std::max(configOrbMax, safeOrbMin + neededSpan);
        const float orbitalStep = std::max(requiredStep, (safeOrbMax - safeOrbMin) / static_cast<float>(std::max(1, planetCount)));

        float currentOrbitalRadius = safeOrbMin;

        for (int p = 0; p < planetCount; ++p)
        {
            // Place planet in its own lane with small positive variance.
            float orbRadius = currentOrbitalRadius + this->randFloat(rng, 0.0f, orbitalStep * 0.15f);
            currentOrbitalRadius += orbitalStep;

            float phaseOffset = this->randFloat(rng, 0.0f, Ogre::Math::TWO_PI);
            float initialAngle = phaseOffset;
            Ogre::Vector3 planetPos(systemPosition.x + std::cos(initialAngle) * orbRadius, systemPosition.y, systemPosition.z + std::sin(initialAngle) * orbRadius);

            float planetRadius = this->randFloat(rng, this->planetRadiusMin->getReal() * scaleFactor, this->planetRadiusMax->getReal() * scaleFactor);

            unsigned long planetId = this->createPlanet(planetPos, planetRadius, rng);
            if (0ul == planetId)
            {
                continue;
            }
            this->ownedGameObjectIds.push_back(planetId);

            OrbitalBody planetBody;
            planetBody.gameObjectId = planetId;
            planetBody.orbitalRadius = orbRadius;
            planetBody.orbitalSpeed = this->randFloat(rng, this->orbitalSpeedMin->getReal(), this->orbitalSpeedMax->getReal());
            planetBody.orbitalTilt = this->randFloat(rng, 0.0f, 0.3f);
            planetBody.phaseOffset = phaseOffset;
            planetBody.axialSpeed = this->randFloat(rng, this->axialSpeedMin->getReal(), this->axialSpeedMax->getReal());
            planetBody.orbitalElapsed = 0.0f;
            planetBody.axialElapsed = 0.0f;
            planetBody.orbitalPaused = false;
            planetBody.gravityStrength = this->computeGravity(planetRadius);
            planetBody.currentPosition = planetPos;

            const size_t planetIndex = system.planets.size();
            system.planets.push_back(planetBody);

            // Create moons -- each moon orbits its parent planet.
            if (true == this->useMoons->getBool())
            {
                const int moonCount = this->randInt(rng, static_cast<int>(this->moonsPerPlanetMin->getUInt()), static_cast<int>(this->moonsPerPlanetMax->getUInt()));

                const float moonScaledRadius = this->moonRadius->getReal() * scaleFactor;
                const float moonClearance = planetRadius + moonScaledRadius + planetRadius * 0.3f;
                const float moonOrbMin = std::max(this->moonOrbitalDistanceMin->getReal() * scaleFactor, moonClearance);
                const float moonOrbMax = std::max(this->moonOrbitalDistanceMax->getReal() * scaleFactor, moonOrbMin + moonScaledRadius * 3.0f * static_cast<float>(std::max(1, moonCount)));
                const float moonOrbStep = (moonOrbMax - moonOrbMin) / static_cast<float>(std::max(1, moonCount));

                float moonOrbRadius = moonOrbMin;

                for (int m = 0; m < moonCount; ++m)
                {
                    float mOrbRadius = moonOrbRadius + this->randFloat(rng, 0.0f, moonOrbStep * 0.2f);
                    moonOrbRadius += moonOrbStep;

                    float mPhase = this->randFloat(rng, 0.0f, Ogre::Math::TWO_PI);
                    Ogre::Vector3 moonPos(planetPos.x + std::cos(mPhase) * mOrbRadius, planetPos.y, planetPos.z + std::sin(mPhase) * mOrbRadius);

                    unsigned long moonId = this->createMoon(moonPos, moonScaledRadius, rng);
                    if (0ul == moonId)
                    {
                        continue;
                    }
                    this->ownedGameObjectIds.push_back(moonId);

                    OrbitalBody moonBody;
                    moonBody.gameObjectId = moonId;
                    moonBody.orbitalRadius = mOrbRadius;
                    moonBody.orbitalSpeed = this->randFloat(rng, this->orbitalSpeedMin->getReal() * 2.0f, this->orbitalSpeedMax->getReal() * 2.0f);
                    moonBody.orbitalTilt = this->randFloat(rng, 0.0f, 0.2f);
                    moonBody.phaseOffset = mPhase;
                    moonBody.axialSpeed = this->randFloat(rng, this->axialSpeedMin->getReal(), this->axialSpeedMax->getReal());
                    moonBody.orbitalElapsed = 0.0f;
                    moonBody.axialElapsed = 0.0f;
                    moonBody.orbitalPaused = false;
                    moonBody.gravityStrength = this->computeGravity(moonScaledRadius);
                    moonBody.currentPosition = moonPos;

                    system.moons.push_back(std::make_pair(planetIndex, moonBody));
                }
            }
        }
        this->solarSystems.push_back(system);
    }

    unsigned long UniversumComponent::createSun(const Ogre::Vector3& position, float scaleFactor, std::mt19937& rng)
    {
        Ogre::SceneManager* sceneMgr = this->gameObjectPtr->getSceneManager();

        Ogre::String goName = "Universum_Sun_" + Ogre::StringConverter::toString(static_cast<unsigned int>(this->ownedGameObjectIds.size()));
        AppStateManager::getSingletonPtr()->getGameObjectController()->getValidatedGameObjectName(goName);

        Ogre::SceneNode* node = sceneMgr->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_DYNAMIC);
        node->setPosition(position);
        node->setName(goName);

        GameObjectPtr goPtr = GameObjectFactory::getInstance()->createGameObject(sceneMgr, node, nullptr, NOWA::ITEM, NOWA::makeUniqueID());

        if (nullptr == goPtr)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] Failed to create sun GameObject.");
            return 0ul;
        }

        // Create PlanetSunComponent deferred: set all Variant attrs before postInit
        // so the sun is built once with correct values, not default-create + recreate.
        auto sunRaw = GameObjectFactory::getInstance()->createComponentDeferred(goPtr, PlanetSunComponent::getStaticClassName());
        if (nullptr != sunRaw)
        {
            sunRaw->getAttribute(PlanetSunComponent::AttrRadius())->setValue(this->sunRadius->getReal() * scaleFactor);
            // Sun UV scale: large body, use radius * 0.5 clamped to [64, 256].
            const float sunScaledR = this->sunRadius->getReal() * scaleFactor;
            const float sunUVScale = std::max(64.0f, std::min(256.0f, sunScaledR * 0.5f));
            // sunRaw->getAttribute(PlanetSunComponent::AttrBaseUVScale())->setValue(sunUVScale);  // TODO: add AttrBaseUVScale to PlanetSunComponent

            // Diffuse texture set directly on PlanetSunComponent (no DatablockPbsComponent needed).
            if (false == this->sunTextures.empty())
            {
                std::uniform_int_distribution<size_t> pick(0u, this->sunTextures.size() - 1u);
                // sunRaw->getAttribute(PlanetSunComponent::AttrDiffuseTextureName())->setValue(this->sunTextures[pick(rng)]);  // TODO: add AttrDiffuseTextureName to PlanetSunComponent
            }
            if (false == this->sunNormalTextures.empty())
            {
                std::uniform_int_distribution<size_t> pick(0u, this->sunNormalTextures.size() - 1u);
                // sunRaw->getAttribute(PlanetSunComponent::AttrNormalTextureName())->setValue(this->sunNormalTextures[pick(rng)]);  // TODO: add AttrNormalTextureName to PlanetSunComponent
            }

            // postInit creates the sun exactly once with all attributes already configured.
            sunRaw->postInit();
        }

        // Render distance = 0 means infinite -- generated bodies must be visible at any range.
        if (nullptr != goPtr->getMovableObject())
        {
            // Use goPtr->setRenderDistance to go through the proper enqueue path.
            // Pass a large value -- 0 means "skip" in setRenderDistance.
            goPtr->setRenderDistance(1000000u);

            goPtr->setLodDistance(this->sunRadius->getReal() * 6.0f);
        }

        if (true == this->useMotion->getBool())
        {
            GameObjectFactory::getInstance()->createComponent(goPtr, PhysicsArtifactComponent::getStaticClassName(), false);
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Created sun '" + goName + "' at " + Ogre::StringConverter::toString(position));

        return goPtr->getId();
    }

    unsigned long UniversumComponent::createPlanet(const Ogre::Vector3& initialPosition, float radius, std::mt19937& rng)
    {
        Ogre::SceneManager* sceneMgr = this->gameObjectPtr->getSceneManager();

        Ogre::String goName = "Universum_Planet_" + Ogre::StringConverter::toString(static_cast<unsigned int>(this->ownedGameObjectIds.size()));
        AppStateManager::getSingletonPtr()->getGameObjectController()->getValidatedGameObjectName(goName);

        Ogre::SceneNode* node = sceneMgr->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_DYNAMIC);
        node->setPosition(initialPosition);
        node->setName(goName);

        GameObjectPtr goPtr = GameObjectFactory::getInstance()->createGameObject(sceneMgr, node, nullptr, NOWA::ITEM, NOWA::makeUniqueID());

        if (nullptr == goPtr)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] Failed to create planet GameObject.");
            return 0ul;
        }
        // PlanetTerraComponent + DatablockPbsComponent: deferred so radius and textures
        // are set before postInit builds the geometry -- one create, no recreate.
        auto terraRaw = GameObjectFactory::getInstance()->createComponentDeferred(goPtr, PlanetTerraComponent::getStaticClassName());
        auto procRaw = GameObjectFactory::getInstance()->createComponentDeferred(goPtr, ProceduralPlanetComponent::getStaticClassName());

        if (nullptr != terraRaw)
        {
            terraRaw->getAttribute(PlanetTerraComponent::AttrRadius())->setValue(radius);
            // Planet UV scale: radius * 0.5 clamped to [32, 128].
            const float planetUVScale = std::max(32.0f, std::min(128.0f, radius * 0.5f));
            terraRaw->getAttribute(PlanetTerraComponent::AttrBaseUVScale())->setValue(planetUVScale);
            terraRaw->postInit();

            // Set render distance IMMEDIATELY after PlanetTerra postInit, while its item
            // is still the movableObject on the game object. If we wait until after
            // PlanetOceanComponent is created, ocean's init() overwrites movableObject
            // and setRenderDistance would only apply to the ocean item, not the terrain.
            goPtr->setRenderDistance(1000000u);
            goPtr->setLodDistance(radius * 4.0f);
        }

        if (nullptr != procRaw)
        {
            procRaw->postInit();

            // Trigger procedural surface generation now that postInit has run.
            auto procComp = NOWA::makeStrongPtr(goPtr->getComponent<ProceduralPlanetComponent>());
            if (nullptr != procComp)
            {
                procComp->executeAction(ProceduralPlanetComponent::ActionGenerate(), nullptr);
            }
        }

        // DatablockPbsComponent -- regular createComponent, then set textures via setters.
        GameObjectFactory::getInstance()->createComponent(goPtr, "DatablockPbsComponent", false);

        auto datablockPbsCompPtr = NOWA::makeStrongPtr(goPtr->getComponent<DatablockPbsComponent>());
        if (nullptr != datablockPbsCompPtr)
        {
            if (false == this->planetTextures.empty())
            {
                std::uniform_int_distribution<size_t> pick(0u, this->planetTextures.size() - 1u);
                const Ogre::String& chosenDiffuse = this->planetTextures[pick(rng)];
                datablockPbsCompPtr->setDiffuseTextureName(chosenDiffuse);

                // Pair diffuse with its matching normal if available,
                // else fall back to a random normal from the pool.
                const Ogre::String pairedNormal = deriveNormalTextureName(chosenDiffuse, this->planetNormalTextures);
                if (false == pairedNormal.empty())
                {
                    datablockPbsCompPtr->setNormalTextureName(pairedNormal);
                }
                else if (false == this->planetNormalTextures.empty())
                {
                    std::uniform_int_distribution<size_t> pickN(0u, this->planetNormalTextures.size() - 1u);
                    datablockPbsCompPtr->setNormalTextureName(this->planetNormalTextures[pickN(rng)]);
                }
            }

            // 4 shuffled detail layers, each paired with their matching normal map.
            if (false == this->planetTextures.empty())
            {
                std::vector<size_t> indices;
                indices.reserve(this->planetTextures.size());
                for (size_t i = 0u; i < this->planetTextures.size(); ++i)
                {
                    indices.push_back(i);
                }
                std::shuffle(indices.begin(), indices.end(), rng);

                const size_t count = this->planetTextures.size();

                const Ogre::String& d0 = this->planetTextures[indices[0u % count]];
                const Ogre::String& d1 = this->planetTextures[indices[1u % count]];
                const Ogre::String& d2 = this->planetTextures[indices[2u % count]];
                const Ogre::String& d3 = this->planetTextures[indices[3u % count]];

                datablockPbsCompPtr->setDetail0TextureName(d0);
                datablockPbsCompPtr->setDetail1TextureName(d1);
                datablockPbsCompPtr->setDetail2TextureName(d2);
                datablockPbsCompPtr->setDetail3TextureName(d3);

                // Pair each detail diffuse with its matching _n.dds normal map.
                const Ogre::String n0 = deriveNormalTextureName(d0, this->planetNormalTextures);
                const Ogre::String n1 = deriveNormalTextureName(d1, this->planetNormalTextures);
                const Ogre::String n2 = deriveNormalTextureName(d2, this->planetNormalTextures);
                const Ogre::String n3 = deriveNormalTextureName(d3, this->planetNormalTextures);

                if (false == n0.empty())
                {
                    datablockPbsCompPtr->setDetail0NMTextureName(n0);
                }
                if (false == n1.empty())
                {
                    datablockPbsCompPtr->setDetail1NMTextureName(n1);
                }
                if (false == n2.empty())
                {
                    datablockPbsCompPtr->setDetail2NMTextureName(n2);
                }
                if (false == n3.empty())
                {
                    datablockPbsCompPtr->setDetail3NMTextureName(n3);
                }
            }
        }

        // PlanetOceanComponent -- probability-gated, also deferred.
        if (true == this->useOcean->getBool())
        {
            std::uniform_real_distribution<float> dice(0.0f, 1.0f);
            if (dice(rng) < this->oceanProbability->getReal())
            {
                auto oceanRaw = GameObjectFactory::getInstance()->createComponentDeferred(goPtr, PlanetOceanComponent::getStaticClassName());
                if (nullptr != oceanRaw)
                {
                    oceanRaw->getAttribute(PlanetOceanComponent::AttrRadius())->setValue(radius + 2.0f);
                    oceanRaw->postInit();

                    // Ocean creates its own item and overwrites movableObject -- set its
                    // render distance separately directly on the ocean item.
                    auto oceanComp = NOWA::makeStrongPtr(goPtr->getComponent<PlanetOceanComponent>());
                    if (nullptr != oceanComp && nullptr != oceanComp->getOcean() && nullptr != oceanComp->getOcean()->getItem())
                    {
                        NOWA::GraphicsModule::RenderCommand oceanRdCmd = [oceanComp]
                        {
                            oceanComp->getOcean()->getItem()->setRenderingDistance(std::numeric_limits<float>::max());
                        };
                        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(oceanRdCmd), "UniversumComponent::oceanRenderDistance");
                    }
                }
            }
        }

        if (true == this->useMotion->getBool())
        {
            GameObjectFactory::getInstance()->createComponent(goPtr, PhysicsArtifactComponent::getStaticClassName(), false);
        }

        // Assign planet category so dynamic bodies (player, spacecraft) can reference it
        // via PhysicsActiveComponent::gravitySourceCategory = "Planets".
        goPtr->changeCategory(UniversumComponent::PlanetCategory());

        // AreaOfInterestComponent: sphere trigger around the planet for enter/leave callbacks.
        // Atmosphere radius = 2x the planet radius. When player enters, Lua fires
        // reactOnEnter -> pausePlanetOrbit. When player leaves -> resumePlanetOrbit.
        {
            auto aoiRaw = GameObjectFactory::getInstance()->createComponentDeferred(goPtr, AreaOfInterestComponent::getStaticClassName());
            if (nullptr != aoiRaw)
            {
                // Atmosphere zone = planet radius * 2 (above surface but well inside orbital lane).
                // Note: Only working if universe is generated, later its stored in the areaofinterestcomponent in the scene, there it must be adjusted!
                aoiRaw->getAttribute("Radius")->setValue(radius * 1.5f);
                aoiRaw->getAttribute("Categories")->setValue(Ogre::String("All"));
                aoiRaw->getAttribute("Update Threshold")->setValue(0.1f);
                aoiRaw->postInit();
                // Attach automatic observer -- owner = UniversumComponent, deleted in destroyUniverse().
                auto aoiComp = NOWA::makeStrongPtr(goPtr->getComponent<AreaOfInterestComponent>());
                if (nullptr != aoiComp)
                {
                    PlanetOrbitObserver* obs = new PlanetOrbitObserver(this, goPtr->getId());
                    this->planetObservers.push_back(obs);
                    aoiComp->attachTriggerObserver(obs);
                }
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Created planet '" + goName + "' radius=" + Ogre::StringConverter::toString(radius) +
                                                                               " gravity=" + Ogre::StringConverter::toString(this->computeGravity(radius)) + " at " + Ogre::StringConverter::toString(initialPosition));

        return goPtr->getId();
    }

    unsigned long UniversumComponent::createMoon(const Ogre::Vector3& initialPosition, float radius, std::mt19937& rng)
    {
        Ogre::SceneManager* sceneMgr = this->gameObjectPtr->getSceneManager();

        Ogre::String goName = "Universum_Moon_" + Ogre::StringConverter::toString(static_cast<unsigned int>(this->ownedGameObjectIds.size()));
        AppStateManager::getSingletonPtr()->getGameObjectController()->getValidatedGameObjectName(goName);

        Ogre::SceneNode* node = sceneMgr->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_DYNAMIC);
        node->setPosition(initialPosition);
        node->setName(goName);

        GameObjectPtr goPtr = GameObjectFactory::getInstance()->createGameObject(sceneMgr, node, nullptr, NOWA::ITEM, NOWA::makeUniqueID());

        if (nullptr == goPtr)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] Failed to create moon GameObject.");
            return 0ul;
        }

        // PlanetTerraComponent + DatablockPbsComponent: deferred creation.
        auto terraRaw = GameObjectFactory::getInstance()->createComponentDeferred(goPtr, PlanetTerraComponent::getStaticClassName());

        if (nullptr != terraRaw)
        {
            // Do not use blend weight for moons!
            boost::dynamic_pointer_cast<PlanetTerraComponent>(terraRaw)->setBlendTexSize(0u);

            terraRaw->getAttribute(PlanetTerraComponent::AttrRadius())->setValue(radius);

            // Moons are small -- reduce UV tiling so texture isn't over-repeated.
            // Default is 128 (designed for large planets). Use radius/4 clamped to [8, 32].
            const float moonUVScale = std::max(8.0f, std::min(32.0f, radius * 0.25f));
            terraRaw->getAttribute(PlanetTerraComponent::AttrBaseUVScale())->setValue(moonUVScale);

            terraRaw->postInit();

            // Set immediately while terra item is still the movableObject.
            goPtr->setRenderDistance(1000000u);
            goPtr->setLodDistance(radius * 4.0f);
        }

        // DatablockPbsComponent -- regular createComponent, then set textures via setters.
        GameObjectFactory::getInstance()->createComponent(goPtr, "DatablockPbsComponent", false);

        auto datablockPbsCompPtr = NOWA::makeStrongPtr(goPtr->getComponent<DatablockPbsComponent>());
        if (nullptr != datablockPbsCompPtr)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Moon texture pools -- moon: " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->moonTextures.size())) +
                                                                                   " planet fallback: " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->planetTextures.size())));

            // Diffuse: moon pool with fallback to planet pool.
            const std::vector<Ogre::String>& diffPool = this->moonTextures.empty() ? this->planetTextures : this->moonTextures;
            if (false == diffPool.empty())
            {
                std::uniform_int_distribution<size_t> pick(0u, diffPool.size() - 1u);
                const Ogre::String& chosenDiffuse = diffPool[pick(rng)];
                datablockPbsCompPtr->setDiffuseTextureName(chosenDiffuse);

                // Pair with matching normal, falling back to random from normal pool.
                const std::vector<Ogre::String>& normalPool = this->moonNormalTextures.empty() ? this->planetNormalTextures : this->moonNormalTextures;
                const Ogre::String pairedNormal = deriveNormalTextureName(chosenDiffuse, normalPool);
                if (false == pairedNormal.empty())
                {
                    datablockPbsCompPtr->setNormalTextureName(pairedNormal);
                }
                else if (false == normalPool.empty())
                {
                    std::uniform_int_distribution<size_t> pickN(0u, normalPool.size() - 1u);
                    datablockPbsCompPtr->setNormalTextureName(normalPool[pickN(rng)]);
                }
            }

            // 2 detail layers for moons, each paired with their normal.
            const std::vector<Ogre::String>& detailPool = this->moonTextures.empty() ? this->planetTextures : this->moonTextures;
            const std::vector<Ogre::String>& detailNormalPool = this->moonNormalTextures.empty() ? this->planetNormalTextures : this->moonNormalTextures;

            if (false == detailPool.empty())
            {
                // Deactitvated detail normal stuff, because no moon brush painting and layers are used!
#if 0
                std::vector<size_t> indices;
                indices.reserve(detailPool.size());
                for (size_t i = 0u; i < detailPool.size(); ++i)
                {
                    indices.push_back(i);
                }
                std::shuffle(indices.begin(), indices.end(), rng);

                const size_t count = detailPool.size();
                const Ogre::String& d0 = detailPool[indices[0u % count]];
                const Ogre::String& d1 = detailPool[indices[1u % count]];

                datablockPbsCompPtr->setDetail0TextureName(d0);
                datablockPbsCompPtr->setDetail1TextureName(d1);

                const Ogre::String n0 = deriveNormalTextureName(d0, detailNormalPool);
                const Ogre::String n1 = deriveNormalTextureName(d1, detailNormalPool);

                if (false == n0.empty())
                {
                    datablockPbsCompPtr->setDetail0NMTextureName(n0);
                }
                if (false == n1.empty())
                {
                    datablockPbsCompPtr->setDetail1NMTextureName(n1);
                }
#else
                datablockPbsCompPtr->clearTexture(Ogre::PBSM_DETAIL0);
                datablockPbsCompPtr->clearTexture(Ogre::PBSM_DETAIL1);
                datablockPbsCompPtr->clearTexture(Ogre::PBSM_DETAIL2);
                datablockPbsCompPtr->clearTexture(Ogre::PBSM_DETAIL3);
                datablockPbsCompPtr->clearTexture(Ogre::PBSM_DETAIL0_NM);
                datablockPbsCompPtr->clearTexture(Ogre::PBSM_DETAIL1_NM);
                datablockPbsCompPtr->clearTexture(Ogre::PBSM_DETAIL2_NM);
                datablockPbsCompPtr->clearTexture(Ogre::PBSM_DETAIL3_NM);
#endif
            }
        }

        if (true == this->useMotion->getBool())
        {
            GameObjectFactory::getInstance()->createComponent(goPtr, PhysicsArtifactComponent::getStaticClassName(), false);
        }

        // Moons are also gravity sources -- player can land on them.
        goPtr->changeCategory(UniversumComponent::PlanetCategory());

        {
            auto aoiRaw = GameObjectFactory::getInstance()->createComponentDeferred(goPtr, AreaOfInterestComponent::getStaticClassName());
            if (nullptr != aoiRaw)
            {
                aoiRaw->getAttribute("Radius")->setValue(radius * 2.0f);
                aoiRaw->getAttribute("Categories")->setValue(Ogre::String("All"));
                aoiRaw->getAttribute("Update Threshold")->setValue(0.1f);
                aoiRaw->postInit();
                // Attach automatic observer -- owner = UniversumComponent, deleted in destroyUniverse().
                auto aoiComp = NOWA::makeStrongPtr(goPtr->getComponent<AreaOfInterestComponent>());
                if (nullptr != aoiComp)
                {
                    PlanetOrbitObserver* obs = new PlanetOrbitObserver(this, goPtr->getId());
                    this->planetObservers.push_back(obs);
                    aoiComp->attachTriggerObserver(obs);
                }
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Created moon '" + goName + "' radius=" + Ogre::StringConverter::toString(radius) +
                                                                               " gravity=" + Ogre::StringConverter::toString(this->computeGravity(radius)) + " at " + Ogre::StringConverter::toString(initialPosition));

        return goPtr->getId();
    }

    // =========================================================================
    //  Progress event
    // =========================================================================

    void UniversumComponent::postProgressEvent(const Ogre::String& text)
    {
        // EventDataFeedback(bool success, string message) is already used by
        // GameObjectFactory for editor status bar messages -- reuse the same event
        // so DesignState's existing listener displays it automatically.
        boost::shared_ptr<EventDataFeedback> feedbackEvent(boost::make_shared<EventDataFeedback>(true, text));
        AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(feedbackEvent);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] " + text);
    }

    // =========================================================================
    //  Random helpers
    // =========================================================================

    float UniversumComponent::randFloat(std::mt19937& rng, float lo, float hi)
    {
        if (lo >= hi)
        {
            return lo;
        }
        std::uniform_real_distribution<float> dist(lo, hi);
        return dist(rng);
    }

    int UniversumComponent::randInt(std::mt19937& rng, int lo, int hi)
    {
        if (lo >= hi)
        {
            return lo;
        }
        std::uniform_int_distribution<int> dist(lo, hi);
        return dist(rng);
    }

    unsigned long UniversumComponent::getInnermostOverlapId() const
    {
        unsigned long bestId = 0ul;
        float smallestRadius = std::numeric_limits<float>::max();

        for (const SolarSystem& system : this->solarSystems)
        {
            for (const OrbitalBody& planet : system.planets)
            {
                if (this->activeTriggerOverlaps.count(planet.gameObjectId))
                {
                    // Use orbitalRadius as a proxy for "how deep" the body is.
                    // Moons have smaller radii than planets so they naturally win.
                    if (planet.orbitalRadius < smallestRadius)
                    {
                        smallestRadius = planet.orbitalRadius;
                        bestId = planet.gameObjectId;
                    }
                }
            }
            for (const auto& moonPair : system.moons)
            {
                const OrbitalBody& moon = moonPair.second;
                if (this->activeTriggerOverlaps.count(moon.gameObjectId))
                {
                    if (moon.orbitalRadius < smallestRadius)
                    {
                        smallestRadius = moon.orbitalRadius;
                        bestId = moon.gameObjectId;
                    }
                }
            }
        }
        return bestId;
    }

    unsigned long UniversumComponent::getCurrentlyPausedBodyId() const
    {
        for (const SolarSystem& system : this->solarSystems)
        {
            for (const OrbitalBody& planet : system.planets)
            {
                if (true == planet.orbitalPaused)
                {
                    return planet.gameObjectId;
                }
            }
            for (const auto& moonPair : system.moons)
            {
                if (true == moonPair.second.orbitalPaused)
                {
                    return moonPair.second.gameObjectId;
                }
            }
        }
        return 0ul;
    }

    void UniversumComponent::handleSceneParsed(EventDataPtr eventData)
    {
        // Does not work, its still to early and design state not ready, but maybe works in direct scenario

        // Fire camera speed event so DesignState sets the editor camera speed correctly,
        // matching what generateUniverse() would have posted.
        // Formula mirrors generateUniverse: max orbital dist * 0.1 / 10s.
        const float scaleFactor = std::pow(10.0f, this->scale->getReal());
        const float approxMaxDist = this->orbitalDistanceMax->getReal() * scaleFactor;
        const float suggestedSpeed = std::max(10.0f, approxMaxDist * 0.1f);
        boost::shared_ptr<EventDataFeedback> speedEvent(boost::make_shared<EventDataFeedback>(true, "[UNIVERSUM_CAMSPEED:" + Ogre::StringConverter::toString(suggestedSpeed) + "]"));
        AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(speedEvent);
    }

    // =========================================================================
    //  Setters / Getters -- all trivial variant setters
    // =========================================================================

    void UniversumComponent::setRandomSeed(unsigned int seed)
    {
        this->randomSeed->setValue(seed);
    }
    unsigned int UniversumComponent::getRandomSeed(void) const
    {
        return this->randomSeed->getUInt();
    }

    void UniversumComponent::setSolarSystemCount(unsigned int count)
    {
        this->solarSystemCount->setValue(count);
    }
    unsigned int UniversumComponent::getSolarSystemCount(void) const
    {
        return this->solarSystemCount->getUInt();
    }

    void UniversumComponent::setSolarSystemDistanceMin(Ogre::Real dist)
    {
        this->solarSystemDistanceMin->setValue(dist);
    }
    Ogre::Real UniversumComponent::getSolarSystemDistanceMin(void) const
    {
        return this->solarSystemDistanceMin->getReal();
    }

    void UniversumComponent::setSolarSystemDistanceMax(Ogre::Real dist)
    {
        this->solarSystemDistanceMax->setValue(dist);
    }
    Ogre::Real UniversumComponent::getSolarSystemDistanceMax(void) const
    {
        return this->solarSystemDistanceMax->getReal();
    }

    void UniversumComponent::setPlanetsPerSystemMin(unsigned int count)
    {
        this->planetsPerSystemMin->setValue(count);
    }
    unsigned int UniversumComponent::getPlanetsPerSystemMin(void) const
    {
        return this->planetsPerSystemMin->getUInt();
    }

    void UniversumComponent::setPlanetsPerSystemMax(unsigned int count)
    {
        this->planetsPerSystemMax->setValue(count);
    }
    unsigned int UniversumComponent::getPlanetsPerSystemMax(void) const
    {
        return this->planetsPerSystemMax->getUInt();
    }

    void UniversumComponent::setUseMoons(bool value)
    {
        this->useMoons->setValue(value);
    }
    bool UniversumComponent::getUseMoons(void) const
    {
        return this->useMoons->getBool();
    }

    void UniversumComponent::setMoonsPerPlanetMin(unsigned int count)
    {
        this->moonsPerPlanetMin->setValue(count);
    }
    unsigned int UniversumComponent::getMoonsPerPlanetMin(void) const
    {
        return this->moonsPerPlanetMin->getUInt();
    }

    void UniversumComponent::setMoonsPerPlanetMax(unsigned int count)
    {
        this->moonsPerPlanetMax->setValue(count);
    }
    unsigned int UniversumComponent::getMoonsPerPlanetMax(void) const
    {
        return this->moonsPerPlanetMax->getUInt();
    }

    void UniversumComponent::setUseMotion(bool value)
    {
        this->useMotion->setValue(value);
    }
    bool UniversumComponent::getUseMotion(void) const
    {
        return this->useMotion->getBool();
    }

    void UniversumComponent::setUseOcean(bool value)
    {
        this->useOcean->setValue(value);
    }
    bool UniversumComponent::getUseOcean(void) const
    {
        return this->useOcean->getBool();
    }

    void UniversumComponent::setOceanProbability(Ogre::Real prob)
    {
        this->oceanProbability->setValue(prob);
    }
    Ogre::Real UniversumComponent::getOceanProbability(void) const
    {
        return this->oceanProbability->getReal();
    }

    void UniversumComponent::setSunRadius(Ogre::Real radius)
    {
        this->sunRadius->setValue(radius);
    }
    Ogre::Real UniversumComponent::getSunRadius(void) const
    {
        return this->sunRadius->getReal();
    }

    void UniversumComponent::setPlanetRadiusMin(Ogre::Real radius)
    {
        this->planetRadiusMin->setValue(radius);
    }
    Ogre::Real UniversumComponent::getPlanetRadiusMin(void) const
    {
        return this->planetRadiusMin->getReal();
    }

    void UniversumComponent::setPlanetRadiusMax(Ogre::Real radius)
    {
        this->planetRadiusMax->setValue(radius);
    }
    Ogre::Real UniversumComponent::getPlanetRadiusMax(void) const
    {
        return this->planetRadiusMax->getReal();
    }

    void UniversumComponent::setMoonRadius(Ogre::Real radius)
    {
        this->moonRadius->setValue(radius);
    }
    Ogre::Real UniversumComponent::getMoonRadius(void) const
    {
        return this->moonRadius->getReal();
    }

    void UniversumComponent::setOrbitalDistanceMin(Ogre::Real dist)
    {
        this->orbitalDistanceMin->setValue(dist);
    }
    Ogre::Real UniversumComponent::getOrbitalDistanceMin(void) const
    {
        return this->orbitalDistanceMin->getReal();
    }

    void UniversumComponent::setOrbitalDistanceMax(Ogre::Real dist)
    {
        this->orbitalDistanceMax->setValue(dist);
    }
    Ogre::Real UniversumComponent::getOrbitalDistanceMax(void) const
    {
        return this->orbitalDistanceMax->getReal();
    }

    void UniversumComponent::setMoonOrbitalDistanceMin(Ogre::Real dist)
    {
        this->moonOrbitalDistanceMin->setValue(dist);
    }
    Ogre::Real UniversumComponent::getMoonOrbitalDistanceMin(void) const
    {
        return this->moonOrbitalDistanceMin->getReal();
    }

    void UniversumComponent::setMoonOrbitalDistanceMax(Ogre::Real dist)
    {
        this->moonOrbitalDistanceMax->setValue(dist);
    }
    Ogre::Real UniversumComponent::getMoonOrbitalDistanceMax(void) const
    {
        return this->moonOrbitalDistanceMax->getReal();
    }

    void UniversumComponent::setOrbitalSpeedMin(Ogre::Real speed)
    {
        this->orbitalSpeedMin->setValue(speed);
    }
    Ogre::Real UniversumComponent::getOrbitalSpeedMin(void) const
    {
        return this->orbitalSpeedMin->getReal();
    }

    void UniversumComponent::setOrbitalSpeedMax(Ogre::Real speed)
    {
        this->orbitalSpeedMax->setValue(speed);
    }
    Ogre::Real UniversumComponent::getOrbitalSpeedMax(void) const
    {
        return this->orbitalSpeedMax->getReal();
    }

    void UniversumComponent::setAxialSpeedMin(Ogre::Real speed)
    {
        this->axialSpeedMin->setValue(speed);
    }
    Ogre::Real UniversumComponent::getAxialSpeedMin(void) const
    {
        return this->axialSpeedMin->getReal();
    }

    void UniversumComponent::setAxialSpeedMax(Ogre::Real speed)
    {
        this->axialSpeedMax->setValue(speed);
    }
    Ogre::Real UniversumComponent::getAxialSpeedMax(void) const
    {
        return this->axialSpeedMax->getReal();
    }

    void UniversumComponent::setPlayerGameObjectId(unsigned long id)
    {
        this->playerGameObjectId->setValue(id);
    }
    unsigned long UniversumComponent::getPlayerGameObjectId(void) const
    {
        return this->playerGameObjectId->getULong();
    }

    void UniversumComponent::setCameraGameObjectId(unsigned long id)
    {
        this->cameraGameObjectId->setValue(id);
    }

    unsigned long UniversumComponent::getCameraGameObjectId(void) const
    {
        return this->cameraGameObjectId->getULong();
    }

    void UniversumComponent::setSunLightGameObjectId(unsigned long id)
    {
        this->sunLightGameObjectId->setValue(id);

        // Re-cache the raw light pointer immediately when the id changes at runtime.
        this->cachedSunLight = nullptr;
        GameObjectPtr lightGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(id);
        if (nullptr != lightGo)
        {
            auto lightComp = NOWA::makeStrongPtr(lightGo->getComponent<LightDirectionalComponent>());
            if (nullptr != lightComp)
            {
                this->cachedSunLight = lightComp->getOgreLight();
            }
        }
    }

    unsigned long UniversumComponent::getSunLightGameObjectId(void) const
    {
        return this->sunLightGameObjectId->getULong();
    }

    void UniversumComponent::setFarClipSpace(Ogre::Real distance)
    {
        this->farClipSpace->setValue(distance);
    }
    Ogre::Real UniversumComponent::getFarClipSpace(void) const
    {
        return this->farClipSpace->getReal();
    }

    void UniversumComponent::setFarClipSurface(Ogre::Real distance)
    {
        this->farClipSurface->setValue(distance);
    }
    Ogre::Real UniversumComponent::getFarClipSurface(void) const
    {
        return this->farClipSurface->getReal();
    }

    Ogre::Real UniversumComponent::getCurrentLandingPlanetGradient(void) const
    {
        return this->currentLandingPlanetGradient;
    }

    void UniversumComponent::setFarClipTransitionSpeed(Ogre::Real speed)
    {
        this->farClipTransitionSpeed->setValue(speed);
    }
    Ogre::Real UniversumComponent::getFarClipTransitionSpeed(void) const
    {
        return this->farClipTransitionSpeed->getReal();
    }

    void UniversumComponent::setScale(Ogre::Real scale)
    {
        this->scale->setValue(scale);
    }

    Ogre::Real UniversumComponent::getScale(void) const
    {
        return this->scale->getReal();
    }

    void UniversumComponent::setAutoPauseOrbit(bool autoPause)
    {
        this->autoPauseOrbit->setValue(autoPause);
    }

    bool UniversumComponent::getAutoPauseOrbit(void) const
    {
        return this->autoPauseOrbit->getBool();
    }

    // =========================================================================
    //  Universe frame: world = frameOrientation * universe + framePosition
    // =========================================================================

    Ogre::Vector3 UniversumComponent::getUniverseFramePosition(void) const
    {
        return Ogre::Vector3(static_cast<Ogre::Real>(this->universeFramePositionX), static_cast<Ogre::Real>(this->universeFramePositionY), static_cast<Ogre::Real>(this->universeFramePositionZ));
    }

    Ogre::Quaternion UniversumComponent::getUniverseFrameOrientation(void) const
    {
        return this->universeFrameOrientation;
    }

    Ogre::Vector3 UniversumComponent::universeToWorldPosition(const Ogre::Vector3& universePosition) const
    {
        const Ogre::Vector3 rotated = this->universeFrameOrientation * universePosition;
        return Ogre::Vector3(static_cast<Ogre::Real>(static_cast<double>(rotated.x) + this->universeFramePositionX), static_cast<Ogre::Real>(static_cast<double>(rotated.y) + this->universeFramePositionY),
            static_cast<Ogre::Real>(static_cast<double>(rotated.z) + this->universeFramePositionZ));
    }

    Ogre::Vector3 UniversumComponent::worldToUniversePosition(const Ogre::Vector3& worldPosition) const
    {
        // Subtraction in double: world positions near the ship are small, the frame position can be large
        const Ogre::Vector3 relative(static_cast<Ogre::Real>(static_cast<double>(worldPosition.x) - this->universeFramePositionX), static_cast<Ogre::Real>(static_cast<double>(worldPosition.y) - this->universeFramePositionY),
            static_cast<Ogre::Real>(static_cast<double>(worldPosition.z) - this->universeFramePositionZ));
        return this->universeFrameOrientation.Inverse() * relative;
    }

    GameObject* UniversumComponent::getCelestialBodyAtScreenPosition(int screenX, int screenY)
    {
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        if (nullptr == camera)
        {
            return nullptr;
        }

        Ogre::Real viewportX = 0.0f;
        Ogre::Real viewportY = 0.0f;
        MathHelper::getInstance()->mouseToViewPort(screenX, screenY, viewportX, viewportY, Core::getSingletonPtr()->getOgreRenderWindow());
        const Ogre::Ray ray = camera->getCameraToViewportRay(viewportX, viewportY);

        GameObject* nearestBody = nullptr;
        Ogre::Real nearestDistance = std::numeric_limits<Ogre::Real>::max();

        auto testBody = [&](unsigned long gameObjectId)
        {
            if (0ul == gameObjectId)
            {
                return;
            }
            GameObjectPtr bodyGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(gameObjectId);
            if (nullptr == bodyGo)
            {
                return;
            }

            const Ogre::Real radius = this->getCelestialBodyRadius(bodyGo.get());
            if (radius <= 0.0f)
            {
                return;
            }

            const std::pair<bool, Ogre::Real> hit = Ogre::Math::intersects(ray, Ogre::Sphere(bodyGo->getPosition(), radius));
            if (true == hit.first && hit.second < nearestDistance)
            {
                nearestDistance = hit.second;
                nearestBody = bodyGo.get();
            }
        };

        for (const auto& system : this->solarSystems)
        {
            testBody(system.sunId);
            for (const auto& planet : system.planets)
            {
                testBody(planet.gameObjectId);
            }
            for (const auto& moon : system.moons)
            {
                testBody(moon.second.gameObjectId);
            }
        }

        return nearestBody;
    }

    Ogre::Real UniversumComponent::getCelestialBodyRadius(GameObject* bodyGameObject) const
    {
        if (nullptr == bodyGameObject)
        {
            return 0.0f;
        }

        auto terraComp = NOWA::makeStrongPtr(bodyGameObject->getComponent<PlanetTerraComponent>());
        if (nullptr != terraComp)
        {
            // Outermost terrain vertex (base sphere + highest hill)
            return terraComp->getComputedMaxRadius();
        }

        auto sunComp = NOWA::makeStrongPtr(bodyGameObject->getComponent<PlanetSunComponent>());
        if (nullptr != sunComp)
        {
            return sunComp->getRadius();
        }

        // Any other body: half of the largest extent of the game object
        const Ogre::Vector3 size = bodyGameObject->getSize();
        return std::max(size.x, std::max(size.y, size.z)) * 0.5f;
    }

    Ogre::Quaternion UniversumComponent::universeToWorldOrientation(const Ogre::Quaternion& universeOrientation) const
    {
        return this->universeFrameOrientation * universeOrientation;
    }

    Ogre::Quaternion UniversumComponent::worldToUniverseOrientation(const Ogre::Quaternion& worldOrientation) const
    {
        return this->universeFrameOrientation.Inverse() * worldOrientation;
    }

    // =========================================================================
    //  Inverse free flight
    // =========================================================================

    namespace
    {
        // Rotates a double precision vector by a quaternion: v' = v + w * t + cross(q.xyz, t), t = 2 * cross(q.xyz, v)
        void rotateVectorDouble(const Ogre::Quaternion& q, double& x, double& y, double& z)
        {
            const double qx = static_cast<double>(q.x);
            const double qy = static_cast<double>(q.y);
            const double qz = static_cast<double>(q.z);
            const double qw = static_cast<double>(q.w);

            const double tx = 2.0 * (qy * z - qz * y);
            const double ty = 2.0 * (qz * x - qx * z);
            const double tz = 2.0 * (qx * y - qy * x);

            const double nx = x + qw * tx + (qy * tz - qz * ty);
            const double ny = y + qw * ty + (qz * tx - qx * tz);
            const double nz = z + qw * tz + (qx * ty - qy * tx);

            x = nx;
            y = ny;
            z = nz;
        }
    }

    void UniversumComponent::setInverseFreeFlight(bool inverseFreeFlight)
    {
        this->inverseFreeFlight->setValue(inverseFreeFlight);
    }

    bool UniversumComponent::getInverseFreeFlight(void) const
    {
        return this->inverseFreeFlight->getBool();
    }

    bool UniversumComponent::isFreeFlightActive(void) const
    {
        return this->freeFlightActive;
    }

    void UniversumComponent::setShipMotion(const Ogre::Vector3& velocity, const Ogre::Vector3& omega)
    {
        this->shipMotionVelocity = velocity;
        this->shipMotionOmega = omega;
    }

    Ogre::Vector3 UniversumComponent::getSunWorldPosition(const SolarSystem& system, const GameObjectPtr& sunGo) const
    {
        if (true == system.hasSunUniversePosition)
        {
            return this->universeToWorldPosition(system.sunUniversePosition);
        }
        if (nullptr != sunGo)
        {
            return sunGo->getPosition();
        }
        return Ogre::Vector3::ZERO;
    }

    void UniversumComponent::updateFreeFlight(Ogre::Real dt)
    {
        // Free flight only in open space: never while approaching/landing/landed/taking off and never while any orbit is paused
        // (a paused planet is not placed through the frame anymore, so the frame must stay frozen as long as one is paused).
        bool wantFreeFlight = true == this->inverseFreeFlight->getBool() && true == this->useMotion->getBool() && LandingState::NONE == this->landingState && false == this->playerOnSurface;

        GameObjectPtr shipGo = nullptr;
        if (true == wantFreeFlight)
        {
            const unsigned long shipGoId = this->playerGameObjectId->getULong();
            if (0ul != shipGoId)
            {
                shipGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(shipGoId);
            }
            wantFreeFlight = (nullptr != shipGo);
        }

        if (true == wantFreeFlight)
        {
            for (const SolarSystem& system : this->solarSystems)
            {
                if (false == system.hasSunUniversePosition)
                {
                    wantFreeFlight = false;
                    break;
                }
                for (const OrbitalBody& planet : system.planets)
                {
                    if (true == planet.orbitalPaused)
                    {
                        wantFreeFlight = false;
                        break;
                    }
                }
                for (const auto& moonPair : system.moons)
                {
                    if (true == moonPair.second.orbitalPaused)
                    {
                        wantFreeFlight = false;
                        break;
                    }
                }
                if (false == wantFreeFlight)
                {
                    break;
                }
            }
        }

        if (wantFreeFlight != this->freeFlightActive)
        {
            this->freeFlightActive = wantFreeFlight;
            this->shipMotionVelocity = Ogre::Vector3::ZERO;
            this->shipMotionOmega = Ogre::Vector3::ZERO;

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Inverse free flight " + Ogre::String(true == wantFreeFlight ? "started" : "stopped") + ", frame position: " +
                                                                                   Ogre::StringConverter::toString(this->getUniverseFramePosition()) + " frame orientation: " + Ogre::StringConverter::toString(this->universeFrameOrientation));
        }

        if (false == this->freeFlightActive || dt <= 0.0f)
        {
            return;
        }

        // Consume the motion the ship script set for this frame
        const Ogre::Vector3 velocity = this->shipMotionVelocity;
        const Ogre::Vector3 omega = this->shipMotionOmega;
        this->shipMotionVelocity = Ogre::Vector3::ZERO;
        this->shipMotionOmega = Ogre::Vector3::ZERO;

        // Pivot = ship body position (physics position, the scene node may lag one render frame)
        Ogre::Vector3 pivot = shipGo->getPosition();
        auto shipPhysicsComp = NOWA::makeStrongPtr(shipGo->getComponent<PhysicsComponent>());
        if (nullptr != shipPhysicsComp && nullptr != shipPhysicsComp->getBody())
        {
            pivot = shipPhysicsComp->getPosition();
        }

        // Rotation: the ship turns by omega * dt, so the universe turns by the opposite around the ship
        const Ogre::Real omegaLength = omega.length();
        if (omegaLength > 0.000001f)
        {
            const Ogre::Quaternion step(Ogre::Radian(-omegaLength * dt), omega / omegaLength);

            this->universeFrameOrientation = step * this->universeFrameOrientation;
            this->universeFrameOrientation.normalise();

            double relativeX = this->universeFramePositionX - static_cast<double>(pivot.x);
            double relativeY = this->universeFramePositionY - static_cast<double>(pivot.y);
            double relativeZ = this->universeFramePositionZ - static_cast<double>(pivot.z);
            rotateVectorDouble(step, relativeX, relativeY, relativeZ);
            this->universeFramePositionX = static_cast<double>(pivot.x) + relativeX;
            this->universeFramePositionY = static_cast<double>(pivot.y) + relativeY;
            this->universeFramePositionZ = static_cast<double>(pivot.z) + relativeZ;

            this->applySkyRotation();
        }

        // Translation: the ship moves by velocity * dt, so the universe moves by the opposite
        this->universeFramePositionX -= static_cast<double>(velocity.x) * static_cast<double>(dt);
        this->universeFramePositionY -= static_cast<double>(velocity.y) * static_cast<double>(dt);
        this->universeFramePositionZ -= static_cast<double>(velocity.z) * static_cast<double>(dt);

        // Suns are placed through the frame here, planets and moons follow in the orbit update
        this->placeSunsThroughFrame();
    }

    void UniversumComponent::placeSunsThroughFrame(void)
    {
        for (SolarSystem& system : this->solarSystems)
        {
            if (false == system.hasSunUniversePosition)
            {
                continue;
            }
            GameObjectPtr sunGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(system.sunId);
            if (nullptr == sunGo)
            {
                continue;
            }

            // The sun GO is static and carries a static PhysicsArtifactComponent body. A static node does not follow and
            // GameObject::setAttributePosition does not move the node of a GO with a physics body, so the sun stood still
            // in the world while the planets were rotated around the ship. Switch it to dynamic once (same as the planets).
            if (false == system.sunMadeDynamic)
            {
                this->setPlanetDynamic(sunGo, true);
                system.sunMadeDynamic = true;
            }

            const Ogre::Vector3 sunWorldPosition = this->universeToWorldPosition(system.sunUniversePosition);
            const Ogre::Quaternion sunWorldOrientation = this->universeToWorldOrientation(system.sunUniverseOrientation);

            auto sunPhysComp = NOWA::makeStrongPtr(sunGo->getComponent<PhysicsArtifactComponent>());
            if (nullptr != sunPhysComp && nullptr != sunPhysComp->getBody())
            {
                // Same path as the planets: lock free, no interpolation
                sunPhysComp->setKinematicPositionOrientation(sunWorldPosition, sunWorldOrientation);
            }
            else
            {
                sunGo->setAttributePosition(sunWorldPosition);
                sunGo->setAttributeOrientation(sunWorldOrientation);
            }
        }
    }

    void UniversumComponent::applySkyRotation(void)
    {
        // The sky cubemap is fixed in the universe, so it is sampled with the inverse frame orientation.
        // Identity frame -> zero vector, which the shader treats as "no rotation" (same as a material that never got the constant).
        Ogre::Vector4 skyRotation(0.0f, 0.0f, 0.0f, 0.0f);
        if (false == (Ogre::Quaternion::IDENTITY == this->universeFrameOrientation))
        {
            const Ogre::Quaternion inverseOrientation = this->universeFrameOrientation.Inverse();
            skyRotation = Ogre::Vector4(inverseOrientation.x, inverseOrientation.y, inverseOrientation.z, inverseOrientation.w);
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [skyRotation]()
        {
            Ogre::MaterialPtr skyMaterial = Ogre::MaterialManager::getSingleton().getByName("NOWASkyPostprocess", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
            if (true == skyMaterial.isNull())
            {
                return;
            }
            if (false == skyMaterial->isLoaded())
            {
                skyMaterial->load();
            }
            if (0 == skyMaterial->getNumTechniques())
            {
                return;
            }
            Ogre::Technique* technique = skyMaterial->getTechnique(0);
            if (0 == technique->getNumPasses())
            {
                return;
            }
            Ogre::Pass* pass = technique->getPass(0);
            if (false == pass->hasFragmentProgram())
            {
                return;
            }
            Ogre::GpuProgramParametersSharedPtr psParams = pass->getFragmentProgramParameters();
            if (nullptr != psParams->_findNamedConstantDefinition("skyRotation"))
            {
                psParams->setNamedConstant("skyRotation", skyRotation);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "UniversumComponent::applySkyRotation");
    }

    void UniversumComponent::updatePlanetAtmosphere(const Ogre::Vector3& cameraPosition, const Ogre::Vector3& sunDirection, Ogre::Real dt)
    {
        // Nearest planet with atmosphere (moons have no ProceduralPlanetComponent and so no atmosphere). Searched 4 times per second.
        this->atmosphereSearchTimer -= dt;
        if (this->atmosphereSearchTimer <= 0.0f)
        {
            this->atmosphereSearchTimer = 0.25f;

            // All planets with atmosphere sorted by the distance to their atmosphere: the nearest gets the full atmosphere (sky, haze, sun disk,
            // clouds), the next ones (MaxExtraAtmospheres) only their glow in the sky
            std::vector<std::pair<Ogre::Real, unsigned long>> candidates;
            // Apparent size (atmosphere radius / distance to the centre) per planet: the glow slots go to the planets that look biggest, not to
            // the ones whose atmosphere happens to be nearest. A big planet far away shows its atmosphere early, while the ship flies towards it.
            std::map<unsigned long, Ogre::Real> apparentSizes;
            for (SolarSystem& system : this->solarSystems)
            {
                for (OrbitalBody& planet : system.planets)
                {
                    GameObjectPtr planetGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(planet.gameObjectId);
                    if (nullptr == planetGo)
                    {
                        continue;
                    }
                    auto proceduralPlanetComp = NOWA::makeStrongPtr(planetGo->getComponent<ProceduralPlanetComponent>());
                    auto terraComp = NOWA::makeStrongPtr(planetGo->getComponent<PlanetTerraComponent>());
                    if (nullptr == proceduralPlanetComp || nullptr == terraComp || false == proceduralPlanetComp->getAtmosphereEnabled())
                    {
                        continue;
                    }
                    const Ogre::Real candidateAtmosphereRadius = terraComp->getRadius() + proceduralPlanetComp->getAtmosphereHeight();
                    const Ogre::Real centreDistance = (planet.currentPosition - cameraPosition).length();
                    const Ogre::Real distance = centreDistance - candidateAtmosphereRadius;
                    candidates.emplace_back(distance, planet.gameObjectId);
                    apparentSizes[planet.gameObjectId] = candidateAtmosphereRadius / std::max(centreDistance, 1.0f);
                }
            }
            std::sort(candidates.begin(), candidates.end(),
                [](const std::pair<Ogre::Real, unsigned long>& a, const std::pair<Ogre::Real, unsigned long>& b)
                {
                    return a.first < b.first;
                });

            this->atmospherePlanetId = (false == candidates.empty()) ? candidates[0].second : 0ul;

            // The nearest keeps the full atmosphere, the rest is sorted by apparent size (biggest first)
            if (candidates.size() > 2)
            {
                std::sort(candidates.begin() + 1, candidates.end(),
                    [&apparentSizes](const std::pair<Ogre::Real, unsigned long>& a, const std::pair<Ogre::Real, unsigned long>& b)
                    {
                        return apparentSizes[a.second] > apparentSizes[b.second];
                    });
            }

            this->atmosphereExtraPlanetIds.clear();
            for (size_t i = 1; i < candidates.size() && this->atmosphereExtraPlanetIds.size() < MaxExtraAtmospheres; ++i)
            {
                this->atmosphereExtraPlanetIds.push_back(candidates[i].second);
            }
        }

        // Far look of a planet seen from space. In space all planets are lit by the one sun light of the universe, so their disks do not show a
        // real day and night side. The atmosphere lit from the real sun then only glows on the half towards the sun (a crescent, correct for a
        // planet with a dark night side), which looks cut off next to the lit disk. From outside the atmosphere the sun direction of the
        // atmosphere is therefore turned towards the camera by FarLookTowardsCamera: the glow goes all around the disk, the side towards the
        // sun stays brighter (like a planet in full phase, the Blue Marble look). Shortly before the camera enters the atmosphere
        // (FarLookRealStart .. FarLookFullAt atmosphere radii) the real sun direction takes over, so the sky, the sun disk and the sunset
        // inside are right. The brighter all-around glow is toned down by FarLookIntensity.
        const Ogre::Real FarLookTowardsCamera = 0.8f;
        const Ogre::Real FarLookIntensity = 0.7f;
        const Ogre::Real FarLookRealStart = 1.2f;
        const Ogre::Real FarLookFullAt = 3.0f;
        auto getFarLookBlend = [&](const Ogre::Vector3& planetCentre, Ogre::Real atmosphereRadiusOfPlanet) -> Ogre::Real
        {
            const Ogre::Real radii = (planetCentre - cameraPosition).length() / std::max(atmosphereRadiusOfPlanet, 1.0f);
            Ogre::Real blend = Ogre::Math::Clamp((radii - FarLookRealStart) / (FarLookFullAt - FarLookRealStart), 0.0f, 1.0f);
            return blend * blend * (3.0f - 2.0f * blend);
        };
        auto getFarLookSunDirection = [&](const Ogre::Vector3& planetCentre, const Ogre::Vector3& realSunDirection, Ogre::Real farBlend) -> Ogre::Vector3
        {
            Ogre::Vector3 toCamera = cameraPosition - planetCentre;
            if (toCamera.squaredLength() < 0.0001f)
            {
                return realSunDirection.normalisedCopy();
            }
            toCamera.normalise();
            const Ogre::Real towardsCamera = FarLookTowardsCamera * farBlend;
            Ogre::Vector3 direction = realSunDirection.normalisedCopy() * (1.0f - towardsCamera) + toCamera * towardsCamera;
            // Sun exactly behind the planet: the mix cancels out, the camera direction alone is used
            if (direction.squaredLength() < 0.0001f)
            {
                direction = toCamera;
            }
            return direction.normalisedCopy();
        };

        OrbitalBody* atmosphereBody = nullptr;
        SolarSystem* atmosphereSystem = nullptr;
        for (SolarSystem& system : this->solarSystems)
        {
            for (OrbitalBody& planet : system.planets)
            {
                if (planet.gameObjectId == this->atmospherePlanetId)
                {
                    atmosphereBody = &planet;
                    atmosphereSystem = &system;
                }
            }
        }

        GameObjectPtr planetGo;
        if (nullptr != atmosphereBody)
        {
            planetGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(atmosphereBody->gameObjectId);
        }
        boost::shared_ptr<ProceduralPlanetComponent> proceduralPlanetComp;
        boost::shared_ptr<PlanetTerraComponent> terraComp;
        if (nullptr != planetGo)
        {
            proceduralPlanetComp = NOWA::makeStrongPtr(planetGo->getComponent<ProceduralPlanetComponent>());
            terraComp = NOWA::makeStrongPtr(planetGo->getComponent<PlanetTerraComponent>());
        }

        // Diagnostic every 2 s: which camera position is used, which planet, inside or not
        this->atmosphereDiagTimer -= dt;
        const bool logDiag = this->atmosphereDiagTimer <= 0.0f;
        if (true == logDiag)
        {
            this->atmosphereDiagTimer = 2.0f;
        }

        if (nullptr == proceduralPlanetComp || nullptr == terraComp || false == proceduralPlanetComp->getAtmosphereEnabled())
        {
            if (true == logDiag)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
                    "[UniversumComponent] Atmosphere diag: no planet with atmosphere, render camera " + Ogre::StringConverter::toString(cameraPosition) + " camera game object " + Ogre::StringConverter::toString(this->diagCameraGameObjectPosition));
            }
            if (true == this->atmosphereShaderActive)
            {
                this->applyAtmosphereShaderConstants(false, Ogre::Vector3::ZERO, Ogre::Vector4::ZERO, Ogre::Vector3::UNIT_Y, 0.0f, Ogre::Vector3::ZERO, Ogre::Vector3::ZERO, 0.0f, std::vector<ExtraAtmosphere>());
                this->atmosphereShaderActive = false;
            }
            this->updatePlanetHazeNode(false);
            // No planet with atmosphere: no clouds (a CloudsComponent would otherwise draw its world-Y layer in space)
            this->applyCloudShellConstants(Ogre::Vector4(0.0f, 0.0f, 0.0f, -1.0f), Ogre::Quaternion::IDENTITY, Ogre::Vector4::ZERO, true);
            this->cloudShellActive = true;
            this->logCloudShellState("none: no planet with atmosphere found");
            this->restoreHiddenSun();
            return;
        }

        const Ogre::Real planetRadius = terraComp->getRadius();
        const Ogre::Real atmosphereRadius = planetRadius + proceduralPlanetComp->getAtmosphereHeight();
        const Ogre::Vector3 centreRelativeToCamera = atmosphereBody->currentPosition - cameraPosition;
        const bool cameraInside = centreRelativeToCamera.length() < atmosphereRadius;

        // Inside the atmosphere the sky draws the (faked) sun disk, the sun game object would stand at its real place: hidden meanwhile
        if (true == cameraInside && nullptr != atmosphereSystem && 0ul == this->hiddenSunGameObjectId)
        {
            GameObjectPtr sunGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(atmosphereSystem->sunId);
            if (nullptr != sunGo && true == sunGo->isVisible())
            {
                sunGo->setVisible(false);
                this->hiddenSunGameObjectId = atmosphereSystem->sunId;
            }
        }
        else if (false == cameraInside)
        {
            this->restoreHiddenSun();
        }

        const Ogre::Real nearestFarBlend = getFarLookBlend(atmosphereBody->currentPosition, atmosphereRadius);
        const Ogre::Vector3 nearestSunDirection = getFarLookSunDirection(atmosphereBody->currentPosition, sunDirection, nearestFarBlend);

        // x = planet radius, y = atmosphere radius, z = scale height (a quarter of the atmosphere), w = intensity (40 = tuned for sun power ~3)
        const Ogre::Vector4 radii(planetRadius, atmosphereRadius, proceduralPlanetComp->getAtmosphereHeight() * 0.25f, 40.0f * proceduralPlanetComp->getAtmosphereBrightness() * (1.0f + (FarLookIntensity - 1.0f) * nearestFarBlend));

        // Phase 3: haze on objects (PlanetHaze compositor node). The atmosphere of these planets is scaled down a lot (600 m instead of 100 km),
        // with the full sky coefficients the ground would turn blue after 100 m. So the haze on objects uses thinner air near the ground
        // (~20 % at 1 km) and nearly the full coefficients from high above / space, where it gives the planet disk its blue veil.
        const Ogre::Real cameraAltitude = centreRelativeToCamera.length() - planetRadius;
        Ogre::Real altitudeBlend = Ogre::Math::Clamp(cameraAltitude / (2.0f * proceduralPlanetComp->getAtmosphereHeight()), 0.0f, 1.0f);
        altitudeBlend = altitudeBlend * altitudeBlend * (3.0f - 2.0f * altitudeBlend);
        Ogre::Real hazeScale = proceduralPlanetComp->getAtmosphereHaze() * (0.06f + (0.7f - 0.06f) * altitudeBlend);

        // The blue veil on the planet disk fades in while the ship flies towards the planet (HazeFadeOutAt .. HazeFullAt atmosphere radii),
        // instead of switching on at once: the atmosphere covers the disk long before the ship arrives.
        const Ogre::Real HazeFullAt = 8.0f;
        const Ogre::Real HazeFadeOutAt = 25.0f;
        const Ogre::Real hazeRadii = centreRelativeToCamera.length() / std::max(atmosphereRadius, 1.0f);
        Ogre::Real hazeFade = Ogre::Math::Clamp((HazeFadeOutAt - hazeRadii) / (HazeFadeOutAt - HazeFullAt), 0.0f, 1.0f);
        hazeFade = hazeFade * hazeFade * (3.0f - 2.0f * hazeFade);
        hazeScale *= hazeFade;

        if (true == logDiag)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
                "[UniversumComponent] Atmosphere diag: planet '" + planetGo->getName() + "' orbit centre " + Ogre::StringConverter::toString(atmosphereBody->currentPosition) + " game object " +
                    Ogre::StringConverter::toString(planetGo->getPosition()) + " | render camera " + Ogre::StringConverter::toString(cameraPosition) + " camera game object " + Ogre::StringConverter::toString(this->diagCameraGameObjectPosition) +
                    " (apart " + Ogre::StringConverter::toString(cameraPosition.distance(this->diagCameraGameObjectPosition)) + " m) | distance to centre " + Ogre::StringConverter::toString(centreRelativeToCamera.length()) + " planet radius " +
                    Ogre::StringConverter::toString(planetRadius) + " atmosphere radius " + Ogre::StringConverter::toString(atmosphereRadius) + " inside " + Ogre::StringConverter::toString(cameraInside) + " haze " +
                    Ogre::StringConverter::toString(hazeScale) + " sun dir " + Ogre::StringConverter::toString(sunDirection.normalisedCopy()));
        }

        // The next nearest planets: glow only. Their sun direction is the real one (from the planet to the sun of its system), the faked
        // day/night sun of the landing planet only applies to the nearest planet.
        std::vector<ExtraAtmosphere> extraAtmospheres;
        for (unsigned long extraId : this->atmosphereExtraPlanetIds)
        {
            for (SolarSystem& system : this->solarSystems)
            {
                for (OrbitalBody& planet : system.planets)
                {
                    if (planet.gameObjectId != extraId)
                    {
                        continue;
                    }
                    GameObjectPtr extraGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(extraId);
                    if (nullptr == extraGo)
                    {
                        continue;
                    }
                    auto extraProceduralComp = NOWA::makeStrongPtr(extraGo->getComponent<ProceduralPlanetComponent>());
                    auto extraTerraComp = NOWA::makeStrongPtr(extraGo->getComponent<PlanetTerraComponent>());
                    if (nullptr == extraProceduralComp || nullptr == extraTerraComp || false == extraProceduralComp->getAtmosphereEnabled())
                    {
                        continue;
                    }
                    GameObjectPtr sunGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(system.sunId);
                    Ogre::Vector3 toSun = this->getSunWorldPosition(system, sunGo) - planet.currentPosition;
                    if (toSun.squaredLength() < 0.0001f)
                    {
                        toSun = sunDirection;
                    }
                    toSun.normalise();

                    ExtraAtmosphere extra;
                    extra.centre = planet.currentPosition;
                    const Ogre::Real extraRadius = extraTerraComp->getRadius();
                    const Ogre::Real extraHeight = extraProceduralComp->getAtmosphereHeight();
                    const Ogre::Real extraAtmosphereRadius = extraRadius + extraHeight;
                    const Ogre::Real extraFarBlend = getFarLookBlend(planet.currentPosition, extraAtmosphereRadius);
                    const Ogre::Vector3 extraSunDirection = getFarLookSunDirection(planet.currentPosition, toSun, extraFarBlend);

                    // Tiny planets (a few pixels) fade their glow out, so a planet that drops out of the glow slots does not switch off visibly.
                    // Apparent size = atmosphere radius / distance: 0.004 is ~4 px, 0.012 ~14 px at 1280 px and 60 degree field of view.
                    const Ogre::Real apparentSize = extraAtmosphereRadius / std::max((planet.currentPosition - cameraPosition).length(), 1.0f);
                    Ogre::Real sizeFade = Ogre::Math::Clamp((apparentSize - 0.004f) / (0.012f - 0.004f), 0.0f, 1.0f);
                    sizeFade = sizeFade * sizeFade * (3.0f - 2.0f * sizeFade);

                    extra.radii = Ogre::Vector4(extraRadius, extraAtmosphereRadius, extraHeight * 0.25f, 40.0f * extraProceduralComp->getAtmosphereBrightness() * (1.0f + (FarLookIntensity - 1.0f) * extraFarBlend) * sizeFade);
                    extra.sunDirection = Ogre::Vector4(extraSunDirection.x, extraSunDirection.y, extraSunDirection.z, extraProceduralComp->getAtmosphereDensity());
                    extra.color = extraProceduralComp->getAtmosphereColor();
                    extra.sunset = extraProceduralComp->getSunsetColor();
                    extraAtmospheres.push_back(extra);
                }
            }
        }

        this->applyAtmosphereShaderConstants(true, atmosphereBody->currentPosition, radii, nearestSunDirection, proceduralPlanetComp->getAtmosphereDensity(), proceduralPlanetComp->getAtmosphereColor(), proceduralPlanetComp->getSunsetColor(),
            hazeScale, extraAtmospheres);
        this->atmosphereShaderActive = true;

        // The haze pass only runs while the veil is faded in (hazeFade above), far away the planet is a few pixels
        this->updatePlanetHazeNode(hazeScale > 0.0f);

        // Phase 4: cloud shell of this planet for the CloudsComponent shader (only drawn if the scene has a CloudsComponent).
        // w = -1: planet without clouds, the shader draws nothing.
        if (true == proceduralPlanetComp->getCloudsEnabled())
        {
            const Ogre::Real cloudBottom = std::min(proceduralPlanetComp->getCloudBottom(), proceduralPlanetComp->getCloudTop());
            const Ogre::Real cloudTop = std::max(proceduralPlanetComp->getCloudBottom(), proceduralPlanetComp->getCloudTop());
            const Ogre::Vector4 planetCentre(atmosphereBody->currentPosition.x, atmosphereBody->currentPosition.y, atmosphereBody->currentPosition.z, 1.0f);
            const Ogre::Vector4 shell(planetRadius + cloudBottom, planetRadius + std::max(cloudTop, cloudBottom + 1.0f), proceduralPlanetComp->getCloudCoverage(), 0.0f);
            // The noise is sampled planet-local: the clouds turn with the planet
            this->applyCloudShellConstants(planetCentre, planetGo->getOrientation().Inverse(), shell, true);
            this->logCloudShellState("planet '" + planetGo->getName() + "' shell radius " + Ogre::StringConverter::toString(shell.x) + " .. " + Ogre::StringConverter::toString(shell.y) + " coverage " + Ogre::StringConverter::toString(shell.z));
        }
        else
        {
            this->applyCloudShellConstants(Ogre::Vector4(0.0f, 0.0f, 0.0f, -1.0f), Ogre::Quaternion::IDENTITY, Ogre::Vector4::ZERO, true);
            this->logCloudShellState("none: planet '" + planetGo->getName() + "' has Clouds off");
        }
        this->cloudShellActive = true;
    }

    void UniversumComponent::logCloudShellState(const Ogre::String& state)
    {
        if (state == this->lastCloudShellState)
        {
            return;
        }
        this->lastCloudShellState = state;
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[UniversumComponent] Cloud shell: " + state);
    }

    void UniversumComponent::applyCloudShellConstants(const Ogre::Vector4& planetCentre, const Ogre::Quaternion& inversePlanetOrientation, const Ogre::Vector4& shell, bool persistent)
    {
        const Ogre::Vector4 rotation(inversePlanetOrientation.x, inversePlanetOrientation.y, inversePlanetOrientation.z, inversePlanetOrientation.w);

        // Same pattern as the atmosphere: persistent closure, written every render frame. The CloudsComponent writes its own constants
        // into the same materials, these three are only written here.
        auto closureFunction = [planetCentre, rotation, shell](Ogre::Real)
        {
            static const char* cloudMaterialNames[] = {"Postprocess/Clouds", "Postprocess/CloudsMsaa"};
            for (const char* cloudMaterialName : cloudMaterialNames)
            {
                Ogre::MaterialPtr cloudMaterial = Ogre::MaterialManager::getSingleton().getByName(cloudMaterialName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
                if (true == cloudMaterial.isNull() || 0 == cloudMaterial->getNumTechniques() || 0 == cloudMaterial->getTechnique(0)->getNumPasses())
                {
                    continue;
                }
                Ogre::Pass* cloudPass = cloudMaterial->getTechnique(0)->getPass(0);
                if (false == cloudPass->hasFragmentProgram())
                {
                    continue;
                }
                Ogre::GpuProgramParametersSharedPtr cloudParams = cloudPass->getFragmentProgramParameters();
                cloudParams->setIgnoreMissingParams(true);
                cloudParams->setNamedConstant("cloudPlanetCentre", planetCentre);
                cloudParams->setNamedConstant("cloudPlanetRotation", rotation);
                cloudParams->setNamedConstant("cloudPlanetShell", shell);
            }
        };

        const Ogre::String closureId = this->gameObjectPtr->getName() + "::clouds";
        if (true == persistent)
        {
            NOWA::GraphicsModule::getInstance()->updateTrackedClosure(closureId, closureFunction, false);
        }
        else
        {
            // Switch off once (reset): zero = the old world-Y layer
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(closureId);
            NOWA::GraphicsModule::RenderCommand renderCommand = [closureFunction]()
            {
                closureFunction(0.0f);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "UniversumComponent::applyCloudShellConstants");
        }
    }

    void UniversumComponent::updatePlanetHazeNode(bool wanted)
    {
        WorkspaceBaseComponent* workspaceComponent = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getPrimaryWorkspaceComponent();
        Ogre::CompositorWorkspace* workspace = (nullptr != workspaceComponent) ? workspaceComponent->getWorkspace() : nullptr;
        if (nullptr == workspace)
        {
            this->hazeWorkspace = nullptr;
            this->hazeNodeEnabled = false;
            return;
        }

        // An MSAA workspace has a multisampled depthTexture, which needs its own shader (node PlanetHazeMsaa), like the Fog effect
        const bool msaa = true == workspaceComponent->getUseMSAA() && workspaceComponent->getMSAA() > 1;

        // A new workspace (camera switch, workspace rebuilt) starts with all postprocess nodes disabled: compare the pointer too
        if (workspace == this->hazeWorkspace && wanted == this->hazeNodeEnabled && msaa == this->hazeNodeMsaa)
        {
            return;
        }

        const Ogre::String usedNode = (true == msaa) ? "PlanetHazeMsaa" : "PlanetHaze";
        const Ogre::String unusedNode = (true == msaa) ? "PlanetHaze" : "PlanetHazeMsaa";

        if (false == workspaceComponent->setPostprocessNodeEnabled(usedNode, wanted, unusedNode) && true == wanted)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] Compositor node '" + usedNode + "' not found, no haze on objects. Is PlanetHazeCompositorNode.compositor in media/NOWA/Scripts/planetatmosphere?");
        }

        this->hazeWorkspace = workspace;
        this->hazeNodeEnabled = wanted;
        this->hazeNodeMsaa = msaa;
    }

    void UniversumComponent::applyAtmosphereShaderConstants(bool enabled, const Ogre::Vector3& planetCentre, const Ogre::Vector4& radii, const Ogre::Vector3& sunDirection, Ogre::Real density, const Ogre::Vector3& atmosphereColor,
        const Ogre::Vector3& sunsetColor, Ogre::Real hazeScale, const std::vector<ExtraAtmosphere>& extraAtmospheres)
    {
        // Copied for the closure (at most MaxExtraAtmospheres), switched off completely together with the main atmosphere
        std::vector<ExtraAtmosphere> extras;
        if (true == enabled)
        {
            const size_t extraCount = (extraAtmospheres.size() < MaxExtraAtmospheres) ? extraAtmospheres.size() : MaxExtraAtmospheres;
            extras.assign(extraAtmospheres.begin(), extraAtmospheres.begin() + extraCount);
        }
        // w of atmoCentre = on/off, w of atmoColor = draw the sun disk (only from inside, from space the sun game object is visible).
        // Both are made relative to the rendering camera in the closure (render thread, exact camera of the frame).
        const Ogre::Vector4 atmoRadii = radii;
        const Ogre::Vector4 atmoSunDir(sunDirection.x, sunDirection.y, sunDirection.z, density);
        const Ogre::Vector3 atmosphereColour = atmosphereColor;
        const Ogre::Vector4 atmoSunset(sunsetColor.x, sunsetColor.y, sunsetColor.z, 0.0f);
        // x = haze scale for objects (0 = no haze), yzw reserved
        const Ogre::Vector4 atmoHaze(true == enabled ? hazeScale : 0.0f, 0.0f, 0.0f, 0.0f);
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();

        // Persistent closure: written every render frame with the latest values (re-registered every logic frame, see the sun light closure)
        auto closureFunction = [enabled, planetCentre, atmoRadii, atmoSunDir, atmosphereColour, atmoSunset, atmoHaze, camera, extras](Ogre::Real)
        {
            const Ogre::Vector3 centreRelativeToCamera = (nullptr != camera && true == enabled) ? planetCentre - camera->getDerivedPosition() : Ogre::Vector3::ZERO;
            const bool cameraInside = true == enabled && centreRelativeToCamera.length() < atmoRadii.y;
            const Ogre::Vector4 atmoCentre(centreRelativeToCamera.x, centreRelativeToCamera.y, centreRelativeToCamera.z, true == enabled ? 1.0f : 0.0f);
            const Ogre::Vector4 atmoColor(atmosphereColour.x, atmosphereColour.y, atmosphereColour.z, (true == cameraInside) ? 1.0f : 0.0f);

            // Phase 3: same constants for the haze pass (PlanetHaze compositor node), plus the camera relative inverse view projection.
            // Rotation only: the reconstructed position is relative to the camera, so no precision is lost at planet coordinates (~40 km).
            Ogre::Matrix4 invViewProjRot = Ogre::Matrix4::IDENTITY;
            if (nullptr != camera)
            {
                Ogre::Matrix4 viewRot = camera->getViewMatrix();
                viewRot.setTrans(Ogre::Vector3::ZERO);
                invViewProjRot = (camera->getProjectionMatrixWithRSDepth() * viewRot).inverse();
            }
            static const char* hazeMaterialNames[] = {"Postprocess/PlanetHaze", "Postprocess/PlanetHazeMsaa"};
            for (const char* hazeMaterialName : hazeMaterialNames)
            {
                Ogre::MaterialPtr hazeMaterial = Ogre::MaterialManager::getSingleton().getByName(hazeMaterialName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
                if (true == hazeMaterial.isNull() || 0 == hazeMaterial->getNumTechniques() || 0 == hazeMaterial->getTechnique(0)->getNumPasses())
                {
                    continue;
                }
                Ogre::Pass* hazePass = hazeMaterial->getTechnique(0)->getPass(0);
                if (false == hazePass->hasFragmentProgram())
                {
                    continue;
                }
                Ogre::GpuProgramParametersSharedPtr hazeParams = hazePass->getFragmentProgramParameters();
                // A uniform the compiler optimised away must not throw
                hazeParams->setIgnoreMissingParams(true);
                hazeParams->setNamedConstant("invViewProjRot", invViewProjRot);
                hazeParams->setNamedConstant("atmoCentre", atmoCentre);
                hazeParams->setNamedConstant("atmoRadii", atmoRadii);
                hazeParams->setNamedConstant("atmoSunDir", atmoSunDir);
                hazeParams->setNamedConstant("atmoColor", atmoColor);
                hazeParams->setNamedConstant("atmoSunset", atmoSunset);
                hazeParams->setNamedConstant("atmoHaze", atmoHaze);
            }

            Ogre::MaterialPtr skyMaterial = Ogre::MaterialManager::getSingleton().getByName("NOWASkyPostprocess", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
            if (true == skyMaterial.isNull() || 0 == skyMaterial->getNumTechniques())
            {
                return;
            }
            Ogre::Technique* technique = skyMaterial->getTechnique(0);
            if (0 == technique->getNumPasses())
            {
                return;
            }
            Ogre::Pass* pass = technique->getPass(0);
            if (false == pass->hasFragmentProgram())
            {
                return;
            }
            Ogre::GpuProgramParametersSharedPtr psParams = pass->getFragmentProgramParameters();
            if (nullptr == psParams->_findNamedConstantDefinition("atmoCentre"))
            {
                return;
            }
            psParams->setNamedConstant("atmoCentre", atmoCentre);
            psParams->setNamedConstant("atmoRadii", atmoRadii);
            psParams->setNamedConstant("atmoSunDir", atmoSunDir);
            psParams->setNamedConstant("atmoColor", atmoColor);
            psParams->setNamedConstant("atmoSunset", atmoSunset);

            // Further planets: glow only (atmoCentreN.w = 0 switches a slot off). An older shader without the slots is left alone.
            if (nullptr == psParams->_findNamedConstantDefinition("atmoCentre1"))
            {
                return;
            }
            static const char* extraCentreNames[] = {"atmoCentre1", "atmoCentre2", "atmoCentre3"};
            static const char* extraRadiiNames[] = {"atmoRadii1", "atmoRadii2", "atmoRadii3"};
            static const char* extraSunDirNames[] = {"atmoSunDir1", "atmoSunDir2", "atmoSunDir3"};
            static const char* extraColorNames[] = {"atmoColor1", "atmoColor2", "atmoColor3"};
            static const char* extraSunsetNames[] = {"atmoSunset1", "atmoSunset2", "atmoSunset3"};
            psParams->setIgnoreMissingParams(true);
            for (size_t i = 0; i < MaxExtraAtmospheres; ++i)
            {
                if (i < extras.size() && nullptr != camera)
                {
                    const ExtraAtmosphere& extra = extras[i];
                    const Ogre::Vector3 extraCentre = extra.centre - camera->getDerivedPosition();
                    psParams->setNamedConstant(extraCentreNames[i], Ogre::Vector4(extraCentre.x, extraCentre.y, extraCentre.z, 1.0f));
                    psParams->setNamedConstant(extraRadiiNames[i], extra.radii);
                    psParams->setNamedConstant(extraSunDirNames[i], extra.sunDirection);
                    psParams->setNamedConstant(extraColorNames[i], Ogre::Vector4(extra.color.x, extra.color.y, extra.color.z, 0.0f));
                    psParams->setNamedConstant(extraSunsetNames[i], Ogre::Vector4(extra.sunset.x, extra.sunset.y, extra.sunset.z, 0.0f));
                }
                else
                {
                    psParams->setNamedConstant(extraCentreNames[i], Ogre::Vector4::ZERO);
                }
            }
        };

        const Ogre::String closureId = this->gameObjectPtr->getName() + "::atmosphere";
        if (true == enabled)
        {
            NOWA::GraphicsModule::getInstance()->updateTrackedClosure(closureId, closureFunction, false);
        }
        else
        {
            // Switch off once: remove the per frame closure and write w = 0
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(closureId);
            NOWA::GraphicsModule::RenderCommand renderCommand = [closureFunction]()
            {
                closureFunction(0.0f);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "UniversumComponent::applyAtmosphereShaderConstants");
        }
    }

    void UniversumComponent::restoreHiddenSun(void)
    {
        if (0ul == this->hiddenSunGameObjectId)
        {
            return;
        }
        GameObjectPtr sunGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->hiddenSunGameObjectId);
        if (nullptr != sunGo)
        {
            sunGo->setVisible(true);
        }
        this->hiddenSunGameObjectId = 0ul;
    }

    // =========================================================================
    //  Lua delegation -- react callbacks + call dispatchers
    // =========================================================================

    // =========================================================================
    //  Ship parts (walkable ship, see setShipParts)
    // =========================================================================

    void UniversumComponent::setShipParts(GameObject* flightGameObject, const Ogre::String& tagName)
    {
        const unsigned long flightId = (nullptr != flightGameObject) ? flightGameObject->getId() : 0ul;
        if (flightId == this->shipFlightGameObjectId && tagName == this->shipPartsTagName && false == this->shipParts.empty())
        {
            // Already set (the ship script may call this again, e.g. after its game object was shown again)
            return;
        }

        if (true == this->shipPartsAttached)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] setShipParts ignored: the ship parts are attached to the flight body right now.");
            return;
        }

        this->shipParts.clear();
        this->shipFlightGameObjectId = 0ul;
        this->shipPartsTagName.clear();
        this->shipPartsRegisteredBodyId = 0ul;
        this->shipPiloted = false;

        if (nullptr == flightGameObject || true == tagName.empty())
        {
            return;
        }

        // Pose at simulation start: a part that is a surface object has it in its SurfaceObject entry (it may be hidden somewhere else right now)
        auto findSavedPose = [this](unsigned long gameObjectId, Ogre::Vector3& outPosition, Ogre::Quaternion& outOrientation) -> bool
        {
            for (const SolarSystem& system : this->solarSystems)
            {
                for (const OrbitalBody& planet : system.planets)
                {
                    for (const SurfaceObject& so : planet.surfaceObjects)
                    {
                        if (so.gameObjectId == gameObjectId)
                        {
                            outPosition = so.savedWorldPosition;
                            outOrientation = so.savedWorldOrientation;
                            return true;
                        }
                    }
                }
                for (const auto& moonPair : system.moons)
                {
                    for (const SurfaceObject& so : moonPair.second.surfaceObjects)
                    {
                        if (so.gameObjectId == gameObjectId)
                        {
                            outPosition = so.savedWorldPosition;
                            outOrientation = so.savedWorldOrientation;
                            return true;
                        }
                    }
                }
            }
            return false;
        };

        this->shipFlightGameObjectId = flightId;
        this->shipPartsTagName = tagName;

        if (false == findSavedPose(flightId, this->shipFlightSavedPosition, this->shipFlightSavedOrientation))
        {
            this->shipFlightSavedPosition = flightGameObject->getPosition();
            this->shipFlightSavedOrientation = flightGameObject->getOrientation();
        }

        // Released state: the character walks inside the convex hull of the flight body, so it must not be in the Newton world
        auto flightPhysicsComp = NOWA::makeStrongPtr(flightGameObject->getComponent<PhysicsComponent>());
        if (nullptr != flightPhysicsComp)
        {
            this->shipFlightSavedCollidable = flightPhysicsComp->getCollidable();
            this->shipFlightSavedActivated = flightPhysicsComp->isActivated();
        }
        this->setShipFlightBodyInWorld(flightGameObject, false);

        std::vector<GameObjectPtr> partGameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromTagName(tagName);
        for (const GameObjectPtr& partGo : partGameObjects)
        {
            if (nullptr == partGo || partGo->getId() == flightId || nullptr == partGo->getSceneNode())
            {
                continue;
            }

            ShipPart part;
            part.gameObjectId = partGo->getId();
            part.sceneNode = partGo->getSceneNode();
            if (false == findSavedPose(part.gameObjectId, part.savedWorldPosition, part.savedWorldOrientation))
            {
                part.savedWorldPosition = partGo->getPosition();
                part.savedWorldOrientation = partGo->getOrientation();
            }
            // The ship is rigid: every part keeps this pose in the ship (doors closed, as placed)
            const Ogre::Quaternion flightInverseOrientation = this->shipFlightSavedOrientation.Inverse();
            part.localPosition = flightInverseOrientation * (part.savedWorldPosition - this->shipFlightSavedPosition);
            part.localOrientation = flightInverseOrientation * part.savedWorldOrientation;
            this->shipParts.push_back(part);
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[UniversumComponent] Ship parts set: flight body " + flightGameObject->getName() + ", TagName " + tagName + ", parts: " + Ogre::StringConverter::toString(this->shipParts.size()));
    }

    void UniversumComponent::setShipFlightBodyInWorld(GameObject* flightGo, bool inWorld)
    {
        if (nullptr == flightGo)
        {
            return;
        }
        auto flightPhysicsComp = NOWA::makeStrongPtr(flightGo->getComponent<PhysicsComponent>());
        if (nullptr == flightPhysicsComp)
        {
            return;
        }
        if (true == inWorld)
        {
            flightPhysicsComp->setActivated(true);
            flightPhysicsComp->setCollidable(true);
        }
        else
        {
            flightPhysicsComp->setCollidable(false);
            flightPhysicsComp->setActivated(false);
        }
    }

    void UniversumComponent::setShipPiloted(bool piloted)
    {
        this->shipPiloted = piloted;
    }

    bool UniversumComponent::getShipPiloted(void) const
    {
        return this->shipPiloted;
    }

    bool UniversumComponent::areShipPartsAttached(void) const
    {
        return this->shipPartsAttached;
    }

    void UniversumComponent::setShipLandingHeight(Ogre::Real landingHeight)
    {
        this->shipLandingHeight = std::max(0.0f, landingHeight);
    }

    Ogre::Real UniversumComponent::getShipLandingHeight(void) const
    {
        return this->shipLandingHeight;
    }

    void UniversumComponent::setShipLandingFootprint(Ogre::Real halfWidth, Ogre::Real halfLength)
    {
        this->shipLandingHalfWidth = std::max(0.0f, halfWidth);
        this->shipLandingHalfLength = std::max(0.0f, halfLength);
    }

    Ogre::Vector2 UniversumComponent::getShipLandingFootprint(void) const
    {
        return Ogre::Vector2(this->shipLandingHalfWidth, this->shipLandingHalfLength);
    }

    bool UniversumComponent::computeShipGroundPose(const Ogre::Vector3& shipPosition, const Ogre::Quaternion& uprightOrientation, const Ogre::Vector3& radialUp, Ogre::Real settleHeight, Ogre::Vector3& outPosition, Ogre::Quaternion& outOrientation)
    {
        if (this->shipLandingHalfWidth <= 0.0f || this->shipLandingHalfLength <= 0.0f)
        {
            return false;
        }

        GameObjectPtr bodyGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->landedOnBodyId);
        if (nullptr == bodyGo)
        {
            return false;
        }
        auto terraComp = NOWA::makeStrongPtr(bodyGo->getComponent<PlanetTerraComponent>());
        if (nullptr == terraComp)
        {
            return false;
        }

        // Steepest ground the ship is tilted onto. On steeper ground it stays at this tilt, standing on the highest foot.
        const Ogre::Radian maxTilt = Ogre::Degree(25.0f);

        // Feet in the ship frame (flight body origin, y up, z forward): front right, front left, back right, back left, centre (belly)
        const Ogre::Real w = this->shipLandingHalfWidth;
        const Ogre::Real l = this->shipLandingHalfLength;
        const Ogre::Vector3 feet[5] = {Ogre::Vector3(w, 0.0f, l), Ogre::Vector3(-w, 0.0f, l), Ogre::Vector3(w, 0.0f, -l), Ogre::Vector3(-w, 0.0f, -l), Ogre::Vector3::ZERO};

        Ogre::Quaternion orientation = uprightOrientation;
        Ogre::Vector3 up = radialUp;
        Ogre::Vector3 ground[5];

        // Pass 0 and 1: ground under the feet -> ground normal -> tilt. Pass 2: ground under the feet at the final tilt (for the height).
        for (int pass = 0; pass < 3; ++pass)
        {
            for (int i = 0; i < 5; ++i)
            {
                const Ogre::Vector3 footWorld = shipPosition + orientation * feet[i];
                const Ogre::Vector3 direction = footWorld - this->landingBodyCentre;
                Ogre::Vector3 groundNormal = Ogre::Vector3::UNIT_Y;
                if (direction.squaredLength() < 1e-6f || false == terraComp->sampleHeightAndNormalAtDirection(direction.normalisedCopy(), ground[i], groundNormal))
                {
                    return false;
                }
            }

            if (2 == pass)
            {
                break;
            }

            // Ground normal from the two diagonals of the footprint (front left - back right) x (front right - back left)
            Ogre::Vector3 normal = (ground[1] - ground[2]).crossProduct(ground[0] - ground[3]);
            if (normal.squaredLength() < 1e-8f)
            {
                normal = radialUp;
            }
            normal.normalise();
            if (normal.dotProduct(radialUp) < 0.0f)
            {
                normal = -normal;
            }

            const Ogre::Radian tilt = radialUp.angleBetween(normal);
            if (tilt > maxTilt)
            {
                Ogre::Vector3 axis = radialUp.crossProduct(normal);
                if (axis.squaredLength() > 1e-8f)
                {
                    axis.normalise();
                    normal = Ogre::Quaternion(maxTilt, axis) * radialUp;
                }
                else
                {
                    normal = radialUp;
                }
            }

            up = normal;
            orientation = radialUp.getRotationTo(up) * uprightOrientation;
        }

        // Lower along the radial direction (the ship keeps its place over the ground) until the highest foot stands on the ground:
        // foot i at ship position p = shipPosition + radialUp * t is above its ground when dot(p + orientation * foot - up * settleHeight - ground, up) >= 0.
        const Ogre::Real radialDotUp = std::max(0.2f, radialUp.dotProduct(up));
        Ogre::Real t = -std::numeric_limits<Ogre::Real>::max();
        for (int i = 0; i < 5; ++i)
        {
            const Ogre::Vector3 footAtStart = shipPosition + orientation * feet[i] - up * settleHeight;
            const Ogre::Real needed = -(footAtStart - ground[i]).dotProduct(up) / radialDotUp;
            t = std::max(t, needed);
        }

        outPosition = shipPosition + radialUp * t;
        outOrientation = orientation;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Ship ground pose: footprint " + Ogre::StringConverter::toString(w) + " x " + Ogre::StringConverter::toString(l) +
                                                                               " tilt=" + Ogre::StringConverter::toString(Ogre::Degree(radialUp.angleBetween(up)).valueDegrees()) + " deg position=" + Ogre::StringConverter::toString(outPosition) +
                                                                               " lowered by " + Ogre::StringConverter::toString(-t));
        return true;
    }

    void UniversumComponent::endLandingPassThrough(void)
    {
        if (false == this->landingPassThrough)
        {
            return;
        }
        this->landingPassThrough = false;

        GameObjectPtr flightGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->shipFlightGameObjectId);
        if (nullptr == flightGo)
        {
            return;
        }
        auto flightPhysicsComp = NOWA::makeStrongPtr(flightGo->getComponent<PhysicsComponent>());
        if (nullptr != flightPhysicsComp)
        {
            flightPhysicsComp->setCollidable(true);
        }
    }

    Ogre::String UniversumComponent::getLandingStateName(void) const
    {
        switch (this->landingState)
        {
        case LandingState::APPROACHING:
            return "Approaching";
        case LandingState::LANDING:
            return "Landing";
        case LandingState::LANDED:
            return "Landed";
        case LandingState::TAKING_OFF:
            return "TakingOff";
        default:
            return "None";
        }
    }

    void UniversumComponent::updateShipParts(void)
    {
        if (0ul == this->shipFlightGameObjectId || true == this->shipParts.empty())
        {
            return;
        }

        GameObjectPtr flightGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->shipFlightGameObjectId);
        if (nullptr == flightGo)
        {
            return;
        }

        // Attached only while the piloted ship flies near a planet or moon. In the inverse free flight the flight body stands still
        // (the universe moves) and after the landing it stands on the ground: then the parts are released and can be walked on.
        const bool isPlayerShip = this->playerGameObjectId->getULong() == this->shipFlightGameObjectId;
        const bool wantAttached = true == isPlayerShip && true == this->shipPiloted && false == this->freeFlightActive && LandingState::LANDED != this->landingState;

        // [SHIP-DIAG] Why does the flight body not move? Once per 120 updates (~1 s) while it is the player.
        if (true == isPlayerShip && 0 == (++this->shipDiagCounter % 120))
        {
            auto diagPhysicsComp = NOWA::makeStrongPtr(flightGo->getComponent<PhysicsActiveComponent>());
            Ogre::String diag = "[SHIP-DIAG] state=" + this->getLandingStateName() + " attached=" + Ogre::StringConverter::toString(this->shipPartsAttached) + " wantAttached=" + Ogre::StringConverter::toString(wantAttached) +
                                " piloted=" + Ogre::StringConverter::toString(this->shipPiloted) + " freeFlight=" + Ogre::StringConverter::toString(this->freeFlightActive);
            if (nullptr != diagPhysicsComp && nullptr != diagPhysicsComp->getBody())
            {
                const Ogre::Vector3 bodyPosition = diagPhysicsComp->getPosition();
                const Ogre::Real distToSurface = (bodyPosition - this->landingBodyCentre).length() - this->landingBodyRadius;
                diag += " compActivated=" + Ogre::StringConverter::toString(diagPhysicsComp->isActivated()) + " inWorld=" + Ogre::StringConverter::toString(diagPhysicsComp->getBody()->isInWorld()) +
                        " collidable=" + Ogre::StringConverter::toString(diagPhysicsComp->getCollidable()) + " mass=" + Ogre::StringConverter::toString(diagPhysicsComp->getMass()) + " bodyPos=" + Ogre::StringConverter::toString(bodyPosition) +
                        " goPos=" + Ogre::StringConverter::toString(flightGo->getPosition()) + " velocity=" + Ogre::StringConverter::toString(diagPhysicsComp->getVelocity()) +
                        " requiredVelocity=" + Ogre::StringConverter::toString(diagPhysicsComp->getCurrentForceForVelocity()) + " force=" + Ogre::StringConverter::toString(diagPhysicsComp->getForce()) +
                        " distToSurface=" + Ogre::StringConverter::toString(distToSurface) + " landingBodyRadius=" + Ogre::StringConverter::toString(this->landingBodyRadius);
            }
            else
            {
                diag += " no physics body";
            }
            // Why no free flight? (updateFreeFlight conditions)
            diag += " | inverseFreeFlightAttr=" + Ogre::StringConverter::toString(this->inverseFreeFlight->getBool()) + " useMotion=" + Ogre::StringConverter::toString(this->useMotion->getBool()) +
                    " playerOnSurface=" + Ogre::StringConverter::toString(this->playerOnSurface) + " pendingResume=" + Ogre::StringConverter::toString(this->pendingResumeBodyId) + " paused:";
            for (const SolarSystem& system : this->solarSystems)
            {
                if (false == system.hasSunUniversePosition)
                {
                    diag += " sunWithoutUniversePosition";
                }
                for (const OrbitalBody& planet : system.planets)
                {
                    if (true == planet.orbitalPaused)
                    {
                        diag += " planet " + Ogre::StringConverter::toString(planet.gameObjectId);
                    }
                }
                for (const auto& moonPair : system.moons)
                {
                    if (true == moonPair.second.orbitalPaused)
                    {
                        diag += " moon " + Ogre::StringConverter::toString(moonPair.second.gameObjectId);
                    }
                }
            }
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, diag);
        }

        if (wantAttached == this->shipPartsAttached)
        {
            return;
        }

        if (true == wantAttached)
        {
            // The ship leaves the body it stood on: its parts must not be hidden/placed with that body anymore
            this->removeShipPartsFromSurfaceObjects();
            this->attachShipParts(flightGo);
        }
        else
        {
            Ogre::Quaternion levelOrientation = Ogre::Quaternion::IDENTITY;
            bool levelled = false;
            if (true == this->freeFlightActive)
            {
                // The character walks with gravity along the world -Y axis in space, so the ship must stand upright in the world
                levelled = this->levelShipForFreeFlight(flightGo, levelOrientation);
            }
            // Landed on the ground fitted pose (see LANDING): the parts stand exactly there, not where the body drifted in the last physics step
            bool landedPose = false;
            Ogre::Vector3 landedPosition = Ogre::Vector3::ZERO;
            if (false == levelled && LandingState::LANDED == this->landingState && true == this->shipLandedPoseValid)
            {
                levelled = true;
                levelOrientation = this->shipLandedOrientation;
                landedPose = true;
                landedPosition = this->shipLandedPosition;
            }
            this->releaseShipParts(flightGo, levelled, levelOrientation, landedPose, landedPosition);
            if (LandingState::LANDED == this->landingState && 0ul != this->landedOnBodyId)
            {
                this->registerShipPartsOnBody(this->landedOnBodyId);
            }
        }
    }

    void UniversumComponent::attachShipParts(GameObjectPtr flightGo)
    {
        // 1. Physics of the parts off (removed from the Newton world) and no interpolated node transforms anymore,
        //    else the GraphicsModule would write the old world transform into the now local node transform every frame.
        for (const ShipPart& part : this->shipParts)
        {
            GameObjectPtr partGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(part.gameObjectId);
            if (nullptr == partGo)
            {
                continue;
            }
            auto physicsComp = NOWA::makeStrongPtr(partGo->getComponent<PhysicsComponent>());
            if (nullptr != physicsComp && nullptr != physicsComp->getBody())
            {
                physicsComp->setActivated(false);
            }
            NOWA::GraphicsModule::getInstance()->removeTrackedNode(part.sceneNode);
        }

        // 2. The flight body is back in the Newton world and collides (with the parts gone, nothing overlaps its convex hull)
        this->setShipFlightBodyInWorld(flightGo.get(), true);

        // 3. Nodes under the flight body node at their fixed pose in the ship (no read back of interpolated nodes, no drift)
        Ogre::SceneNode* flightNode = flightGo->getSceneNode();
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, flightNode]()
        {
            for (ShipPart& part : this->shipParts)
            {
                Ogre::SceneNode* node = part.sceneNode;
                if (nullptr == node || nullptr == node->getParentSceneNode() || flightNode == node->getParentSceneNode())
                {
                    continue;
                }

                if (false == part.staticCaptured)
                {
                    part.wasStatic = node->isStatic();
                    part.staticCaptured = true;
                }
                // A static node can not hang under a moving node (stale world AABB, culled)
                if (true == node->isStatic())
                {
                    node->setStatic(false);
                }

                part.originalParentNode = node->getParentSceneNode();
                part.originalParentNode->removeChild(node);
                flightNode->addChild(node);

                node->setPosition(part.localPosition);
                node->setOrientation(part.localOrientation);
                node->setInheritScale(false);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "UniversumComponent::attachShipParts");

        this->shipPartsAttached = true;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Ship parts attached to " + flightGo->getName() + ": " + Ogre::StringConverter::toString(this->shipParts.size()));
    }

    bool UniversumComponent::levelShipForFreeFlight(GameObjectPtr flightGo, Ogre::Quaternion& outLevelOrientation)
    {
        auto flightPhysicsComp = NOWA::makeStrongPtr(flightGo->getComponent<PhysicsActiveComponent>());
        if (nullptr == flightPhysicsComp || nullptr == flightPhysicsComp->getBody())
        {
            return false;
        }

        const Ogre::Vector3 pivot = flightPhysicsComp->getPosition();
        const Ogre::Quaternion orientation = flightPhysicsComp->getOrientation();

        // Shortest rotation that brings the up axis of the ship to the world up axis (heading kept as well as possible)
        const Ogre::Vector3 shipUp = orientation * Ogre::Vector3::UNIT_Y;
        const Ogre::Quaternion levelRotation = shipUp.getRotationTo(Ogre::Vector3::UNIT_Y, orientation * Ogre::Vector3::UNIT_Z);

        Ogre::Radian angle;
        Ogre::Vector3 axis;
        levelRotation.ToAngleAxis(angle, axis);
        if (Ogre::Math::Abs(angle.valueRadians()) < 0.001f)
        {
            return false;
        }

        // The ship is turned upright and the universe turned by the same rotation around the ship: nothing changes relative to the ship
        Ogre::Quaternion levelOrientation = levelRotation * orientation;
        levelOrientation.normalise();
        flightPhysicsComp->setOrientation(levelOrientation);

        this->universeFrameOrientation = levelRotation * this->universeFrameOrientation;
        this->universeFrameOrientation.normalise();

        double relativeX = this->universeFramePositionX - static_cast<double>(pivot.x);
        double relativeY = this->universeFramePositionY - static_cast<double>(pivot.y);
        double relativeZ = this->universeFramePositionZ - static_cast<double>(pivot.z);
        rotateVectorDouble(levelRotation, relativeX, relativeY, relativeZ);
        this->universeFramePositionX = static_cast<double>(pivot.x) + relativeX;
        this->universeFramePositionY = static_cast<double>(pivot.y) + relativeY;
        this->universeFramePositionZ = static_cast<double>(pivot.z) + relativeZ;

        this->applySkyRotation();
        this->placeSunsThroughFrame();

        // Same as on takeoff: the camera jumps with the ship instead of swinging around
        auto cameraComp = NOWA::makeStrongPtr(flightGo->getComponent<CameraBehaviorComponent>());
        if (nullptr != cameraComp)
        {
            cameraComp->snapToTarget();
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Ship levelled for the free flight by " + Ogre::StringConverter::toString(angle.valueDegrees()) + " degrees");

        outLevelOrientation = levelOrientation;
        return true;
    }

    void UniversumComponent::releaseShipParts(GameObjectPtr flightGo, bool overrideOrientation, const Ogre::Quaternion& orientation, bool overridePosition, const Ogre::Vector3& position)
    {
        // 1. Flight body out of the Newton world before the parts come back into it (its convex hull holds them)
        auto flightPhysicsComp = NOWA::makeStrongPtr(flightGo->getComponent<PhysicsComponent>());
        if (true == overridePosition && nullptr != flightPhysicsComp && nullptr != flightPhysicsComp->getBody())
        {
            // Once: the flight body stands where the ship was set down (the hull pose is taken from it again at the next takeoff)
            flightPhysicsComp->setPositionOrientation(position, true == overrideOrientation ? orientation : flightPhysicsComp->getOrientation());
        }
        this->setShipFlightBodyInWorld(flightGo.get(), false);

        // 2. Flight body node exactly to its body pose (the interpolated node may lag a frame behind), so the parts land exactly where the body is
        Ogre::SceneNode* flightNode = flightGo->getSceneNode();
        Ogre::Vector3 flightPosition = flightGo->getPosition();
        Ogre::Quaternion flightOrientation = flightGo->getOrientation();
        const bool hasFlightBody = nullptr != flightPhysicsComp && nullptr != flightPhysicsComp->getBody();
        if (true == hasFlightBody)
        {
            flightPosition = true == overridePosition ? position : flightPhysicsComp->getPosition();
            flightOrientation = true == overrideOrientation ? orientation : flightPhysicsComp->getOrientation();
            NOWA::GraphicsModule::getInstance()->teleportNodePosition(flightNode, flightPosition, false);
            NOWA::GraphicsModule::getInstance()->teleportNodeOrientation(flightNode, flightOrientation);
        }

        for (ShipPart& part : this->shipParts)
        {
            part.releasedPosition = flightPosition + flightOrientation * part.localPosition;
            part.releasedOrientation = flightOrientation * part.localOrientation;
        }

        // 3. Nodes back to their old parent at their current world pose
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, flightNode, hasFlightBody, flightPosition, flightOrientation]()
        {
            if (true == hasFlightBody)
            {
                flightNode->setPosition(flightPosition);
                flightNode->setOrientation(flightOrientation);
            }

            for (ShipPart& part : this->shipParts)
            {
                Ogre::SceneNode* node = part.sceneNode;
                if (nullptr == node || flightNode != node->getParentSceneNode() || nullptr == part.originalParentNode)
                {
                    continue;
                }

                flightNode->removeChild(node);
                part.originalParentNode->addChild(node);
                node->setPosition(part.releasedPosition);
                node->setOrientation(part.releasedOrientation);
                node->setInheritScale(true);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "UniversumComponent::releaseShipParts");

        // 4. Bodies set there once and back into the Newton world
        for (const ShipPart& part : this->shipParts)
        {
            GameObjectPtr partGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(part.gameObjectId);
            if (nullptr == partGo)
            {
                continue;
            }
            auto physicsComp = NOWA::makeStrongPtr(partGo->getComponent<PhysicsComponent>());
            if (nullptr != physicsComp && nullptr != physicsComp->getBody())
            {
                physicsComp->setPositionOrientation(part.releasedPosition, part.releasedOrientation);
                physicsComp->setActivated(true);
            }
            else
            {
                partGo->setAttributePosition(part.releasedPosition);
                partGo->setAttributeOrientation(part.releasedOrientation);
            }
        }

        this->shipPartsAttached = false;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Ship parts released from " + flightGo->getName() + ": " + Ogre::StringConverter::toString(this->shipParts.size()));
    }

    void UniversumComponent::removeShipPartsFromSurfaceObjects(void)
    {
        std::set<unsigned long> shipIds;
        shipIds.insert(this->shipFlightGameObjectId);
        for (const ShipPart& part : this->shipParts)
        {
            shipIds.insert(part.gameObjectId);
        }

        auto isShipObject = [&shipIds](const SurfaceObject& so)
        {
            return shipIds.find(so.gameObjectId) != shipIds.end();
        };

        for (SolarSystem& system : this->solarSystems)
        {
            for (OrbitalBody& planet : system.planets)
            {
                planet.surfaceObjects.erase(std::remove_if(planet.surfaceObjects.begin(), planet.surfaceObjects.end(), isShipObject), planet.surfaceObjects.end());
            }
            for (auto& moonPair : system.moons)
            {
                moonPair.second.surfaceObjects.erase(std::remove_if(moonPair.second.surfaceObjects.begin(), moonPair.second.surfaceObjects.end(), isShipObject), moonPair.second.surfaceObjects.end());
            }
        }

        this->shipPartsRegisteredBodyId = 0ul;
    }

    void UniversumComponent::registerShipPartsOnBody(unsigned long bodyId)
    {
        OrbitalBody* body = nullptr;
        for (SolarSystem& system : this->solarSystems)
        {
            for (OrbitalBody& planet : system.planets)
            {
                if (planet.gameObjectId == bodyId)
                {
                    body = &planet;
                    break;
                }
            }
            for (auto& moonPair : system.moons)
            {
                if (nullptr == body && moonPair.second.gameObjectId == bodyId)
                {
                    body = &moonPair.second;
                    break;
                }
            }
            if (nullptr != body)
            {
                break;
            }
        }

        if (nullptr == body)
        {
            return;
        }

        this->removeShipPartsFromSurfaceObjects();

        // Same as registerAndHideSurfaceObjects: pose relative to the body, saved pose = pose at simulation start (restored on stop)
        const Ogre::Vector3 hostPosition = body->currentPosition;
        const Ogre::Quaternion hostInverseOrientation = body->currentOrientation.Inverse();

        auto addSurfaceObject = [&](const GameObjectPtr& go, const Ogre::Vector3& worldPosition, const Ogre::Quaternion& worldOrientation, const Ogre::Vector3& savedPosition, const Ogre::Quaternion& savedOrientation)
        {
            SurfaceObject so;
            so.gameObjectId = go->getId();
            so.savedWorldPosition = savedPosition;
            so.savedWorldOrientation = savedOrientation;
            so.localPosition = hostInverseOrientation * (worldPosition - hostPosition);
            so.localOrientation = hostInverseOrientation * worldOrientation;
            // Landed on the real (LOD) ground already: no shift
            so.groundShiftComputed = true;
            so.bWasVisible = go->isVisible();
            so.componentActivationStates = go->captureComponentActivationStates();
            body->surfaceObjects.push_back(so);
        };

        for (const ShipPart& part : this->shipParts)
        {
            GameObjectPtr partGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(part.gameObjectId);
            if (nullptr != partGo)
            {
                addSurfaceObject(partGo, part.releasedPosition, part.releasedOrientation, part.savedWorldPosition, part.savedWorldOrientation);
            }
        }

        GameObjectPtr flightGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->shipFlightGameObjectId);
        if (nullptr != flightGo)
        {
            Ogre::Vector3 flightPosition = flightGo->getPosition();
            Ogre::Quaternion flightOrientation = flightGo->getOrientation();
            auto flightPhysicsComp = NOWA::makeStrongPtr(flightGo->getComponent<PhysicsComponent>());
            if (nullptr != flightPhysicsComp && nullptr != flightPhysicsComp->getBody())
            {
                flightPosition = flightPhysicsComp->getPosition();
                flightOrientation = flightPhysicsComp->getOrientation();
            }
            // Landed on the ground fitted pose: exactly that pose (as the released parts)
            if (LandingState::LANDED == this->landingState && true == this->shipLandedPoseValid)
            {
                flightPosition = this->shipLandedPosition;
                flightOrientation = this->shipLandedOrientation;
            }
            addSurfaceObject(flightGo, flightPosition, flightOrientation, this->shipFlightSavedPosition, this->shipFlightSavedOrientation);
        }

        this->shipPartsRegisteredBodyId = bodyId;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[UniversumComponent] Ship parts registered as surface objects of body id=" + Ogre::StringConverter::toString(bodyId));
    }

    void UniversumComponent::restoreShipParts(bool isDestroying)
    {
        if (true == this->shipParts.empty() && 0ul == this->shipFlightGameObjectId)
        {
            return;
        }

        GameObjectPtr flightGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->shipFlightGameObjectId);
        Ogre::SceneNode* flightNode = (nullptr != flightGo) ? flightGo->getSceneNode() : nullptr;

        // Nodes back to their old parent (also while destroying: a node must not stay a child of another game object's node)
        // and to their pose from simulation start, static again if they were static.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, flightNode, isDestroying]()
        {
            for (ShipPart& part : this->shipParts)
            {
                Ogre::SceneNode* node = part.sceneNode;
                if (nullptr == node)
                {
                    continue;
                }

                if (nullptr != part.originalParentNode && nullptr != node->getParentSceneNode() && part.originalParentNode != node->getParentSceneNode())
                {
                    node->getParentSceneNode()->removeChild(node);
                    part.originalParentNode->addChild(node);
                    node->setInheritScale(true);
                }

                if (true == isDestroying)
                {
                    continue;
                }

                node->setPosition(part.savedWorldPosition);
                node->setOrientation(part.savedWorldOrientation);

                if (true == part.staticCaptured && true == part.wasStatic && false == node->isStatic())
                {
                    node->setStatic(true);
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "UniversumComponent::restoreShipParts");

        if (false == isDestroying)
        {
            for (const ShipPart& part : this->shipParts)
            {
                GameObjectPtr partGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(part.gameObjectId);
                if (nullptr == partGo)
                {
                    continue;
                }
                auto physicsComp = NOWA::makeStrongPtr(partGo->getComponent<PhysicsComponent>());
                if (nullptr != physicsComp && nullptr != physicsComp->getBody())
                {
                    physicsComp->setPositionOrientation(part.savedWorldPosition, part.savedWorldOrientation);
                    physicsComp->setActivated(true);
                }
                else
                {
                    partGo->setAttributePosition(part.savedWorldPosition);
                    partGo->setAttributeOrientation(part.savedWorldOrientation);
                }
            }

            if (nullptr != flightGo)
            {
                auto flightPhysicsComp = NOWA::makeStrongPtr(flightGo->getComponent<PhysicsComponent>());
                if (nullptr != flightPhysicsComp)
                {
                    flightPhysicsComp->setPositionOrientation(this->shipFlightSavedPosition, this->shipFlightSavedOrientation);
                    flightPhysicsComp->setCollidable(this->shipFlightSavedCollidable);
                    flightPhysicsComp->setActivated(this->shipFlightSavedActivated);
                }
                else
                {
                    flightGo->setAttributePosition(this->shipFlightSavedPosition);
                    flightGo->setAttributeOrientation(this->shipFlightSavedOrientation);
                }
            }
        }

        this->shipParts.clear();
        this->shipFlightGameObjectId = 0ul;
        this->shipPartsTagName.clear();
        this->shipPiloted = false;
        this->shipPartsAttached = false;
        this->shipPartsRegisteredBodyId = 0ul;
        this->shipLandingHeight = 0.0f;
        this->shipLandingHalfWidth = 0.0f;
        this->shipLandingHalfLength = 0.0f;
        this->landingFitValid = false;
        this->landingPassThrough = false;
        this->shipLandedPoseValid = false;
    }

    void UniversumComponent::restoreBodyStartPoses(void)
    {
        // Node, position, orientation: all nodes are set in ONE render command (else one wait for the render thread per body)
        std::vector<std::tuple<Ogre::SceneNode*, Ogre::Vector3, Ogre::Quaternion>> nodeTransforms;
        std::vector<unsigned long> movedGameObjectIds;

        auto placeBody = [&nodeTransforms, &movedGameObjectIds](unsigned long gameObjectId, const Ogre::Vector3& position, const Ogre::Quaternion& orientation)
        {
            GameObjectPtr bodyGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(gameObjectId);
            if (nullptr == bodyGo)
            {
                return;
            }

            auto physicsComp = NOWA::makeStrongPtr(bodyGo->getComponent<PhysicsArtifactComponent>());
            if (nullptr != physicsComp)
            {
                // Sets the attributes and the Newton body
                physicsComp->setPositionOrientation(position, orientation);
            }
            else
            {
                bodyGo->setAttributePosition(position);
                bodyGo->setAttributeOrientation(orientation);
            }
            // The node of a kinematically moved body is only written by the transform buffer: set it directly, like showSurfaceObjects does
            if (nullptr != bodyGo->getSceneNode())
            {
                nodeTransforms.emplace_back(bodyGo->getSceneNode(), position, orientation);
                movedGameObjectIds.push_back(gameObjectId);
            }
        };

        for (SolarSystem& system : this->solarSystems)
        {
            if (true == system.hasSunStartPose)
            {
                placeBody(system.sunId, system.sunStartPosition, system.sunStartOrientation);
                system.hasSunStartPose = false;
            }

            for (OrbitalBody& planet : system.planets)
            {
                if (true == planet.hasStartPose)
                {
                    placeBody(planet.gameObjectId, planet.startPosition, planet.startOrientation);
                    planet.currentPosition = planet.startPosition;
                    planet.currentOrientation = planet.startOrientation;
                    planet.hasStartPose = false;
                }
            }

            for (auto& moonPair : system.moons)
            {
                OrbitalBody& moon = moonPair.second;
                if (true == moon.hasStartPose)
                {
                    placeBody(moon.gameObjectId, moon.startPosition, moon.startOrientation);
                    moon.currentPosition = moon.startPosition;
                    moon.currentOrientation = moon.startOrientation;
                    moon.hasStartPose = false;
                }
            }
        }

        if (true == nodeTransforms.empty())
        {
            return;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [nodeTransforms]()
        {
            for (const auto& nodeTransform : nodeTransforms)
            {
                NOWA::GraphicsModule::getInstance()->setNodeTransform(std::get<0>(nodeTransform), std::get<1>(nodeTransform), std::get<2>(nodeTransform), Ogre::Vector3::UNIT_SCALE, true);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "UniversumComponent::restoreBodyStartPoses");

        this->notifyStaticNodesDirty(movedGameObjectIds);
    }

    void UniversumComponent::appendShipPartMovables(std::vector<Ogre::MovableObject*>& movableObjects) const
    {
        if (false == this->shipPartsAttached)
        {
            return;
        }

        for (const ShipPart& part : this->shipParts)
        {
            GameObjectPtr partGo = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(part.gameObjectId);
            if (nullptr != partGo && nullptr != partGo->getMovableObject())
            {
                movableObjects.emplace_back(partGo->getMovableObject());
            }
        }
    }

    void UniversumComponent::setLandingCategories(const Ogre::String& categories)
    {
        this->landingCategories->setValue(categories);
        this->landingCategoriesId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(categories);

        // Re-apply immediately if the query already exists (runtime change via Lua/Editor),
        // not just at postInit() time.
        if (nullptr != this->landingRayQuery)
        {
            this->landingRayQuery->setQueryMask(this->landingCategoriesId);
        }
    }

    Ogre::String UniversumComponent::getLandingCategories(void) const
    {
        return this->landingCategories->getString();
    }

    void UniversumComponent::reactOnPlanetEntered(luabind::object closureFunction)
    {
        this->planetEnteredClosureFunction = closureFunction;
    }

    void UniversumComponent::reactOnPlanetLeft(luabind::object closureFunction)
    {
        this->planetLeftClosureFunction = closureFunction;
    }

    void UniversumComponent::reactOnUniverseGenerated(luabind::object closureFunction)
    {
        this->universeGeneratedClosureFunction = closureFunction;
    }

    void UniversumComponent::reactOnLanding(luabind::object closureFunction)
    {
        this->landingClosureFunction = closureFunction;
    }

    void UniversumComponent::reactOnCannotLand(luabind::object closureFunction)
    {
        this->cannotLandFunction = closureFunction;
    }

    void UniversumComponent::reactOnLanded(luabind::object closureFunction)
    {
        this->landedClosureFunction = closureFunction;
    }

    void UniversumComponent::callCannotLandFunction(unsigned long bodyId, unsigned long shipId)
    {
        // Bug: this checked planetEnteredClosureFunction while calling cannotLandFunction
        // below - copy paste from callPlanetEnteredFunction(). With only the cannot land
        // closure registered the call never happened, and with only the planet entered one
        // registered an invalid closure was invoked.
        if (false == this->cannotLandFunction.is_valid())
        {
            return;
        }

        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, bodyId, shipId]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            if (false == this->cannotLandFunction.is_valid())
            {
                return;
            }

            try
            {
                auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();

                auto planetGameObjectPtr = gameObjectController->getGameObjectFromId(bodyId);
                auto enteringGameObjectPtr = gameObjectController->getGameObjectFromId(shipId);

                GameObject* planetGameObject = nullptr;
                GameObject* enteringGameObject = nullptr;

                if (nullptr != planetGameObjectPtr)
                {
                    planetGameObject = planetGameObjectPtr.get();
                }

                if (nullptr != enteringGameObjectPtr)
                {
                    enteringGameObject = enteringGameObjectPtr.get();
                }

                luabind::call_function<void>(this->cannotLandFunction, planetGameObject, enteringGameObject);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] Lua error in reactOnCannotLand: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    void UniversumComponent::callPlanetEnteredFunction(unsigned long planetId, unsigned long enteringGoId)
    {
        // The getLuaScript() gate is gone: the closure belongs to whichever script registered
        // it, not to this game object - which may well have no script of its own.
        if (false == this->planetEnteredClosureFunction.is_valid())
        {
            return;
        }

        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, planetId, enteringGoId]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            if (false == this->planetEnteredClosureFunction.is_valid())
            {
                return;
            }

            try
            {
                auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();

                auto planetGameObjectPtr = gameObjectController->getGameObjectFromId(planetId);
                auto enteringGameObjectPtr = gameObjectController->getGameObjectFromId(enteringGoId);

                GameObject* planetGameObject = nullptr;
                GameObject* enteringGameObject = nullptr;

                if (nullptr != planetGameObjectPtr)
                {
                    planetGameObject = planetGameObjectPtr.get();
                }

                if (nullptr != enteringGameObjectPtr)
                {
                    enteringGameObject = enteringGameObjectPtr.get();
                }

                luabind::call_function<void>(this->planetEnteredClosureFunction, planetGameObject, enteringGameObject);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] Lua error in reactOnPlanetEntered: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    void UniversumComponent::callPlanetLeftFunction(unsigned long planetId, unsigned long enteringGoId)
    {
        if (false == this->planetLeftClosureFunction.is_valid())
        {
            return;
        }

        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, planetId, enteringGoId]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            if (false == this->planetLeftClosureFunction.is_valid())
            {
                return;
            }

            try
            {
                auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();

                auto planetGameObjectPtr = gameObjectController->getGameObjectFromId(planetId);
                auto enteringGameObjectPtr = gameObjectController->getGameObjectFromId(enteringGoId);

                GameObject* planetGameObject = nullptr;
                GameObject* enteringGameObject = nullptr;

                if (nullptr != planetGameObjectPtr)
                {
                    planetGameObject = planetGameObjectPtr.get();
                }

                if (nullptr != enteringGameObjectPtr)
                {
                    enteringGameObject = enteringGameObjectPtr.get();
                }

                luabind::call_function<void>(this->planetLeftClosureFunction, planetGameObject, enteringGameObject);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] Lua error in reactOnPlanetLeft: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    void UniversumComponent::callUniverseGeneratedFunction(void)
    {
        if (false == this->universeGeneratedClosureFunction.is_valid())
        {
            return;
        }

        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            if (false == this->universeGeneratedClosureFunction.is_valid())
            {
                return;
            }

            try
            {
                luabind::call_function<void>(this->universeGeneratedClosureFunction);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[UniversumComponent] Lua error in reactOnUniverseGenerated: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    // =========================================================================
    //  Lua API
    // =========================================================================

    UniversumComponent* getUniversumComponentFromIndex(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<UniversumComponent>(gameObject->getComponentWithOccurrence<UniversumComponent>(occurrenceIndex)).get();
    }

    UniversumComponent* getUniversumComponent(GameObject* gameObject)
    {
        return makeStrongPtr<UniversumComponent>(gameObject->getComponent<UniversumComponent>()).get();
    }

    UniversumComponent* getUniversumComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<UniversumComponent>(gameObject->getComponentFromName<UniversumComponent>(name)).get();
    }

    void internalSetPlayerGameObjectId(UniversumComponent* instance, const Ogre::String& gameObjectId)
    {
        instance->setPlayerGameObjectId(Ogre::StringConverter::parseUnsignedLong(gameObjectId));
    }

    Ogre::String internalGetPlayerGameObjectId(UniversumComponent* instance)
    {
        return Ogre::StringConverter::toString(instance->getPlayerGameObjectId());
    }

    void internalSetCameraGameObjectId(UniversumComponent* instance, const Ogre::String& gameObjectId)
    {
        instance->setCameraGameObjectId(Ogre::StringConverter::parseUnsignedLong(gameObjectId));
    }

    Ogre::String internalGetCameraGameObjectId(UniversumComponent* instance)
    {
        return Ogre::StringConverter::toString(instance->getCameraGameObjectId());
    }

    void internalSetSunLightGameObjectId(UniversumComponent* instance, const Ogre::String& gameObjectId)
    {
        instance->setSunLightGameObjectId(Ogre::StringConverter::parseUnsignedLong(gameObjectId));
    }

    Ogre::String internalGetSunLightGameObjectId(UniversumComponent* instance)
    {
        return Ogre::StringConverter::toString(instance->getSunLightGameObjectId());
    }

    void UniversumComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[luabind::class_<UniversumComponent, GameObjectComponent>("UniversumComponent")
                .def("setRandomSeed", &UniversumComponent::setRandomSeed)
                .def("getRandomSeed", &UniversumComponent::getRandomSeed)
                .def("setSolarSystemCount", &UniversumComponent::setSolarSystemCount)
                .def("getSolarSystemCount", &UniversumComponent::getSolarSystemCount)
                .def("setUseMoons", &UniversumComponent::setUseMoons)
                .def("getUseMoons", &UniversumComponent::getUseMoons)
                .def("setUseMotion", &UniversumComponent::setUseMotion)
                .def("getUseMotion", &UniversumComponent::getUseMotion)
                .def("setUseOcean", &UniversumComponent::setUseOcean)
                .def("getUseOcean", &UniversumComponent::getUseOcean)
                .def("setOceanProbability", &UniversumComponent::setOceanProbability)
                .def("getOceanProbability", &UniversumComponent::getOceanProbability)
                .def("setSunRadius", &UniversumComponent::setSunRadius)
                .def("getSunRadius", &UniversumComponent::getSunRadius)
                .def("setPlanetRadiusMin", &UniversumComponent::setPlanetRadiusMin)
                .def("getPlanetRadiusMin", &UniversumComponent::getPlanetRadiusMin)
                .def("setPlanetRadiusMax", &UniversumComponent::setPlanetRadiusMax)
                .def("getPlanetRadiusMax", &UniversumComponent::getPlanetRadiusMax)
                .def("setPlayerGameObjectId", &internalSetPlayerGameObjectId)
                .def("getPlayerGameObjectId", &internalGetPlayerGameObjectId)
                .def("setCameraGameObjectId", &internalSetCameraGameObjectId)
                .def("getCameraGameObjectId", &internalGetCameraGameObjectId)
                .def("setSunLightGameObjectId", &internalSetSunLightGameObjectId)
                .def("getSunLightGameObjectId", &internalGetSunLightGameObjectId)
                .def("pausePlanetOrbit", &UniversumComponent::pausePlanetOrbit)
                .def("resumePlanetOrbit", &UniversumComponent::resumePlanetOrbit)
                .def("computeGravity", &UniversumComponent::computeGravity)
                .def("setAutoPauseOrbit", &UniversumComponent::setAutoPauseOrbit)
                .def("getAutoPauseOrbit", &UniversumComponent::getAutoPauseOrbit)
                .def("getUniverseFramePosition", &UniversumComponent::getUniverseFramePosition)
                .def("getUniverseFrameOrientation", &UniversumComponent::getUniverseFrameOrientation)
                .def("universeToWorldPosition", &UniversumComponent::universeToWorldPosition)
                .def("getCelestialBodyAtScreenPosition", &UniversumComponent::getCelestialBodyAtScreenPosition)
                .def("getCelestialBodyRadius", &UniversumComponent::getCelestialBodyRadius)
                .def("worldToUniversePosition", &UniversumComponent::worldToUniversePosition)
                .def("universeToWorldOrientation", &UniversumComponent::universeToWorldOrientation)
                .def("worldToUniverseOrientation", &UniversumComponent::worldToUniverseOrientation)
                .def("setInverseFreeFlight", &UniversumComponent::setInverseFreeFlight)
                .def("getInverseFreeFlight", &UniversumComponent::getInverseFreeFlight)
                .def("isFreeFlightActive", &UniversumComponent::isFreeFlightActive)
                .def("setShipMotion", &UniversumComponent::setShipMotion)
                .def("setShipParts", &UniversumComponent::setShipParts)
                .def("setShipPiloted", &UniversumComponent::setShipPiloted)
                .def("getShipPiloted", &UniversumComponent::getShipPiloted)
                .def("areShipPartsAttached", &UniversumComponent::areShipPartsAttached)
                .def("setShipLandingHeight", &UniversumComponent::setShipLandingHeight)
                .def("getShipLandingHeight", &UniversumComponent::getShipLandingHeight)
                .def("setShipLandingFootprint", &UniversumComponent::setShipLandingFootprint)
                .def("getShipLandingFootprint", &UniversumComponent::getShipLandingFootprint)
                .def("getLandingStateName", &UniversumComponent::getLandingStateName)
                .def("setLandingCategories", &UniversumComponent::setLandingCategories)
                .def("getLandingCategories", &UniversumComponent::getLandingCategories)
                .def("getCurrentLandingPlanetGradient", &UniversumComponent::getCurrentLandingPlanetGradient)
                .def("reactOnPlanetEntered", &UniversumComponent::reactOnPlanetEntered)
                .def("reactOnPlanetLeft", &UniversumComponent::reactOnPlanetLeft)
                .def("reactOnCannotLand", &UniversumComponent::reactOnCannotLand)
                .def("reactOnLanding", &UniversumComponent::reactOnLanding)
                .def("reactOnLanded", &UniversumComponent::reactOnLanded)
                .def("requestLanding", &UniversumComponent::requestLanding)
                .def("requestTakeoff", &UniversumComponent::requestTakeoff)

                .def("reactOnUniverseGenerated", &UniversumComponent::reactOnUniverseGenerated)];

        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "class inherits GameObjectComponent", UniversumComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setRandomSeed(uint seed)", "Sets the random seed for reproducible universe generation.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "uint getRandomSeed()", "Gets the current random seed.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setSolarSystemCount(uint count)", "Sets the number of solar systems to generate.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setUseMotion(bool enable)", "Enables or disables kinematic orbital motion.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setUseOcean(bool enable)", "Enables or disables ocean generation on planets.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setPlayerGameObjectId(String id)",
            "Sets the player GameObject id (as string -- Lua numbers lose precision for large 64-bit ids). "
            "The id is used by the AOI observer to only trigger planet-pause events when THIS object enters.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "String getPlayerGameObjectId()", "Gets the player GameObject id as string.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setCameraGameObjectId(String id)",
            "Sets the camera GameObject id (as string). The camera's far-clip distance is lerped between farClipSpace and farClipSurface based on proximity to planets.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "String getCameraGameObjectId()", "Gets the camera GameObject id as string.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setSunLightGameObjectId(String id)", "Sets the directional light GameObject id (as string) to steer as the sun. Defaults to MAIN_LIGHT_ID.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "String getSunLightGameObjectId()", "Gets the sun light GameObject id as string.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setAutoPauseOrbit(bool enable)",
            "When enabled, orbital motion pauses automatically when any object enters a planet AreaOfInterest zone, and resumes when it leaves. Day/night is faked via directional light rotation during the pause.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "bool getAutoPauseOrbit()", "Gets whether automatic orbital pause on surface is enabled.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "Vector3 getUniverseFramePosition()", "Position of the universe origin in the world (world = frame orientation * universe + frame position).");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "Quaternion getUniverseFrameOrientation()", "Orientation of the universe in the world.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "GameObject getCelestialBodyAtScreenPosition(int screenX, int screenY)",
            "Gets the sun, planet or moon under the screen position in pixels (e.g. mouse X.abs / Y.abs), tested as spheres against a ray from the active camera. Returns nil, if no body is hit.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "number getCelestialBodyRadius(GameObject bodyGameObject)", "Gets the radius of a sun, planet or moon (planets and moons: outermost terrain radius).");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "Vector3 universeToWorldPosition(Vector3 universePosition)", "Converts a universe position to a world position. Store positions in space as universe positions.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "Vector3 worldToUniversePosition(Vector3 worldPosition)", "Converts a world position to a universe position.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "Quaternion universeToWorldOrientation(Quaternion universeOrientation)", "Converts a universe orientation to a world orientation.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "Quaternion worldToUniverseOrientation(Quaternion worldOrientation)", "Converts a world orientation to a universe orientation.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setInverseFreeFlight(bool inverseFreeFlight)", "Enables or disables the inverse free flight (universe moves around the ship in open space).");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "bool getInverseFreeFlight()", "Gets whether the inverse free flight is enabled.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "bool isFreeFlightActive()", "True while the universe is moved around the ship. The ship script must then not move its body but call setShipMotion.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setShipMotion(Vector3 velocity, Vector3 omega)",
            "Sets the ship motion for this frame in world space (velocity in m/s, omega = axis * rad/s). Used while isFreeFlightActive() is true.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setShipParts(GameObject flightGameObject, String tagName)",
            "Sets a walkable ship made of many game objects: the flight body (PhysicsActiveComponent, player game object while piloted) and the TagName of all its parts. "
            "While the piloted ship flies near a planet, the part nodes hang under the flight body and their physics is off. In the inverse free flight and after the landing "
            "they are released (physics on, walkable) and after a landing registered as surface objects of that planet. The flight body is not collidable while the parts are released.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setShipPiloted(bool piloted)", "Sets whether the walkable ship is piloted (character on the pilot seat). Only a piloted ship gets its parts attached.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "bool getShipPiloted()", "Gets whether the walkable ship is piloted.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "bool areShipPartsAttached()", "True while the ship parts hang under the flight body. The character must stay seated then.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setShipLandingHeight(number landingHeight)",
            "Sets the height of the flight body origin above the ground when landed (e.g. landing gear length). 0 = half the height of the flight body + 0.5.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "number getShipLandingHeight()", "Gets the landing height of the walkable ship.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setShipLandingFootprint(number halfWidth, number halfLength)",
            "Sets the landing gear footprint of the walkable ship (half width along ship x, half length along ship z, around the flight body origin). The ship is then set down on "
            "the PlanetTerra ground under its feet: tilted onto the slope (max 25 degree), trees, rocks and characters below the belly are ignored. 0 0 = landing as before.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "Vector2 getShipLandingFootprint()", "Gets the landing gear footprint of the walkable ship (x = half width, y = half length).");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "String getLandingStateName()",
            "Gets the landing state: \"None\" (open space), \"Approaching\" (near a planet or moon, flying), \"Landing\" (landing autopilot), \"Landed\" or \"TakingOff\" (takeoff autopilot).");

        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void setLandingCategories(String categories)",
            "Sets which GameObject categories count as a valid landing surface. Default \"ALL\" allows landing anywhere "
            "the terrain gradient permits. Combine categories with '+' to restrict landing, e.g. \"Platform+Terrain\" "
            "for landing pads only. If nothing of an allowed category is found directly below the ship, landing is denied.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "String getLandingCategories()", "Gets the currently configured landing category string.");

        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "number getCurrentLandingPlanetGradient()",
            "Gets the current gradient on planet for landing. If its to steep, landing is not possible. This can be use to show the current gradient for the spaceship armature for example.");

        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void reactOnPlanetEntered(func closure(planetGameObject, enteredGameObject))",
            "Registers a Lua closure called when any object enters a planet or moon atmosphere zone. "
            "Receives the planet GameObject. Wire this in the LuaScriptComponent connect() of the "
            "same GameObject as UniversumComponent. Example: "
            "universum:reactOnPlanetEntered(function(planetGameObject, enteredGameObject) log('Entered ' .. tostring(enteredGameObject:getId())) end)");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void reactOnPlanetLeft(func closure(planetGameObject, enteredGameObject))",
            "Registers a Lua closure called when any object leaves a planet or moon atmosphere zone. "
            "Receives the planet GameObject.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void reactOnCannotLand(func closure(planetGameObject, shipGameObject))", "Registers a closure called once when the cannot land because gradient is to steep etc.");
        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void reactOnLanding(func closure(planetGameObject, shipGameObject))",
            "Registers a closure called once when the ship is close enough to land "
            "(within landingThreshold, default 30 units above the surface). "
            "Use this to show your Land button. The callback does not lock input. "
            "Call universumComp:requestLanding() from the button handler to start autopilot.");

        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void reactOnLanded(func closure(planetGameObject, shipGameObject))", "Registers a closure called once when the ship landed.");

        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void requestLanding()",
            "Starts the landing autopilot. "
            "Locks input immediately and drives the ship to the surface. "
            "Fires reactOnLanded when settled. "
            "For testing without a button: call this directly inside reactOnLanding.");

        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void requestTakeoff()",
            "Starts the takeoff autopilot. "
            "Locks input immediately and drives the ship to the surface. "
            "For testing without a button: call this directly inside reactOnLanded.");

        LuaScriptApi::getInstance()->addClassToCollection("UniversumComponent", "void reactOnUniverseGenerated(func closure())",
            "Registers a Lua closure called once after generateUniverse() completes successfully. "
            "Use this to read planet ids, set up your player spawn point, configure gravity sources, etc.");

        gameObjectClass.def("getUniversumComponentFromName", &getUniversumComponentFromName);
        gameObjectClass.def("getUniversumComponent", (UniversumComponent * (*)(GameObject*)) & getUniversumComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "UniversumComponent getUniversumComponent()", "Gets the UniversumComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "UniversumComponent getUniversumComponentFromName(String name)", "Gets the UniversumComponent by name.");

        gameObjectControllerClass.def("castUniversumComponent", &GameObjectController::cast<UniversumComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "UniversumComponent castUniversumComponent(UniversumComponent other)", "Casts type for Lua auto completion.");
    }

    std::optional<NOWA::GameObjectTypeDescriptor> UniversumComponent::getStaticTypeDescriptor()
    {
        NOWA::GameObjectTypeDescriptor desc;
        desc.type = eType::CUSTOM;
        desc.displayName = "Universum";
        desc.meshToDisplay = "Node.mesh";
        desc.needsMeshItem = true;
        desc.forceZeroTransform = false;
        desc.autoComponents = {UniversumComponent::getStaticClassName()};
        return desc;
    }

    bool UniversumComponent::canStaticAddComponent(GameObject* gameObject)
    {
        auto thisCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<UniversumComponent>());
        if (nullptr == thisCompPtr)
        {
            return true;
        }
        return false;
    }

} // namespace NOWA
