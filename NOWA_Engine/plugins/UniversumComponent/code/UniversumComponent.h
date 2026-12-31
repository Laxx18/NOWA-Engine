#ifndef UNIVERSUM_COMPONENT_H
#define UNIVERSUM_COMPONENT_H

#include "../../AreaOfInterestComponent/code/AreaOfInterestComponent.h"
#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"

#include "luabind/luabind.hpp"
#include "luabind/object.hpp"

#include <random>
#include <vector>

namespace MyGUI
{
    class TextBox;
}

namespace NOWA
{
    class AtmosphereComponent;

    /**
     * @class UniversumComponent
     * @brief Orchestrates procedural universe generation.
     *
     * Owns no mesh geometry. Creates and destroys GameObjects with
     * PlanetTerraComponent, ProceduralPlanetComponent, PlanetOceanComponent,
     * and (if useMotion) PhysicsActiveKinematicComponent.
     *
     * All created GameObjects are tracked in ownedGameObjectIds.
     * Clicking Generate destroys everything in that list and rebuilds from seed.
     */
    class EXPORTED UniversumComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<UniversumComponent> UniversumCompPtr;

    public:
        // Category assigned to all planet/moon GameObjects so PhysicsActiveComponent
        // gravitySourceCategory can find them for surface gravity calculation.
        static const Ogre::String PlanetCategory(void)
        {
            return "Planets";
        }

        // ---- Attr string keys ------------------------------------------------
        static const Ogre::String AttrRandomSeed(void)
        {
            return "Random Seed";
        }
        static const Ogre::String AttrSolarSystemCount(void)
        {
            return "Solar System Count";
        }
        static const Ogre::String AttrSolarSystemDistanceMin(void)
        {
            return "Solar System Distance Min";
        }
        static const Ogre::String AttrSolarSystemDistanceMax(void)
        {
            return "Solar System Distance Max";
        }
        static const Ogre::String AttrPlanetsPerSystemMin(void)
        {
            return "Planets Per System Min";
        }
        static const Ogre::String AttrPlanetsPerSystemMax(void)
        {
            return "Planets Per System Max";
        }
        static const Ogre::String AttrUseMoons(void)
        {
            return "Use Moons";
        }
        static const Ogre::String AttrMoonsPerPlanetMin(void)
        {
            return "Moons Per Planet Min";
        }
        static const Ogre::String AttrMoonsPerPlanetMax(void)
        {
            return "Moons Per Planet Max";
        }
        static const Ogre::String AttrUseMotion(void)
        {
            return "Use Motion";
        }
        static const Ogre::String AttrUseOcean(void)
        {
            return "Use Ocean";
        }
        static const Ogre::String AttrOceanProbability(void)
        {
            return "Ocean Probability";
        }
        static const Ogre::String AttrSunRadius(void)
        {
            return "Sun Radius";
        }
        static const Ogre::String AttrPlanetRadiusMin(void)
        {
            return "Planet Radius Min";
        }
        static const Ogre::String AttrPlanetRadiusMax(void)
        {
            return "Planet Radius Max";
        }
        static const Ogre::String AttrMoonRadius(void)
        {
            return "Moon Radius";
        }
        static const Ogre::String AttrOrbitalDistanceMin(void)
        {
            return "Orbital Distance Min";
        }
        static const Ogre::String AttrOrbitalDistanceMax(void)
        {
            return "Orbital Distance Max";
        }
        static const Ogre::String AttrMoonOrbitalDistanceMin(void)
        {
            return "Moon Orbital Distance Min";
        }
        static const Ogre::String AttrMoonOrbitalDistanceMax(void)
        {
            return "Moon Orbital Distance Max";
        }
        static const Ogre::String AttrOrbitalSpeedMin(void)
        {
            return "Orbital Speed Min";
        }
        static const Ogre::String AttrOrbitalSpeedMax(void)
        {
            return "Orbital Speed Max";
        }
        static const Ogre::String AttrAxialSpeedMin(void)
        {
            return "Axial Speed Min";
        }
        static const Ogre::String AttrAxialSpeedMax(void)
        {
            return "Axial Speed Max";
        }
        static const Ogre::String AttrPlayerGameObjectId(void)
        {
            return "Player GameObject Id";
        }
        static const Ogre::String AttrCameraGameObjectId(void)
        {
            return "Camera GameObject Id";
        }
        static const Ogre::String AttrSunLightGameObjectId(void)
        {
            return "Sun Light GameObject Id";
        }
        static const Ogre::String AttrFarClipSpace(void)
        {
            return "Far Clip Space";
        }
        static const Ogre::String AttrFarClipSurface(void)
        {
            return "Far Clip Surface";
        }
        static const Ogre::String AttrFarClipTransitionSpeed(void)
        {
            return "Far Clip Transition Speed";
        }
        static const Ogre::String AttrScale(void)
        {
            return "Scale";
        }
        static const Ogre::String AttrGenerate(void)
        {
            return "Generate";
        }
        static const Ogre::String AttrAutoPauseOrbit(void)
        {
            return "Auto Pause Orbit On Surface";
        }
        static const Ogre::String AttrLandingCategories(void)
        {
            return "Landing Categories";
        }
        static const Ogre::String AttrInverseFreeFlight(void)
        {
            return "Inverse Free Flight";
        }
        static Ogre::String ActionGenerate()
        {
            return "UniversumComponent.Generate";
        }

    public:
        UniversumComponent();
        virtual ~UniversumComponent();

        // ---- Ogre::Plugin interface ------------------------------------------
        virtual void install(const Ogre::NameValuePairList* options) override;
        virtual void initialise() override;
        virtual void shutdown() override;
        virtual void uninstall() override;
        virtual void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;
        virtual const Ogre::String& getName() const override;

        // ---- GameObjectComponent interface -----------------------------------
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("UniversumComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "UniversumComponent";
        }

        virtual unsigned int getClassId(void) const override
        {
            return NOWA::getIdFromName("UniversumComponent");
        }

        virtual Ogre::String getClassName(void) const override;
        virtual Ogre::String getParentClassName(void) const override;

        static Ogre::String getStaticInfoText(void)
        {
            return "Procedural universe generator. Creates solar systems with suns, planets, moons, and optional oceans driven by a reproducible random seed.\n"
                   "Generation: Click Generate to destroy and rebuild the universe from the current seed and configuration.\n"
                   "Scale: Scale=1 gives sun~250m, planets 80-300m. Scale=2 multiplies all radii and distances by 10.\n"
                   "Textures: Scans the TerrainTextures resource group for _d. (diffuse) and _n. (normal) files.\n"
                   "  Files containing 'sun' go to the sun pool, 'moon' to the moon pool, all others to the planet pool.\n"
                   "  Each planet gets a random diffuse, normal, and 4 shuffled detail textures paired with their _n.dds normals.\n"
                   "  Moons get 2 detail layers. Add more textures to TerrainTextures to increase variety.\n"
                   "Orbital motion: Planets orbit their sun via PhysicsActiveKinematicComponent::setPosition each frame.\n"
                   "  Only the planet the player is currently on is frozen -- all other planets and moons keep moving.\n"
                   "  Axial rotation of the frozen planet is also stopped so buildings stay physically valid (TreeCollision).\n"
                   "  Day/night is faked by rotating the directional light direction at the planet's axial speed.\n"
                   "  Moons of the frozen planet still orbit normally -- player watches them arc across the sky.\n"
                   "  Pause/resume can also be driven from Lua: universum:pausePlanetOrbit(id) / resumePlanetOrbit(id).\n"
                   "Auto Pause Orbit On Surface: When enabled (default), orbital motion pauses automatically when\n"
                   "  any object enters a planet's AreaOfInterestComponent zone, and resumes when it leaves.\n"
                   "  Disable this flag if you want full manual control via Lua reactOnEnter / reactOnLeave instead.\n"
                   "Gravity: All planets and moons are assigned category 'Planets'.\n"
                   "  Set PhysicsActiveComponent::gravitySourceCategory='Planets' on the player or spacecraft.\n"
                   "  Surface gravity scales with radius: 50m reference = 19.8 m/s^2, clamped to [2, 150].\n"
                   "AreaOfInterest: Each planet/moon gets an AreaOfInterestComponent (radius = 2x planet radius).\n"
                   "  The C++ PlanetOrbitObserver is attached automatically -- no Lua script needed for basic use.\n"
                   "Camera: Set CameraGameObjectId to the main camera (defaults to MAIN_CAMERA_ID).\n"
                   "  Far clip lerps between FarClipSpace (default 1000000) and FarClipSurface (default 5000).\n"
                   "  Camera speed hint is posted as EventDataFeedback '[UNIVERSUM_CAMSPEED:value]' after Generate.\n"
                   "Sun light: Set SunLightGameObjectId to the scene directional light (defaults to MAIN_LIGHT_ID).\n"
                   "  Light direction, color, and power are updated each frame toward the nearest solar system.\n"
                   "  While on a surface, the light rotates to fake sunrise and sunset.\n"
                   "  Each star type gets a randomised color: G=warm yellow, F=white, K=orange, M=red, B=blue-white.\n"
                   "Player setup: PlayerGameObjectId + PhysicsActiveComponent with gravitySourceCategory='Planets'.\n"
                   "  The player is always a dynamic body. The planet kinematic body provides the collision surface.\n"
                   "  Spacecraft, hinge joints, and wheels all work normally when landed (objects are in close range).\n"
                   "PlanetSurfaceComponent: Add this component to any building, prop, or object placed on a planet.\n"
                   "  Set its TargetPlanetId to the planet's Id (shown in the Properties panel).\n"
                   "  At simulation start all surface objects are hidden and their physics disabled.\n"
                   "  When the player enters the planet's atmosphere zone, objects are repositioned and shown.\n"
                   "  Local offsets are computed at simulation start: localPos = planetRot.Inverse * (objPos - planetPos).\n"
                   "  When the player leaves, objects are hidden again. On simulation stop, all are fully restored.\n"
                   "  Works for any component type: PhysicsArtifactComponent (buildings), props, vehicles, etc.";
        }

        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;
        virtual bool postInit(void) override;
        virtual bool connect(void) override;
        virtual bool disconnect(void) override;
        virtual void onRemoveComponent(void) override;
        virtual void update(Ogre::Real dt, bool notSimulating) override;
        virtual void actualizeValue(Variant* attribute) override;
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;
        virtual bool executeAction(const Ogre::String& actionId, NOWA::Variant* attribute) override;
        static bool canStaticAddComponent(GameObject* gameObject);

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        static std::optional<NOWA::GameObjectTypeDescriptor> getStaticTypeDescriptor();

        // ---- Setters / Getters -----------------------------------------------
        void setRandomSeed(unsigned int seed);
        unsigned int getRandomSeed(void) const;

        void setSolarSystemCount(unsigned int count);
        unsigned int getSolarSystemCount(void) const;

        void setSolarSystemDistanceMin(Ogre::Real dist);
        Ogre::Real getSolarSystemDistanceMin(void) const;

        void setSolarSystemDistanceMax(Ogre::Real dist);
        Ogre::Real getSolarSystemDistanceMax(void) const;

        void setPlanetsPerSystemMin(unsigned int count);
        unsigned int getPlanetsPerSystemMin(void) const;

        void setPlanetsPerSystemMax(unsigned int count);
        unsigned int getPlanetsPerSystemMax(void) const;

        void setUseMoons(bool useMoons);
        bool getUseMoons(void) const;

        void setMoonsPerPlanetMin(unsigned int count);
        unsigned int getMoonsPerPlanetMin(void) const;

        void setMoonsPerPlanetMax(unsigned int count);
        unsigned int getMoonsPerPlanetMax(void) const;

        void setUseMotion(bool useMotion);
        bool getUseMotion(void) const;

        void setUseOcean(bool useOcean);
        bool getUseOcean(void) const;

        void setOceanProbability(Ogre::Real probability);
        Ogre::Real getOceanProbability(void) const;

        void setSunRadius(Ogre::Real radius);
        Ogre::Real getSunRadius(void) const;

        void setPlanetRadiusMin(Ogre::Real radius);
        Ogre::Real getPlanetRadiusMin(void) const;

        void setPlanetRadiusMax(Ogre::Real radius);
        Ogre::Real getPlanetRadiusMax(void) const;

        void setMoonRadius(Ogre::Real radius);
        Ogre::Real getMoonRadius(void) const;

        void setOrbitalDistanceMin(Ogre::Real dist);
        Ogre::Real getOrbitalDistanceMin(void) const;

        void setOrbitalDistanceMax(Ogre::Real dist);
        Ogre::Real getOrbitalDistanceMax(void) const;

        void setMoonOrbitalDistanceMin(Ogre::Real dist);
        Ogre::Real getMoonOrbitalDistanceMin(void) const;

        void setMoonOrbitalDistanceMax(Ogre::Real dist);
        Ogre::Real getMoonOrbitalDistanceMax(void) const;

        void setOrbitalSpeedMin(Ogre::Real speed);
        Ogre::Real getOrbitalSpeedMin(void) const;

        void setOrbitalSpeedMax(Ogre::Real speed);
        Ogre::Real getOrbitalSpeedMax(void) const;

        void setAxialSpeedMin(Ogre::Real speed);
        Ogre::Real getAxialSpeedMin(void) const;

        void setAxialSpeedMax(Ogre::Real speed);
        Ogre::Real getAxialSpeedMax(void) const;

        void setPlayerGameObjectId(unsigned long id);
        unsigned long getPlayerGameObjectId(void) const;

        void setSunLightGameObjectId(unsigned long id);
        unsigned long getSunLightGameObjectId(void) const;

        void setCameraGameObjectId(unsigned long id);
        unsigned long getCameraGameObjectId(void) const;

        void setFarClipSpace(Ogre::Real distance);
        Ogre::Real getFarClipSpace(void) const;

        void setFarClipSurface(Ogre::Real distance);
        Ogre::Real getFarClipSurface(void) const;

        Ogre::Real getCurrentLandingPlanetGradient(void) const;

        // ---- Inner observer: wired automatically to each planet's AreaOfInterest ----

        /**
         * @brief Per-planet observer that pauses/resumes orbital motion automatically
         *        when the player (or any GO in the AreaOfInterest categories) enters or
         *        leaves the planet's atmosphere zone.
         *        Created at generateUniverse() time; attached via attachTriggerObserver().
         */
        class PlanetOrbitObserver : public AreaOfInterestComponent::ITriggerSphereQueryObserver
        {
        public:
            PlanetOrbitObserver(UniversumComponent* owner, unsigned long planetId);

            virtual void onEnter(GameObject* gameObject) override;

            virtual void onLeave(GameObject* gameObject) override;

        private:
            UniversumComponent* owner;
            unsigned long planetId;
        };

    public:
        void setFarClipTransitionSpeed(Ogre::Real speed);

        Ogre::Real getFarClipTransitionSpeed(void) const;

        void setScale(Ogre::Real scale);
        Ogre::Real getScale(void) const;

        void setAutoPauseOrbit(bool autoPause);

        bool getAutoPauseOrbit(void) const;

        // ---- Universe frame ----------------------------------------------------
        // Every position in space is world = frameOrientation * universe + framePosition. Today the frame is the identity.
        // Later (free flight) the ship stays at the origin and the frame moves instead, so the player can walk inside the flying ship.

        /** @brief Position of the universe origin in the world (double precision internally). */
        Ogre::Vector3 getUniverseFramePosition(void) const;

        /** @brief Orientation of the universe in the world. */
        Ogre::Quaternion getUniverseFrameOrientation(void) const;

        /** @brief Converts a universe position (orbit formulas, solar system positions) to a world position. */
        Ogre::Vector3 universeToWorldPosition(const Ogre::Vector3& universePosition) const;

        /** @brief Converts a world position to a universe position. */
        Ogre::Vector3 worldToUniversePosition(const Ogre::Vector3& worldPosition) const;

        /**
         * @brief   Gets the sun, planet or moon under a screen position, e.g. the mouse cursor (ray from the active camera against the body spheres).
         * @note    The bodies are tested as spheres (planets and moons with their outermost terrain radius), not via polygons, so that also a far away
         *          planet of which only a few pixels are visible is found. The nearest hit along the ray wins.
         * @param   screenX     The x position in pixels (e.g. mouse X.abs).
         * @param   screenY     The y position in pixels (e.g. mouse Y.abs).
         * @return  The game object of the body, or nullptr (nil in Lua), if the ray hits no body.
         */
        GameObject* getCelestialBodyAtScreenPosition(int screenX, int screenY);

        /**
         * @brief   Gets the radius of a sun, planet or moon: PlanetTerraComponent = outermost terrain radius, PlanetSunComponent = its radius,
         *          else half of the largest extent of the game object.
         * @param   bodyGameObject  The game object of the body.
         * @return  The radius, 0 if it can not be determined.
         */
        Ogre::Real getCelestialBodyRadius(GameObject* bodyGameObject) const;

        /** @brief Converts a universe orientation to a world orientation. */
        Ogre::Quaternion universeToWorldOrientation(const Ogre::Quaternion& universeOrientation) const;

        /** @brief Converts a world orientation to a universe orientation. */
        Ogre::Quaternion worldToUniverseOrientation(const Ogre::Quaternion& worldOrientation) const;

        // ---- Inverse free flight ----------------------------------------------
        // While the ship flies freely in space (no landing state, no planet/moon orbit paused), the ship body stays where it is
        // and the universe frame is moved and rotated around it instead. Planets, moons, suns and the sky cubemap follow the frame.

        /** @brief Enables or disables the inverse free flight. */
        void setInverseFreeFlight(bool inverseFreeFlight);

        /** @brief Gets whether the inverse free flight is enabled. */
        bool getInverseFreeFlight(void) const;

        /** @brief True while the universe is currently moved around the ship. The ship script must then not move its body itself but call setShipMotion. */
        bool isFreeFlightActive(void) const;

        /**
         * @brief Sets the motion the ship wants to make this frame, in world space. Used only while isFreeFlightActive() is true:
         *        the universe is moved by -velocity and rotated by -omega around the ship. Consumed by the next update.
         * @param[in] velocity Linear velocity of the ship in m/s (world space).
         * @param[in] omega    Angular velocity of the ship in rad/s (world space, axis * rate).
         */
        void setShipMotion(const Ogre::Vector3& velocity, const Ogre::Vector3& omega);

        // ---- Ship parts (walkable ship made of many game objects, e.g. the Minerva) ----------------------------------------
        // A walkable ship consists of one flight body (a PhysicsActiveComponent game object, e.g. the hull) and many part game objects
        // (rooms, doors, props with static/kinematic physics). While the ship is piloted near a planet (not in the inverse free flight and
        // not landed) the scene nodes of all parts hang under the scene node of the flight body and their physics is off, so they follow
        // the flight body without any setPosition per frame. In the inverse free flight and after landing the parts are released: their
        // nodes go back to their old parent at the current pose, their bodies are set there once and switched on again, so the character
        // can walk inside. After a landing the parts (and the flight body) are registered as surface objects of the landed planet/moon.

        /**
         * @brief Sets the walkable ship: the flight body and the TagName of all its parts.
         * @param[in] flightGameObject The game object with the PhysicsActiveComponent that flies and lands (it is the player game object while piloted).
         * @param[in] tagName          TagName of all part game objects (the flight body itself is skipped). Empty removes the ship parts.
         * @note  The flight body is made not collidable while the parts are released (the character walks inside its convex hull).
         */
        void setShipParts(GameObject* flightGameObject, const Ogre::String& tagName);

        /**
         * @brief Sets whether the walkable ship is piloted right now (character sits on the pilot seat).
         *        Only a piloted ship gets its parts attached when it flies near a planet.
         */
        void setShipPiloted(bool piloted);

        /** @brief Gets whether the walkable ship is piloted. */
        bool getShipPiloted(void) const;

        /** @brief True while the ship parts hang under the flight body (physics of the parts off, character must stay seated). */
        bool areShipPartsAttached(void) const;

        /**
         * @brief Sets the height of the flight body origin above the ground when landed (e.g. landing gear length). Only used while the
         *        flight body of setShipParts is the player game object. 0 = half the height of the flight body + 0.5 (as for every other ship).
         */
        void setShipLandingHeight(Ogre::Real landingHeight);

        /** @brief Gets the landing height of the walkable ship. */
        Ogre::Real getShipLandingHeight(void) const;

        /**
         * @brief Sets the footprint of the landing gear of the walkable ship (half width along the ship x axis, half length along the ship z axis,
         *        relative to the flight body origin). With a footprint the ship is landed on the terrain under its feet: the ground below the 4 feet
         *        is sampled from PlanetTerra (trees, rocks and characters are ignored), the ship is tilted to that ground (at most 25 degree) and
         *        set down so that no foot is under the ground. 0 0 = old behaviour (only the ray below the centre, ship upright along the radial).
         *        Only used together with setShipLandingHeight.
         */
        void setShipLandingFootprint(Ogre::Real halfWidth, Ogre::Real halfLength);

        /** @brief Gets the landing footprint of the walkable ship (x = half width, y = half length). */
        Ogre::Vector2 getShipLandingFootprint(void) const;

        /**
         * @brief Gets the current landing state as text: "None" (open space), "Approaching" (near a planet/moon, flying),
         *        "Landing" (landing autopilot), "Landed" or "TakingOff" (takeoff autopilot).
         */
        Ogre::String getLandingStateName(void) const;

        // Setter/Getter (bei den anderen public Set/Get-Methoden)
        /**
         * @brief Sets which GameObject categories count as valid landing surfaces, e.g.
         *        "ALL" (default) or a combined category like "Platform+Terrain". Backed by
         *        the same category system as GameObjectController::ALL_CATEGORIES_ID -
         *        internally resolved to a bitmask via generateCategoryId() and applied as
         *        the query mask on landingRayQuery, so both the per-frame surface-distance
         *        raycast and findFlatLandingSpot()'s raycast only ever "see" objects of
         *        the allowed categories. If nothing of an allowed category is hit directly
         *        below the ship, landing is denied (see findFlatLandingSpot()) instead of
         *        silently falling back to raw Terra height - so a restricted category
         *        actually enforces where a ship may set down, e.g. landing pads only.
         * @param[in] categories The category string, e.g. "ALL" or "Platform+Terrain".
         */
        void setLandingCategories(const Ogre::String& categories);

        /**
         * @brief Gets the currently configured landing category string.
         * @return The category string as set via setLandingCategories().
         */
        Ogre::String getLandingCategories(void) const;

        /**
         * @brief Registers a Lua closure called when the player enters a planet's atmosphere.
         * @param closureFunction  Lua function receiving (planetId: uint).
         * @note  Add a LuaScriptComponent to the same GameObject as UniversumComponent,
         *        then call this from its connect() function.
         */
        void reactOnPlanetEntered(luabind::object closureFunction);

        /**
         * @brief Registers a Lua closure called when the player leaves a planet's atmosphere.
         * @param closureFunction  Lua function receiving (planetId: uint).
         */
        void reactOnPlanetLeft(luabind::object closureFunction);

        /**
         * @brief Registers a Lua closure called once after generateUniverse() completes.
         * @param closureFunction  Lua function receiving no arguments.
         */
        void reactOnUniverseGenerated(luabind::object closureFunction);

        void reactOnLanded(luabind::object closureFunction);

        void requestTakeoff(void);

        void requestLanding(void);

        void reactOnLanding(luabind::object closureFunction);

        void reactOnCannotLand(luabind::object closureFunction);

        void callCannotLandFunction(unsigned long bodyId, unsigned long shipId);

        void callLandingFunction(unsigned long bodyId, unsigned long shipId);

        void callLandedFunction(unsigned long bodyId, unsigned long shipId);

    private:
        // ---- Internal structs ------------------------------------------------

        struct SurfaceObject
        {
            unsigned long gameObjectId = 0ul;
            Ogre::Vector3 localPosition = Ogre::Vector3::ZERO;              // Offset from planet center in planet-local space
            Ogre::Quaternion localOrientation = Ogre::Quaternion::IDENTITY; // Orientation relative to planet
            Ogre::Vector3 savedWorldPosition = Ogre::Vector3::ZERO;         // World position at connect() for disconnect() restore
            Ogre::Quaternion savedWorldOrientation = Ogre::Quaternion::IDENTITY;
            bool bWasVisible = true;
            // True between hideSurfaceObjects and showSurfaceObjects. A second hide (e.g. an orbit resumed that was never paused) must not
            // capture again: it would store the HIDDEN state as bWasVisible/activation states and the object never came back.
            bool hidden = false;

            // The editor shows the 64x64 PlanetTerra mesh, while simulating the LOD terrain is rendered, which can be many metres higher (Minerva was 11 m
            // under ground). Radial shift onto the LOD ground, the same for all objects of a cluster (a ship stays rigid). Computed once at the first show.
            Ogre::Vector3 groundShift = Ogre::Vector3::ZERO;
            bool groundShiftComputed = false;

            // Per-component activation snapshot, taken at hideSurfaceObjects() time
            // and consumed at showSurfaceObjects()/restoreAllSurfaceObjects() time via
            // GameObject::captureComponentActivationStates() / restoreComponentActivationStates().
            // Kept as (className, wasActivated) pairs rather than raw component pointers
            // or array indices, since a component (or the whole GameObject) may have
            // been destroyed in the meantime - a name-based, order-tolerant match lets
            // that case simply be skipped instead of crashing or restoring the wrong
            // component's state.
            std::vector<std::pair<Ogre::String, bool>> componentActivationStates;
        };

        struct OrbitalBody
        {
            unsigned long gameObjectId = 0ul;
            float orbitalRadius = 0.0f;
            float orbitalSpeed = 0.0f;
            float orbitalTilt = 0.0f;
            float phaseOffset = 0.0f;
            float axialSpeed = 0.0f;
            float orbitalElapsed = 0.0f;  // Pauses when player is on this body
            float axialElapsed = 0.0f;    // Never pauses -- drives day/night cycle
            bool orbitalPaused = false;   // Set by AreaOfInterest enter/leave
            float gravityStrength = 0.0f; // Computed from radius: larger = stronger
            Ogre::Vector3 currentPosition = Ogre::Vector3::ZERO;
            Ogre::Quaternion currentOrientation = Ogre::Quaternion::IDENTITY;
            std::vector<SurfaceObject> surfaceObjects;         // GOs placed on this body's surface
            Ogre::Vector3 startPosition = Ogre::Vector3::ZERO; // World pose of the body at simulation start, put back when the simulation stops
            Ogre::Quaternion startOrientation = Ogre::Quaternion::IDENTITY;
            bool hasStartPose = false;
        };

        struct SolarSystem
        {
            unsigned long sunId = 0ul;
            Ogre::Vector3 position = Ogre::Vector3(FLT_MAX, FLT_MAX, FLT_MAX);
            std::vector<OrbitalBody> planets;
            // pair: <parentPlanetIndex, moonData>
            std::vector<std::pair<size_t, OrbitalBody>> moons;
            Ogre::Vector3 sunLightColor = Ogre::Vector3::UNIT_SCALE;              // Randomised star color at generation time
            float sunLightPower = 1.0f;                                           // Randomised star intensity
            Ogre::Vector3 sunUniversePosition = Ogre::Vector3::ZERO;              // Sun position in universe space, taken at connect
            Ogre::Quaternion sunUniverseOrientation = Ogre::Quaternion::IDENTITY; // Sun orientation in universe space, taken at connect
            bool hasSunUniversePosition = false;
            bool sunMadeDynamic = false;                          // Sun GO (static PhysicsArtifactComponent body) switched to dynamic for the inverse free flight
            Ogre::Vector3 sunStartPosition = Ogre::Vector3::ZERO; // World pose of the sun at simulation start, put back when the simulation stops
            Ogre::Quaternion sunStartOrientation = Ogre::Quaternion::IDENTITY;
            bool hasSunStartPose = false;
        };

        enum class LandingState : unsigned int
        {
            NONE = 0,        // in space, no body frozen
            APPROACHING = 1, // inside AOI, orbit frozen, ship still flying above
            LANDING = 2,     // within altitudeThreshold, auto-landing active
            LANDED = 3,      // on surface, input locked, waiting for requestTakeoff()
            TAKING_OFF = 4   // rising, input unlocked; -> APPROACHING when clear
        };

        // ---- Generation helpers ----------------------------------------------

        /** Destroys all GameObjects created by this component. */
        void destroyUniverse(void);

        /** Top-level generation entry point — called by executeAction("Generate"). */
        void generateUniverse(void);

        /**
         * @brief Scans the "TerrainTextures" resource group for diffuse textures (_d.)
         *        and fills three pools: sunTextures, moonTextures, planetTextures.
         *        Sun textures must contain "sun" in their name.
         *        Moon textures must contain "moon" in their name.
         *        All others go into the planet pool.
         */
        void buildTexturePools(void);

        /** Places one solar system at world position and fills the SolarSystem struct. */
        void generateSolarSystem(size_t systemIndex, const Ogre::Vector3& systemPosition, float scaleFactor, std::mt19937& rng);

        /** Creates the sun GameObject for a solar system. Returns the new id. */
        unsigned long createSun(const Ogre::Vector3& position, float scaleFactor, std::mt19937& rng);

        /** Creates a planet GameObject. Returns the new id. */
        unsigned long createPlanet(const Ogre::Vector3& initialPosition, float radius, std::mt19937& rng);

        /** Creates a moon GameObject. Returns the new id. */
        unsigned long createMoon(const Ogre::Vector3& initialPosition, float radius, std::mt19937& rng);

        /** Posts a progress text event visible in the editor status bar. */
        void postProgressEvent(const Ogre::String& text);

        /**
         * @brief Scans all GameObjects with PlanetSurfaceComponent, groups them by
         *        TargetPlanetId, stores local offsets, hides all of them.
         *        Called at connect() time before simulation starts.
         */
        void registerAndHideSurfaceObjects(void);

        void unregisterSurfaceObjects(void);

        /**
         * @brief Shows and repositions all surface objects for the given orbital body,
         *        placing them at planetPos + planetRot * localOffset.
         *        Called when a planet's orbit is paused (player on surface).
         */
        void showSurfaceObjects(OrbitalBody& body);

        /**
         * @brief Hides all surface objects for the given orbital body and disables
         *        their physics. Called when orbit resumes (player leaves surface).
         */
        void hideSurfaceObjects(OrbitalBody& body);

        /**
         * @brief Restores all surface objects to their original world positions
         *        and makes them visible again. Called from disconnect().
         */
        void restoreAllSurfaceObjects(void);

        void callPlanetEnteredFunction(unsigned long planetId, unsigned long enteringGoId);
        void callPlanetLeftFunction(unsigned long planetId, unsigned long enteringGoId);
        void callUniverseGeneratedFunction(void);

        /**
         * @brief Called by AreaOfInterestComponent Lua callbacks when a player enters
         *        or leaves a planet's atmosphere zone. Pauses/resumes orbital translation
         *        while keeping axial rotation running for the day/night cycle.
         */
        void pausePlanetOrbit(unsigned long planetGameObjectId, unsigned long gameObjectId);
        void resumePlanetOrbit(unsigned long planetGameObjectId, unsigned long gameObjectId);

        /**
         * @brief Sets dynamic state on a planet/moon GO and all its sub-component items.
         *        GameObject::setDynamic only updates the primary movableObject.
         *        PlanetTerraComponent, PlanetOceanComponent, and PlanetSunComponent each
         *        own a separate Ogre::Item -- all must match the SceneNode static state
         *        or Ogre asserts "movableobject is static, while node is not".
         * @param goPtr     The planet or moon GameObject.
         * @param isDynamic Whether to make it dynamic (true) or static (false).
         */
        void setPlanetDynamic(GameObjectPtr goPtr, bool isDynamic);

        /**
         * @brief Computes surface gravity from planet radius.
         *        Scales linearly: reference 50m planet = 19.8 m/s^2.
         *        Larger planets are stronger, moons are weaker.
         */
        float computeGravity(float radius) const;

        /** Returns a uniform float in [lo, hi] from rng. */
        float randFloat(std::mt19937& rng, float lo, float hi);

        /** Returns a uniform int in [lo, hi] from rng. */
        int randInt(std::mt19937& rng, int lo, int hi);

        unsigned long getCurrentlyPausedBodyId() const;

        unsigned long getInnermostOverlapId() const;

        // Leaving the area of interest of a body: resume its orbit (and pause the next inner overlapping body, if any)
        void finishOrbitResume(unsigned long bodyId, unsigned long gameObjectId);

        // Hysteresis for leaving a body: its orbit resumes only once the player is clearly outside, see pendingResumeBodyId
        void updatePendingOrbitResume(void);

        void applyShipMovement(GameObjectPtr shipGo, const Ogre::Vector3& velocity, const Ogre::Quaternion& targetOrient, float orientStrength);
        void setPlayerInputLock(bool locked);
        void updateLandingStateMachine(Ogre::Real dt);

        // Snaps a frozen moon back onto its orbital circle around the
        // planet's current position before resuming orbital motion.
        // Called by resumePlanetOrbit() to prevent visible teleport on leave.
        void snapMoonToOrbit(OrbitalBody& moon, const OrbitalBody& parentPlanet);

        void snapPlanetToOrbit(OrbitalBody& planet, const Ogre::Vector3& sunPos);

        void restoreSpaceShadowSettings();
        void setBodyCastShadows(unsigned long bodyGoId, bool castShadows, const Ogre::String& tag);
        void setupLandingState(OrbitalBody& body, unsigned long bodyGoId, float axialSpeedOverride, unsigned long playerGoId);
        bool teardownLandingState(unsigned long planetGameObjectId, unsigned long gameObjectId, OrbitalBody& body, bool isHideSurface, SolarSystem& system);

        LandingState getLandingState(void) const;

        void findFlatLandingSpot(const Ogre::Vector3& shipPos, const Ogre::Vector3& bodyCentre, Ogre::Real bodyRadius, bool& outCanLand, float& outSurfaceHeight);

        void setLandingState(LandingState newState, const Ogre::String& reason);

        void reset(void);

        // While simulating: a left click on a sun, planet or moon shows its name next to the mouse for a few seconds
        void updateBodyNameOnClick(Ogre::Real dt);

        void destroyBodyNameWidget(void);

        // Moves and rotates the universe frame around the ship while the inverse free flight is active
        void updateFreeFlight(Ogre::Real dt);

        // Sends the inverse frame orientation to the sky postprocess material (sky cubemap is fixed in the universe)
        void applySkyRotation(void);

        // Phase 2 atmosphere: finds the nearest planet with atmosphere (ProceduralPlanetComponent) and feeds the sky pass constants of NOWASkyPostprocess.
        // sunDirection = direction TO the sun as used for the lighting (faked day/night on the surface)
        void updatePlanetAtmosphere(const Ogre::Vector3& cameraPosition, const Ogre::Vector3& sunDirection, Ogre::Real dt);

        // Atmosphere of a further planet (not the nearest one): only its glow in the sky pass, no haze, no sun disk, no clouds
        struct ExtraAtmosphere
        {
            Ogre::Vector3 centre = Ogre::Vector3::ZERO;       // World position of the planet (made camera relative in the render closure)
            Ogre::Vector4 radii = Ogre::Vector4::ZERO;        // Planet radius, atmosphere radius, scale height, intensity
            Ogre::Vector4 sunDirection = Ogre::Vector4::ZERO; // Direction from the planet to its sun, w = density
            Ogre::Vector3 color = Ogre::Vector3::ZERO;        // Rayleigh colour
            Ogre::Vector3 sunset = Ogre::Vector3::ZERO;       // Mie tint when the sun is low
        };

        // Number of further atmospheres the sky shader can draw besides the nearest one (atmoCentre1 .. atmoCentre3 in NOWASkyPostprocess_ps)
        static constexpr size_t MaxExtraAtmospheres = 3;

        // Writes the atmosphere constants into the sky material and the haze materials (render thread closure), enabled = false switches the atmosphere off.
        // hazeScale = strength of the haze on objects (phase 3), 0 = none
        // planetCentre = world position of the planet: the closure makes it relative to the rendering camera on the render thread (exact for the frame).
        // extraAtmospheres = the next nearest planets (at most MaxExtraAtmospheres), drawn as glow in the sky only.
        void applyAtmosphereShaderConstants(bool enabled, const Ogre::Vector3& planetCentre, const Ogre::Vector4& radii, const Ogre::Vector3& sunDirection, Ogre::Real density, const Ogre::Vector3& atmosphereColor, const Ogre::Vector3& sunsetColor,
            Ogre::Real hazeScale, const std::vector<ExtraAtmosphere>& extraAtmospheres);

        // Phase 3: enables/disables the PlanetHaze (or PlanetHazeMsaa) compositor node in the primary workspace. Only acts when the wish, the workspace or MSAA changed.
        void updatePlanetHazeNode(bool wanted);

        // Phase 4: writes the cloud shell of the planet into the Clouds materials (CloudsComponent shader). planetCentre.w: 1 = shell, -1 = no clouds,
        // 0 = old world-Y layer. shell: x = bottom radius, y = top radius, z = coverage. persistent = false writes once and removes the closure (reset).
        void applyCloudShellConstants(const Ogre::Vector4& planetCentre, const Ogre::Quaternion& inversePlanetOrientation, const Ogre::Vector4& shell, bool persistent);

        /**
         * @brief   Diagnostic: logs the cloud shell state ("planet ...", "none: ...", "not updated: ...") once whenever it changes.
         */
        void logCloudShellState(const Ogre::String& state);

        // Shows the sun game object again that was hidden inside an atmosphere
        void restoreHiddenSun(void);

        // Current world position of the sun of the given system (from the universe frame if known, else from the scene node)
        Ogre::Vector3 getSunWorldPosition(const SolarSystem& system, const GameObjectPtr& sunGo) const;

        // Places the sun GOs through the universe frame (kinematic, like the planets)
        void placeSunsThroughFrame(void);

        // Attaches or releases the ship parts depending on piloted / free flight / landed (see setShipParts)
        void updateShipParts(void);

        // Hangs the nodes of all ship parts under the flight body node and switches their physics off
        void attachShipParts(GameObjectPtr flightGo);

        // Turns the flight body upright in the world (character gravity in space is world -Y) and the universe frame by the same rotation around it
        bool levelShipForFreeFlight(GameObjectPtr flightGo, Ogre::Quaternion& outLevelOrientation);

        // Puts the nodes of all ship parts back to their old parent at the current pose and switches their physics on there
        // (overrideOrientation: the flight body was just turned to this orientation, its body may still report the old one;
        //  overridePosition: the ship was just set down at this position, e.g. on the ground fitted landing pose)
        void releaseShipParts(GameObjectPtr flightGo, bool overrideOrientation, const Ogre::Quaternion& orientation, bool overridePosition = false, const Ogre::Vector3& position = Ogre::Vector3::ZERO);

        // Landing pose of the walkable ship on the terrain under its landing gear footprint (see setShipLandingFootprint). The ground under the
        // 4 feet + the centre is sampled from PlanetTerra, the ship is tilted onto that ground (max 25 deg) and lowered along the radial direction
        // until the highest foot stands on the ground. False if there is no footprint or no PlanetTerra.
        bool computeShipGroundPose(const Ogre::Vector3& shipPosition, const Ogre::Quaternion& uprightOrientation, const Ogre::Vector3& radialUp, Ogre::Real settleHeight, Ogre::Vector3& outPosition, Ogre::Quaternion& outOrientation);

        // Flight body collidable again after a pass through descent (see LANDING)
        void endLandingPassThrough(void);

        // Removes the ship parts and the flight body from the surface object lists of all planets and moons
        void removeShipPartsFromSurfaceObjects(void);

        // Puts the flight body into the Newton world (attached: it flies and collides) or takes it out (released: the character walks inside
        // its convex hull). Attention: a not collidable shape is NOT enough in Newton 4: the contacts of a not collidable shape are still fully
        // calculated (collision mode only drops the points at the end), so the 45 m hull over the room tree collisions cost ~180 ms per step.
        void setShipFlightBodyInWorld(GameObject* flightGo, bool inWorld);

        // Registers the ship parts and the flight body as surface objects of the given planet or moon (after a landing)
        void registerShipPartsOnBody(unsigned long bodyId);

        // Puts every ship part back to its pose from simulation start (attached parts are released first)
        void restoreShipParts(bool isDestroying);

        // Puts every planet, moon and sun back to its world pose of the simulation start (the orbits and the free flight moved them)
        void restoreBodyStartPoses(void);

        // Ogre-Next does not update a moved SCENE_STATIC node (transform and culling bounds) by itself: notifies the scene manager for every static node of the given game objects
        void notifyStaticNodesDirty(const std::vector<unsigned long>& gameObjectIds);

        // Diagnostic: logs for every surface object of the body where its node really is on the render thread (derived position, world AABB, visibility,
        // static, rendering distance, camera distance, height above the body centre compared with the camera)
        void logSurfaceObjectsRenderState(const OrbitalBody& body, const Ogre::String& tag);

        // Computes SurfaceObject::groundShift for the body: objects closer than 60 m form a cluster. Clusters of 10+ objects (ships, buildings) that are
        // tilted 2..45 deg are turned upright (radial) rigidly around the object nearest to their centre. Then the cluster is lifted along its radial
        // direction until every object is at least as high above the LOD ground as it was above the editor ground (nothing ends up under ground).
        void computeSurfaceGroundShift(OrbitalBody& body);

        // Adds the movable objects of the attached ship parts to the given list (landing rays must not hit the own ship)
        void appendShipPartMovables(std::vector<Ogre::MovableObject*>& movableObjects) const;

    private:
        void handleSceneParsed(EventDataPtr eventData);

    private:
        Ogre::String name;

        // ---- Variants --------------------------------------------------------
        Variant* generate;
        Variant* randomSeed;
        Variant* solarSystemCount;
        Variant* solarSystemDistanceMin;
        Variant* solarSystemDistanceMax;
        Variant* planetsPerSystemMin;
        Variant* planetsPerSystemMax;
        Variant* useMoons;
        Variant* moonsPerPlanetMin;
        Variant* moonsPerPlanetMax;
        Variant* useMotion;
        Variant* useOcean;
        Variant* oceanProbability;
        Variant* sunRadius;
        Variant* planetRadiusMin;
        Variant* planetRadiusMax;
        Variant* moonRadius;
        Variant* orbitalDistanceMin;
        Variant* orbitalDistanceMax;
        Variant* moonOrbitalDistanceMin;
        Variant* moonOrbitalDistanceMax;
        Variant* orbitalSpeedMin;
        Variant* orbitalSpeedMax;
        Variant* axialSpeedMin;
        Variant* axialSpeedMax;
        Variant* playerGameObjectId;
        Variant* cameraGameObjectId;
        Variant* sunLightGameObjectId;
        Variant* farClipSpace;
        Variant* farClipSurface;
        Variant* farClipTransitionSpeed;
        Variant* scale;
        Variant* autoPauseOrbit;
        Variant* landingCategories;
        Variant* inverseFreeFlight;

        // ---- Runtime state ---------------------------------------------------
        std::vector<SolarSystem> solarSystems;
        std::vector<unsigned long> ownedGameObjectIds;
        float elapsedTime;
        // Name of the clicked body (see updateBodyNameOnClick). The widget is used on the render thread only.
        bool bodyNameMouseDown = false;
        Ogre::Real bodyNameTimeLeft = 0.0f;
        MyGUI::TextBox* bodyNameWidget = nullptr;
        float currentFarClip;
        // Universe frame (see getUniverseFramePosition). Position in double: the universe is large, a float frame would jitter.
        double universeFramePositionX = 0.0;
        double universeFramePositionY = 0.0;
        double universeFramePositionZ = 0.0;
        Ogre::Quaternion universeFrameOrientation = Ogre::Quaternion::IDENTITY;
        // Inverse free flight state (see setShipMotion)
        bool freeFlightActive = false;
        Ogre::Vector3 shipMotionVelocity = Ogre::Vector3::ZERO;
        Ogre::Vector3 shipMotionOmega = Ogre::Vector3::ZERO;
        // Walkable ship (see setShipParts)
        struct ShipPart
        {
            unsigned long gameObjectId = 0ul;
            Ogre::SceneNode* sceneNode = nullptr;
            Ogre::SceneNode* originalParentNode = nullptr;
            bool wasStatic = false;
            bool staticCaptured = false;
            Ogre::Vector3 savedWorldPosition = Ogre::Vector3::ZERO; // Pose at simulation start, restored when the simulation stops
            Ogre::Quaternion savedWorldOrientation = Ogre::Quaternion::IDENTITY;
            Ogre::Vector3 localPosition = Ogre::Vector3::ZERO; // Fixed pose in the ship (relative to the flight body), from the poses at simulation start
            Ogre::Quaternion localOrientation = Ogre::Quaternion::IDENTITY;
            Ogre::Vector3 releasedPosition = Ogre::Vector3::ZERO; // World pose at the last release
            Ogre::Quaternion releasedOrientation = Ogre::Quaternion::IDENTITY;
        };
        std::vector<ShipPart> shipParts;
        unsigned long shipFlightGameObjectId = 0ul;
        Ogre::String shipPartsTagName;
        Ogre::Vector3 shipFlightSavedPosition = Ogre::Vector3::ZERO;
        Ogre::Quaternion shipFlightSavedOrientation = Ogre::Quaternion::IDENTITY;
        bool shipFlightSavedCollidable = true;
        bool shipFlightSavedActivated = true;
        // [SHIP-DIAG] log every 120 updates while the ship flight body is the player
        unsigned int shipDiagCounter = 0;
        bool shipPiloted = false;
        bool shipPartsAttached = false;
        unsigned long shipPartsRegisteredBodyId = 0ul; // Body the parts were registered on by registerShipPartsOnBody (0 = none)

        // Diagnostic of showSurfaceObjects: second log some frames later (does a node jump back?)
        unsigned long surfaceDiagBodyId = 0ul;
        int surfaceDiagFramesLeft = 0;
        Ogre::Real shipLandingHeight = 0.0f;
        bool postInitDone;
        bool loadedFromFile;             // True when solarSystems were restored from scene XML -- skip generateUniverse.
        Ogre::Light* cachedSunLight;     // Raw ptr to the hijacked scene directional light
        Ogre::Vector3 currentLightColor; // Lerp target for smooth system transitions
        float currentLightPower;
        bool playerOnSurface; // True when any planet has orbitalPaused==true
        bool firstLightFrame;

        // ---- Lua delegation closures -----------------------------------------
        luabind::object planetEnteredClosureFunction;
        luabind::object planetLeftClosureFunction;
        luabind::object universeGeneratedClosureFunction;
        luabind::object cannotLandFunction;
        luabind::object landingClosureFunction;
        luabind::object landedClosureFunction;
        // Attached to each planet/moon's AreaOfInterestComponent at generateUniverse time.
        // Destroyed in destroyUniverse.
        std::vector<PlanetOrbitObserver*> planetObservers;
        std::set<unsigned long> activeTriggerOverlaps;
        // Body whose area of interest the player left, but whose orbit is still paused until the player is pendingResumeDistance away from
        // its centre. Without it the ship flapped at the edge: leave -> orbit resumes -> the planet moves into the ship again -> enter -> pause.
        unsigned long pendingResumeBodyId = 0ul;
        Ogre::Real pendingResumeDistance = 0.0f;

        // Texture pools built once per generateUniverse() call from TerrainTextures group.
        std::vector<Ogre::String> sunTextures;
        std::vector<Ogre::String> moonTextures;
        std::vector<Ogre::String> planetTextures;
        std::vector<Ogre::String> sunNormalTextures;
        std::vector<Ogre::String> moonNormalTextures;
        std::vector<Ogre::String> planetNormalTextures;

        AtmosphereComponent* cachedAtmosphereComponent;

        // Landing state machine
        LandingState landingState;
        Ogre::Vector3 landingBodyCentre;
        float landingBodyRadius;
        unsigned long landedOnBodyId;
        float landingAltitudeThreshold; // auto-land below this (units)
        float takeoffClearanceAltitude; // takeoff done above this (units)
        float takeoffSpeed;             // units/s during ascent
        bool landingInputLocked;
        bool landingFired;
        float landingDebugTimer;
        float fakeLightElapsed;
        float fakeLightAxialSpeed;
        // The sun direction the light (and so the shadows) got last time on the surface: it only follows the turning sun in steps, see update.
        Ogre::Vector3 shadowSunDirection;
        // Spin axis of the body the player landed on (world, frozen with the planet): the faked sun turns around it (day/night)
        Ogre::Vector3 landingSpinAxis;

        // Planet atmosphere (sky pass): the planet whose atmosphere is drawn, searched a few times per second
        unsigned long atmospherePlanetId = 0ul;
        // The next nearest planets with atmosphere (at most MaxExtraAtmospheres, nearest first): their glow is drawn in the sky too
        std::vector<unsigned long> atmosphereExtraPlanetIds;
        Ogre::Real atmosphereSearchTimer = 0.0f;
        // Diagnostic: position of the camera game object (Camera GameObject Id) vs. the rendering camera, logged every 2 s
        Ogre::Vector3 diagCameraGameObjectPosition = Ogre::Vector3::ZERO;
        Ogre::Real atmosphereDiagTimer = 0.0f;
        bool atmosphereShaderActive = false;
        // The sun game object is hidden while the camera is inside an atmosphere: the sky pass draws the faked sun disk instead
        unsigned long hiddenSunGameObjectId = 0ul;
        // Haze on objects (phase 3): state of the PlanetHaze compositor node, the workspace it was set for (a new workspace starts with it disabled)
        Ogre::CompositorWorkspace* hazeWorkspace = nullptr;
        bool hazeNodeEnabled = false;
        bool hazeNodeMsaa = false;
        // Clouds (phase 4): planet shell constants were written (reset sets them back to zero)
        bool cloudShellActive = false;
        // Diagnostic: last logged cloud shell state
        Ogre::String lastCloudShellState;
        bool shadowsConfiguredForSurface;
        bool landingContactActive;
        float landingContactTimer;
        // Blocked landing: position where the ship last moved, and how long it has not moved since (see LANDING in updateLanding)
        Ogre::Vector3 landingStallPosition = Ogre::Vector3::ZERO;
        float landingStallTimer = 0.0f;
        // Walkable ship landing on the ground under its feet (setShipLandingFootprint)
        Ogre::Real shipLandingHalfWidth = 0.0f;
        Ogre::Real shipLandingHalfLength = 0.0f;
        bool landingFitValid = false; // resolvedLandingTarget + landingFitOrientation are the ground fitted pose
        Ogre::Quaternion landingFitOrientation = Ogre::Quaternion::IDENTITY;
        bool landingPassThrough = false;  // flight body not collidable for the last metres (trees, rocks, ground bumps)
        bool shipLandedPoseValid = false; // parts are released at shipLandedPosition/-Orientation after LANDED
        Ogre::Vector3 shipLandedPosition = Ogre::Vector3::ZERO;
        Ogre::Quaternion shipLandedOrientation = Ogre::Quaternion::IDENTITY;
        Ogre::Real surfaceBlend;

        Ogre::Vector3 currentAmbientUpper;
        Ogre::Vector3 currentAmbientLower;

        // Ray query for flat landing spot search
        Ogre::RaySceneQuery* landingRayQuery;

        // The resolved flat landing target (world space), valid once findFlatLandingSpot succeeds
        Ogre::Vector3 resolvedLandingTarget;
        bool resolvedLandingTargetValid;
        Ogre::Real currentLandingPlanetGradient;
        unsigned int landingCategoriesId;

        // Tuning
        static constexpr float LANDING_MAX_GRADIENT_DEG = 15.0f; // max acceptable slope
        static constexpr float LANDING_SEARCH_RADIUS = 30.0f;    // search radius on surface
        static constexpr int LANDING_SEARCH_RINGS = 4;           // concentric rings
        static constexpr int LANDING_SEARCH_RING_STEPS = 8;      // samples per ring
    };

} // namespace NOWA

#endif // UNIVERSUM_COMPONENT_H
