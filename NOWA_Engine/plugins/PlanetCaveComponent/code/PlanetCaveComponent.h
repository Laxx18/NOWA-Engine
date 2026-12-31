/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef PLANET_CAVE_COMPONENT_H
#define PLANET_CAVE_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"

#include <memory>
#include <vector>

namespace NOWA
{
    class PlanetTerraComponent;

    /**
     * @class PlanetCaveComponent
     * @brief Walkable caves in a PlanetTerra planet: an entrance in a slope (or a canyon wall), a winding tunnel that leads down and a hall at its end.
     *
     * Nothing is stored: every cave is generated from 'Seed' and its index on the LOD surface of PlanetTerra, so the caves exist only while
     * simulating (the chunk LOD runs). 'Cave Count' and 'Seed' are pushed by a ProceduralPlanetComponent on the same game object, if there is one.
     *
     * PLACEMENT: per cave a number of random candidate points is rated (slope at least 'Entrance Min Slope', above the sea, not in a city, not too
     * close to another cave, bonus on canyon walls if 'Prefer Canyon Walls'). The tunnel heads uphill, i.e. into the slope. For the best candidates
     * the whole path is tried: the floor descends with 'Tunnel Slope' down to 'Cave Depth' below the entrance and is pushed deeper where the terrain
     * above would come closer than 1 m to the ceiling (also at the sides). A candidate whose floor would need a slope above 30 degrees is dropped.
     *
     * SHAPE: one closed tube along the path. Its cross section is an ellipse with a flat floor (always walkable), the walls are displaced by noise
     * ('Wall Roughness', never the floor). At the end the tube widens into the hall ('Hall Radius', 'Hall Height') and closes.
     *
     * ENTRANCE: PlanetTerra leaves out the terrain quads in a rectangle over the start of the tunnel (setSurfaceHole) and no chunk skirts hang into it.
     * Where the tube still lies above the terrain, a rock hood (outer shell, closed towards the inside) covers it, so the entrance is an arch of rock
     * that stands out of the slope.
     *
     * COLLISION: the triangles of the cave are a static tree collision of PlanetTerra (setUndergroundCollision), created and destroyed together with the
     * LOD collision tiles (planet standing still, camera nearby). The base hull of the planet is lowered below the cave.
     *
     * ATTACHED TO THE PLANET: one Item per cave below a node of the planet's scene node, vertices relative to the entrance (small floats).
     *
     * THREADS: all math on the logic thread, at most one cave per frame. Meshes, items and nodes are created and destroyed in render commands.
     */
    class EXPORTED PlanetCaveComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<PlanetCaveComponent> PlanetCaveComponentPtr;

        /**
         * @brief Ogre objects of one cave. Created, used and destroyed ONLY on the render thread.
         */
        struct CaveRender
        {
            Ogre::SceneNode* node = nullptr;
            Ogre::Item* item = nullptr;
            Ogre::String meshName;
        };

        /**
         * @brief One generated cave, planet-local. Logic thread only.
         */
        struct Cave
        {
            unsigned long id = 0ul;
            Ogre::Vector3 entrance = Ogre::Vector3::ZERO;   ///< Floor point at the entrance
            Ogre::Vector3 hallCentre = Ogre::Vector3::ZERO; ///< Floor point in the middle of the hall
            Ogre::Vector3 boundsCentre = Ogre::Vector3::ZERO;
            Ogre::Real boundsRadius = 0.0f;
            std::vector<Ogre::Vector3> pathFloor; ///< Floor centre line (one point per metre)
            std::vector<Ogre::Vector3> pathUp;    ///< Radial up per path point
            std::vector<Ogre::Real> pathHalfWidth;
            std::vector<Ogre::Real> pathHeight;
            std::vector<Ogre::Real> pathS;      ///< Distance along the tunnel from the entrance (m)
            Ogre::Real mouthEnd = 0.0f;         ///< End of the entrance (m along the tunnel)
            std::vector<Ogre::Vector3> torches; ///< Torch light positions on the walls
            std::shared_ptr<CaveRender> render;
        };

    public:
        PlanetCaveComponent();

        virtual ~PlanetCaveComponent();

        /**
         * @see Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see Ogre::Plugin::initialise
         */
        virtual void initialise() override;

        /**
         * @see Ogre::Plugin::shutdown
         */
        virtual void shutdown() override;

        /**
         * @see Ogre::Plugin::uninstall
         */
        virtual void uninstall() override;

        /**
         * @see Ogre::Plugin::getName
         */
        virtual const Ogre::String& getName() const override;

        /**
         * @see Ogre::Plugin::getAbiCookie
         */
        virtual void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;

        /**
         * @see GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see GameObjectComponent::onCloned
         */
        virtual bool onCloned(void) override;

        /**
         * @see GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void) override;

        /**
         * @see GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        /**
         * @see GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see GameObjectComponent::executeAction
         */
        virtual bool executeAction(const Ogre::String& actionId, NOWA::Variant* attribute) override;

        /**
         * @see GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        /**
         * @see GameObjectComponent::isActivated
         */
        virtual bool isActivated(void) const override;

        virtual Ogre::String getClassName(void) const override
        {
            return "PlanetCaveComponent";
        }

        virtual Ogre::String getParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("PlanetCaveComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "PlanetCaveComponent";
        }

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Walkable caves in a planet (PlanetTerraComponent on the same game object): entrance in a slope or canyon wall, a winding tunnel "
                   "down into the ground and a hall at its end. Generated from the seed while simulating (LOD surface), nothing is stored. "
                   "Cave Count and Seed come from a ProceduralPlanetComponent on the same game object, if there is one.";
        }

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        static bool canStaticAddComponent(GameObject* gameObject);

        // ========== Settings ==========

        void setCaveCount(unsigned int caveCount);
        unsigned int getCaveCount(void) const;

        void setSeed(unsigned int seed);
        unsigned int getSeed(void) const;

        void setTunnelWidth(Ogre::Real width);
        Ogre::Real getTunnelWidth(void) const;

        void setTunnelHeight(Ogre::Real height);
        Ogre::Real getTunnelHeight(void) const;

        void setTunnelLength(Ogre::Real length);
        Ogre::Real getTunnelLength(void) const;

        /**
         * @brief Descent of the tunnel floor in degrees.
         */
        void setTunnelSlope(Ogre::Real degrees);
        Ogre::Real getTunnelSlope(void) const;

        /**
         * @brief 0 = straight tunnel, 1 = strongly winding.
         */
        void setTunnelWinding(Ogre::Real winding);
        Ogre::Real getTunnelWinding(void) const;

        /**
         * @brief How far the floor goes down below the entrance (metres).
         */
        void setCaveDepth(Ogre::Real depth);
        Ogre::Real getCaveDepth(void) const;

        void setHallRadius(Ogre::Real radius);
        Ogre::Real getHallRadius(void) const;

        void setHallHeight(Ogre::Real height);
        Ogre::Real getHallHeight(void) const;

        void setWallRoughness(Ogre::Real roughness);
        Ogre::Real getWallRoughness(void) const;

        void setEntranceMinSlope(Ogre::Real degrees);
        Ogre::Real getEntranceMinSlope(void) const;

        void setPreferCanyonWalls(bool preferCanyonWalls);
        bool getPreferCanyonWalls(void) const;

        void setDatablockName(const Ogre::String& datablockName);
        Ogre::String getDatablockName(void) const;

        /**
         * @brief Metres of one texture repetition along the tunnel and around it.
         */
        void setTextureScale(Ogre::Real scale);
        Ogre::Real getTextureScale(void) const;

        /**
         * @brief How dark it is around the camera right now: 0 outside, up to 'Cave Darkness' deep in a cave.
         */
        Ogre::Real getCaveDarkness(void) const;

        void setCaveDarkness(Ogre::Real caveDarkness);
        Ogre::Real getCaveDarknessStrength(void) const;

        void setDarknessDepth(Ogre::Real darknessDepth);
        Ogre::Real getDarknessDepth(void) const;

        void setTorchSpacing(Ogre::Real torchSpacing);
        Ogre::Real getTorchSpacing(void) const;

        void setTorchColor(const Ogre::Vector3& torchColor);
        Ogre::Vector3 getTorchColor(void) const;

        void setTorchPower(Ogre::Real torchPower);
        Ogre::Real getTorchPower(void) const;

        void setTorchRange(Ogre::Real torchRange);
        Ogre::Real getTorchRange(void) const;

        void setMaxTorchLights(unsigned int maxTorchLights);
        unsigned int getMaxTorchLights(void) const;

        void setViewDistance(Ogre::Real viewDistance);
        Ogre::Real getViewDistance(void) const;

        void setCastShadows(bool castShadows);
        bool getCastShadows(void) const;

        /**
         * @brief Destroys all caves; they are generated again (while simulating).
         */
        void regenerate(void);

        /**
         * @brief Number of caves that exist right now (can be lower than 'Cave Count' if no fitting place was found).
         */
        unsigned int getGeneratedCaveCount(void) const;

        /**
         * @brief World position of the entrance floor of a generated cave (ZERO if the index does not exist).
         */
        Ogre::Vector3 getEntrancePosition(unsigned int index) const;

        /**
         * @brief World position of the hall floor centre of a generated cave (ZERO if the index does not exist).
         */
        Ogre::Vector3 getHallPosition(unsigned int index) const;

        /**
         * @brief True if the world position lies inside one of the caves (e.g. for darkness, music or sounds in Lua).
         */
        bool isInsideCave(const Ogre::Vector3& worldPosition) const;

    public:
        static Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static Ogre::String AttrCaveCount(void)
        {
            return "Cave Count";
        }
        static Ogre::String AttrSeed(void)
        {
            return "Seed";
        }
        static Ogre::String AttrTunnelWidth(void)
        {
            return "Tunnel Width";
        }
        static Ogre::String AttrTunnelHeight(void)
        {
            return "Tunnel Height";
        }
        static Ogre::String AttrTunnelLength(void)
        {
            return "Tunnel Length";
        }
        static Ogre::String AttrTunnelSlope(void)
        {
            return "Tunnel Slope";
        }
        static Ogre::String AttrTunnelWinding(void)
        {
            return "Tunnel Winding";
        }
        static Ogre::String AttrCaveDepth(void)
        {
            return "Cave Depth";
        }
        static Ogre::String AttrHallRadius(void)
        {
            return "Hall Radius";
        }
        static Ogre::String AttrHallHeight(void)
        {
            return "Hall Height";
        }
        static Ogre::String AttrWallRoughness(void)
        {
            return "Wall Roughness";
        }
        static Ogre::String AttrEntranceMinSlope(void)
        {
            return "Entrance Min Slope";
        }
        static Ogre::String AttrPreferCanyonWalls(void)
        {
            return "Prefer Canyon Walls";
        }
        static Ogre::String AttrDatablock(void)
        {
            return "Datablock";
        }
        static Ogre::String AttrTextureScale(void)
        {
            return "Texture Scale";
        }
        static Ogre::String AttrViewDistance(void)
        {
            return "View Distance";
        }
        static Ogre::String AttrCastShadows(void)
        {
            return "Cast Shadows";
        }
        static Ogre::String AttrCaveDarkness(void)
        {
            return "Cave Darkness";
        }
        static Ogre::String AttrDarknessDepth(void)
        {
            return "Darkness Depth";
        }
        static Ogre::String AttrTorchSpacing(void)
        {
            return "Torch Spacing";
        }
        static Ogre::String AttrTorchColor(void)
        {
            return "Torch Color";
        }
        static Ogre::String AttrTorchPower(void)
        {
            return "Torch Power";
        }
        static Ogre::String AttrTorchRange(void)
        {
            return "Torch Range";
        }
        static Ogre::String AttrMaxTorchLights(void)
        {
            return "Max Torch Lights";
        }
        static Ogre::String AttrRegenerate(void)
        {
            return "Regenerate";
        }
        static Ogre::String ActionRegenerate(void)
        {
            return "PlanetCaveComponent.Regenerate";
        }

    private:
        /**
         * @brief Settings of one generation run (copied from the variants).
         */
        struct Settings
        {
            Ogre::Real halfWidth = 3.0f;
            Ogre::Real height = 4.5f;
            Ogre::Real length = 120.0f;
            Ogre::Real slopeTan = 0.2f;
            Ogre::Real winding = 0.5f;
            Ogre::Real depth = 25.0f;
            Ogre::Real hallRadius = 14.0f;
            Ogre::Real hallHeight = 10.0f;
            Ogre::Real roughness = 0.6f;
            Ogre::Real minSlopeDegrees = 15.0f;
            bool preferCanyonWalls = true;
            Ogre::Real textureScale = 4.0f;
        };

        /**
         * @brief One planned ring of the tube: floor point, frame and size.
         */
        struct Ring
        {
            Ogre::Real s = 0.0f;
            Ogre::Vector3 floor = Ogre::Vector3::ZERO;
            Ogre::Vector3 up = Ogre::Vector3::UNIT_Y;
            Ogre::Vector3 forward = Ogre::Vector3::UNIT_Z;
            Ogre::Vector3 side = Ogre::Vector3::UNIT_X;
            Ogre::Real halfWidth = 1.0f;
            Ogre::Real height = 1.0f;
            Ogre::Real roughness = 0.0f;
            bool hood = false;
        };

        struct Mesh
        {
            std::vector<Ogre::Vector3> positions;
            std::vector<Ogre::Vector3> normals;
            std::vector<Ogre::Vector2> uvs;
            std::vector<Ogre::Vector3> uvTangents;
            std::vector<Ogre::Real> handedness;
            std::vector<Ogre::uint32> indices;
        };

        PlanetTerraComponent* findPlanetTerraComponent(void) const;

        Settings readSettings(void) const;

        /**
         * @brief Searches a place for cave index and plans its rings. False if no candidate fits.
         */
        bool planCave(PlanetTerraComponent* planetTerraComponent, unsigned int index, const Settings& settings, std::vector<Ring>& outRings, Ogre::Real& outMouthEnd, Ogre::Real& outCaveDropDepth) const;

        /**
         * @brief Plans the rings from an entrance point along a heading. False if the tunnel would break out of the ground or be too steep.
         */
        bool planPath(PlanetTerraComponent* planetTerraComponent, const Ogre::Vector3& entranceDir, const Ogre::Vector3& heading, unsigned int index, const Settings& settings, std::vector<Ring>& outRings, Ogre::Real& outMouthEnd,
            Ogre::Real& outCaveDropDepth) const;

        void buildMesh(const std::vector<Ring>& rings, const Settings& settings, Mesh& outMesh) const;

        void buildCave(PlanetTerraComponent* planetTerraComponent, unsigned int index);

        void createCaveRender(const Cave& cave, const Mesh& mesh);

        void destroyCaveRender(const std::shared_ptr<CaveRender>& caveRender);

        void destroyAllCaves(bool wait);

        void ensureRootNode(void);

        void destroyRootNode(void);

        // Darkness around the camera (sun and ambient of the UniversumComponent via PlanetTerraComponent::setCaveShelter) and the torch lights
        void updateAtmosphere(PlanetTerraComponent* planetTerraComponent, Ogre::Real dt);

        void placeTorches(Cave& cave, const std::vector<Ring>& rings) const;

        void destroyTorchLights(void);

        Ogre::Vector3 localToWorld(const Ogre::Vector3& local) const;

        // Smooth value noise in [-1, 1]
        Ogre::Real noise3(const Ogre::Vector3& p) const;

    private:
        Ogre::String name;

        Variant* activated;
        Variant* caveCount;
        Variant* seed;
        Variant* tunnelWidth;
        Variant* tunnelHeight;
        Variant* tunnelLength;
        Variant* tunnelSlope;
        Variant* tunnelWinding;
        Variant* caveDepth;
        Variant* hallRadius;
        Variant* hallHeight;
        Variant* wallRoughness;
        Variant* entranceMinSlope;
        Variant* preferCanyonWalls;
        Variant* datablock;
        Variant* textureScale;
        Variant* viewDistance;
        Variant* castShadows;
        Variant* caveDarkness;
        Variant* darknessDepth;
        Variant* torchSpacing;
        Variant* torchColor;
        Variant* torchPower;
        Variant* torchRange;
        Variant* maxTorchLights;
        Variant* regenerateButton;

        // Render thread only
        Ogre::SceneNode* rootNode;
        std::vector<Ogre::Light*> torchLights;

        // Logic thread only
        Ogre::Real currentDarkness = 0.0f;
        Ogre::Real torchTime = 0.0f;
        bool torchClosureActive = false;

        // Logic thread only
        std::vector<Cave> caves;
        unsigned int nextCaveIndex;
        bool generationRequested;
        unsigned int meshCounter;
    };

} // namespace NOWA

#endif
