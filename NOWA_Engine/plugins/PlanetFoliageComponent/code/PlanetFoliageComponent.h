/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef PLANET_FOLIAGE_COMPONENT_H
#define PLANET_FOLIAGE_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace OgreNewt
{
    class Body;
}

namespace NOWA
{
    class PlanetTerraComponent;

    /**
     * @class PlanetFoliageComponent
     * @brief Grass, bushes and trees on a PlanetTerra planet, streamed in tiles around the camera.
     *
     * Nothing is stored: every tile is generated from a hash of (seed, cube face, tile, rule), so a tile that comes back into
     * range looks exactly as before. Only the tiles within the view distance of a rule exist.
     *
     * TILES: the planet is a cube sphere: 6 faces, each split into N x N tiles of about 'Tile Size' meters (tangent warped, so the
     * tiles are nearly equal in size). Each rule has its own view distance: grass e.g. 60 m, trees 400 m. Per frame at most
     * 'Tiles Per Frame' tiles are created, the nearest first.
     *
     * SURFACE: a placement point is a direction from the planet centre. The ray along it is intersected with the triangles of the
     * PlanetTerra mesh (the quad of the lat/lon grid and its neighbours), so every instance stands exactly on the RENDERED surface
     * (the bilinear height sample sits on the sphere, up to ~1 m above the flat triangles of a 64 segment planet with r = 1000).
     * Slope = angle between the triangle normal and the radial direction.
     *
     * UP: the radial direction, blended towards the triangle normal by 'Align To Normal'. Meshes have Y up (Lax 2026-12-08).
     *
     * ATTACHED TO THE PLANET: all tiles hang below a foliage node, a child of the planet's scene node, in planet-local coordinates.
     * Moving, rotating, freezing or teleporting the planet (UniversumComponent) moves the foliage along for free.
     *
     * THREADS: tile generation is plain math on the logic thread (it reads the CPU arrays of PlanetTerra, which belong to the logic
     * thread), bounded by 'Tiles Per Frame'. Meshes, items and nodes are created and destroyed in render commands (enqueue, no
     * wait), in order: a destroy always runs after the create of the same tile. The logic thread never touches an Ogre pointer of a
     * tile, it only keeps the shared render record alive.
     *
     * WIND: grass uses a Wind HLMS datablock ('Rule Grass Datablock', e.g. GrassMaterial) and gets the custom parameter
     * HlmsWind::PlanetUpFromNormalCustomParameter: the shader bends the blade only in the tangent plane of the planet (the blade
     * normal is the local up). Without it the world space wind would stretch the blades on the sides of the planet.
     *
     * LAYERS: 'Rule Layer Weights' (R dirt, G grass, B sand, A rock, as ProceduralPlanetComponent paints them) is multiplied with
     * the blend weights of PlanetTerra at the instance: 1 1 1 1 = everywhere, 0.2 1 0 0 = forest on grass, a little on dirt, never
     * on sand or rock. Water stays free via the height range (min above the ocean radius).
     *
     * COLLISION: rules with 'Rule Collision Radius' > 0 get one static compound of cylinders per tile, but only for the tiles
     * within 'Collision Distance' of the camera (created at most one per frame, destroyed again when out of range). The bodies carry
     * the planet's PhysicsArtifactComponent as user data and the planet's category, so for the game the trees are part of the
     * planet. They are only kept while the planet stands still (landed); when the planet moves they are destroyed.
     *
     * RULE MESH empty = procedural cross-quad grass blades (one mesh per tile), else one Item per instance (Ogre-Next instances
     * equal mesh + datablock automatically).
     */
    class EXPORTED PlanetFoliageComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<PlanetFoliageComponent> PlanetFoliageComponentPtr;

        /**
         * @brief Where a rule may place instances relative to the canyons of PlanetTerra (canyons exist only on the LOD surface, while simulating).
         */
        enum class CanyonFilter
        {
            Anywhere,      // no canyon test
            CanyonRim,     // on the plateau just at the edge of a canyon and on the upper lip (rock towers, boulders)
            CanyonWall,    // on the stepped walls (fallen rocks, overhang pieces)
            CanyonFloor,   // on the flat canyon floor
            CanyonRegion,  // anywhere inside a canyon region (mesas)
            OutsideCanyons // never in or near a canyon
        };

        /**
         * @brief One vegetation type.
         */
        struct Rule
        {
            Ogre::String meshName; // empty = procedural grass
            Ogre::String grassDatablock = "GrassMaterial";
            Ogre::Real density = 1.0f; // instances per m^2
            Ogre::Real viewDistance = 60.0f;
            Ogre::Vector2 heightRange = Ogre::Vector2(-100000.0f, 100000.0f); // height above the planet radius
            Ogre::Real maxSlope = 30.0f;                                      // degrees
            Ogre::Real alignToNormal = 0.0f;
            Ogre::Vector2 scaleRange = Ogre::Vector2(0.8f, 1.2f);
            Ogre::Vector2 bladeSize = Ogre::Vector2(0.15f, 0.5f); // grass: half width, height
            bool castShadows = false;
            Ogre::Vector4 layerWeights = Ogre::Vector4(1.0f, 1.0f, 1.0f, 1.0f); // R dirt, G grass, B sand, A rock
            Ogre::Real collisionRadius = 0.0f;                                  // 0 = no collision
            Ogre::Real collisionHeight = 4.0f;
            CanyonFilter canyonFilter = CanyonFilter::Anywhere; // canyons of PlanetTerra (LOD surface only)
        };

        /**
         * @brief Ogre objects of one (tile, rule). Created, used and destroyed ONLY on the render thread.
         */
        struct TileRender
        {
            Ogre::SceneNode* tileNode = nullptr;
            std::vector<Ogre::SceneNode*> instanceNodes;
            std::vector<Ogre::Item*> items;
            Ogre::String meshName; // procedural grass mesh of this tile
        };

        /**
         * @brief One mesh instance, planet-local relative to the tile origin.
         */
        struct MeshInstance
        {
            Ogre::Vector3 position;
            Ogre::Quaternion orientation;
            Ogre::Real scale;
        };

        /**
         * @brief Collision of one (tile, rule). Logic thread only.
         */
        struct TileCollision
        {
            Ogre::Vector3 origin; // planet-local tile origin
            std::vector<MeshInstance> instances;
            Ogre::Real collisionRadius = 0.0f;
            Ogre::Real collisionHeight = 0.0f;
            OgreNewt::Body* body = nullptr;
        };

    public:
        PlanetFoliageComponent();

        virtual ~PlanetFoliageComponent();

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
            return "PlanetFoliageComponent";
        }

        virtual Ogre::String getParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("PlanetFoliageComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "PlanetFoliageComponent";
        }

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Grass, bushes and trees on a planet (PlanetTerraComponent on the same game object), streamed in tiles around the camera. "
                   "Nothing is stored: each tile is generated from the seed. Rule Mesh empty = procedural grass blades with a Wind datablock (Rule Grass Datablock). "
                   "Meshes have Y up. Each rule has its own view distance (grass short, trees long).";
        }

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        static bool canStaticAddComponent(GameObject* gameObject);

        // ========== Settings ==========

        void setSeed(unsigned int seed);

        unsigned int getSeed(void) const;

        void setTileSize(Ogre::Real tileSize);

        Ogre::Real getTileSize(void) const;

        void setTilesPerFrame(unsigned int tilesPerFrame);

        unsigned int getTilesPerFrame(void) const;

        void setCollisionDistance(Ogre::Real collisionDistance);

        Ogre::Real getCollisionDistance(void) const;

        /**
         * @brief If true, no foliage grows on the streets and building lots a city registered at the planet (PlanetTerraComponent::isCityOccupied).
         */
        void setAvoidCity(bool avoidCity);

        bool getAvoidCity(void) const;

        /**
         * @brief If true, no foliage grows below the sea level of an activated PlanetOceanComponent on the planet.
         */
        void setAvoidWater(bool avoidWater);

        bool getAvoidWater(void) const;

        /**
         * @brief Game object ids (comma separated, e.g. the spaceship) around which nothing grows within 'Keep Clear Radius'.
         *        When such a game object moves or lands, the tiles around it are generated again.
         */
        void setKeepClearIds(const Ogre::String& keepClearIds);

        Ogre::String getKeepClearIds(void) const;

        void setKeepClearRadius(Ogre::Real keepClearRadius);

        Ogre::Real getKeepClearRadius(void) const;

        /**
         * @brief Categories (e.g. "Spaceship+Player", same syntax as everywhere in NOWA) whose game objects keep their footprint free of foliage:
         *        nothing grows below or inside their bounding box (plus 'Exclude Margin') while they stand on the ground.
         *        When such a game object moves, the tiles around the old and the new place are generated again.
         */
        void setExcludeCategories(const Ogre::String& excludeCategories);

        Ogre::String getExcludeCategories(void) const;

        void setExcludeMargin(Ogre::Real excludeMargin);

        Ogre::Real getExcludeMargin(void) const;

        void setRuleCount(unsigned int ruleCount);

        unsigned int getRuleCount(void) const;

        void setRuleMesh(unsigned int index, const Ogre::String& meshName);

        Ogre::String getRuleMesh(unsigned int index) const;

        void setRuleGrassDatablock(unsigned int index, const Ogre::String& datablockName);

        Ogre::String getRuleGrassDatablock(unsigned int index) const;

        void setRuleDensity(unsigned int index, Ogre::Real density);

        Ogre::Real getRuleDensity(unsigned int index) const;

        void setRuleViewDistance(unsigned int index, Ogre::Real viewDistance);

        Ogre::Real getRuleViewDistance(unsigned int index) const;

        void setRuleHeightRange(unsigned int index, const Ogre::Vector2& heightRange);

        Ogre::Vector2 getRuleHeightRange(unsigned int index) const;

        void setRuleMaxSlope(unsigned int index, Ogre::Real maxSlope);

        Ogre::Real getRuleMaxSlope(unsigned int index) const;

        void setRuleAlignToNormal(unsigned int index, Ogre::Real alignToNormal);

        Ogre::Real getRuleAlignToNormal(unsigned int index) const;

        void setRuleScaleRange(unsigned int index, const Ogre::Vector2& scaleRange);

        Ogre::Vector2 getRuleScaleRange(unsigned int index) const;

        void setRuleBladeSize(unsigned int index, const Ogre::Vector2& bladeSize);

        Ogre::Vector2 getRuleBladeSize(unsigned int index) const;

        void setRuleCastShadows(unsigned int index, bool castShadows);

        bool getRuleCastShadows(unsigned int index) const;

        void setRuleLayerWeights(unsigned int index, const Ogre::Vector4& layerWeights);

        Ogre::Vector4 getRuleLayerWeights(unsigned int index) const;

        void setRuleCollisionRadius(unsigned int index, Ogre::Real collisionRadius);

        Ogre::Real getRuleCollisionRadius(unsigned int index) const;

        void setRuleCollisionHeight(unsigned int index, Ogre::Real collisionHeight);

        Ogre::Real getRuleCollisionHeight(unsigned int index) const;

        /**
         * @brief Canyon filter of a rule: "Anywhere", "Canyon Rim", "Canyon Wall", "Canyon Floor", "Canyon Region" or "Outside Canyons".
         */
        void setRuleCanyonFilter(unsigned int index, const Ogre::String& canyonFilter);

        Ogre::String getRuleCanyonFilter(unsigned int index) const;

        /**
         * @brief Destroys all tiles, they are generated again around the camera (e.g. after sculpting the planet or changing a rule).
         */
        void regenerate(void);

        /**
         * @brief Number of (tile, rule) entries that exist right now.
         */
        unsigned int getActiveTileCount(void) const;

    public:
        static Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static Ogre::String AttrSeed(void)
        {
            return "Seed";
        }
        static Ogre::String AttrTileSize(void)
        {
            return "Tile Size";
        }
        static Ogre::String AttrTilesPerFrame(void)
        {
            return "Tiles Per Frame";
        }
        static Ogre::String AttrCollisionDistance(void)
        {
            return "Collision Distance";
        }
        static Ogre::String AttrAvoidCity(void)
        {
            return "Avoid City";
        }
        static Ogre::String AttrAvoidWater(void)
        {
            return "Avoid Water";
        }
        static Ogre::String AttrKeepClearIds(void)
        {
            return "Keep Clear Ids";
        }
        static Ogre::String AttrKeepClearRadius(void)
        {
            return "Keep Clear Radius";
        }
        static Ogre::String AttrExcludeCategories(void)
        {
            return "Exclude Categories";
        }
        static Ogre::String AttrExcludeMargin(void)
        {
            return "Exclude Margin";
        }
        static Ogre::String AttrRegenerate(void)
        {
            return "Regenerate";
        }
        static Ogre::String AttrRuleCount(void)
        {
            return "Rule Count";
        }
        static Ogre::String AttrRuleMesh(void)
        {
            return "Rule Mesh ";
        }
        static Ogre::String AttrRuleGrassDatablock(void)
        {
            return "Rule Grass Datablock ";
        }
        static Ogre::String AttrRuleDensity(void)
        {
            return "Rule Density ";
        }
        static Ogre::String AttrRuleViewDistance(void)
        {
            return "Rule View Distance ";
        }
        static Ogre::String AttrRuleHeightRange(void)
        {
            return "Rule Height Range ";
        }
        static Ogre::String AttrRuleMaxSlope(void)
        {
            return "Rule Max Slope ";
        }
        static Ogre::String AttrRuleAlignToNormal(void)
        {
            return "Rule Align To Normal ";
        }
        static Ogre::String AttrRuleScaleRange(void)
        {
            return "Rule Scale Range ";
        }
        static Ogre::String AttrRuleBladeSize(void)
        {
            return "Rule Blade Size ";
        }
        static Ogre::String AttrRuleCastShadows(void)
        {
            return "Rule Cast Shadows ";
        }
        static Ogre::String AttrRuleLayerWeights(void)
        {
            return "Rule Layer Weights ";
        }
        static Ogre::String AttrRuleCollisionRadius(void)
        {
            return "Rule Collision Radius ";
        }
        static Ogre::String AttrRuleCollisionHeight(void)
        {
            return "Rule Collision Height ";
        }
        static Ogre::String AttrRuleCanyonFilter(void)
        {
            return "Rule Canyon Filter ";
        }
        static Ogre::String ActionRegenerate(void)
        {
            return "PlanetFoliageComponent.Regenerate";
        }

    private:
        PlanetTerraComponent* findPlanetTerraComponent(void) const;

        void createRuleVariants(unsigned int index);

        void readRulesFromVariants(void);

        /**
         * @brief Tiles per cube face edge for the current planet radius and tile size.
         */
        int getTilesPerFace(Ogre::Real radius) const;

        /**
         * @brief Planet-local unit direction of the face point (s, t), s and t in [-1, 1].
         */
        static Ogre::Vector3 faceToDirection(int face, Ogre::Real s, Ogre::Real t);

        /**
         * @brief Intersects the ray from the planet centre along dir with the PlanetTerra triangles.
         * @param[out] outLocalPos   planet-local surface point
         * @param[out] outFaceNormal outward normal of the hit triangle
         */
        bool sampleSurface(const Ogre::Vector3& dir, Ogre::Vector3& outLocalPos, Ogre::Vector3& outFaceNormal) const;

        /**
         * @brief Finds the wanted (tile, rule) keys around the camera and destroys the ones out of range.
         */
        void scanTiles(const Ogre::Vector3& cameraLocal, Ogre::Real radius);

        // Destroys the tiles at the cave entrances (surface holes) of the planet, they are generated again without the foliage in the holes
        void destroyTilesNearSurfaceHoles(PlanetTerraComponent* planetTerraComponent, Ogre::Real radius);

        /**
         * @brief Generates one (tile, rule) and sends its creation to the render thread.
         */
        void createTile(uint64_t key, Ogre::Real radius);

        void destroyTile(const std::shared_ptr<TileRender>& tileRender);

        void destroyAllTiles(bool wait);

        void ensureRootNode(void);

        /**
         * @brief 0..1: dot of the rule's layer weights with the PlanetTerra blend weights at the planet-local direction
         *        (PlanetTerraComponent::sampleLayerWeights, the same query the city uses).
         */
        Ogre::Real getLayerFactor(const Ogre::Vector3& dir, const Ogre::Vector4& layerWeights);

        /**
         * @brief True if the canyon filter of a rule allows an instance at dir (PlanetTerraComponent::getCanyonSample).
         */
        static bool passesCanyonFilter(PlanetTerraComponent* planetTerraComponent, const Ogre::Vector3& dir, CanyonFilter canyonFilter);

        static CanyonFilter canyonFilterFromString(const Ogre::String& canyonFilter);

        /**
         * @brief Creates the tile compounds within 'Collision Distance' (one per call at most), destroys the ones out of range.
         */
        void updateCollisions(const Ogre::Vector3& cameraLocal, Ogre::Real tileArc);

        void createTileCollision(TileCollision& tileCollision);

        void destroyTileCollision(TileCollision& tileCollision);

        void destroyAllCollisions(void);

        void destroyRootNode(void);

        // Follows the 'Keep Clear Ids' game objects: tiles around a new or old position are generated again
        void updateKeepClear(PlanetTerraComponent* planetTerraComponent, Ogre::Real radius);

        void destroyTilesNear(const Ogre::Vector3& localPosition, Ogre::Real distance, Ogre::Real radius);

        // Follows the game objects of the 'Exclude Categories': tiles around a new or old bounding box are generated again
        void updateExclude(PlanetTerraComponent* planetTerraComponent, Ogre::Real radius, Ogre::Real dt);

    private:
        struct KeepClearEntry
        {
            unsigned long id = 0;
            // Planet-local position the tiles were generated with
            Ogre::Vector3 localPosition = Ogre::Vector3::ZERO;
            // False while the game object is missing or high above the ground (in flight, in space)
            bool active = false;
        };

        struct ExcludeEntry
        {
            unsigned long id = 0;
            // Planet-local bounding box the tiles were generated with (half extents include the margin)
            Ogre::Vector3 localCentre = Ogre::Vector3::ZERO;
            Ogre::Quaternion localOrientation = Ogre::Quaternion::IDENTITY;
            Ogre::Vector3 halfExtents = Ogre::Vector3::ZERO;
            Ogre::Real boundingRadius = 0.0f;
            // False while the game object is attached to another node (ship parts in flight) or high above the ground
            bool active = false;
        };

        // True if the vertical line through the planet-local surface point hits one of the given bounding boxes near the ground
        static bool isExcluded(const Ogre::Vector3& surfacePos, const std::vector<const ExcludeEntry*>& excludeBoxes);

        Ogre::String name;

        Variant* activated;
        Variant* seed;
        Variant* tileSize;
        Variant* tilesPerFrame;
        Variant* collisionDistance;
        Variant* avoidCity;
        Variant* avoidWater;
        Variant* keepClearIds;
        Variant* keepClearRadius;
        Variant* excludeCategories;
        Variant* excludeMargin;
        Variant* regenerateButton;
        Variant* ruleCount;

        std::vector<Variant*> ruleMeshes;
        std::vector<Variant*> ruleGrassDatablocks;
        std::vector<Variant*> ruleDensities;
        std::vector<Variant*> ruleViewDistances;
        std::vector<Variant*> ruleHeightRanges;
        std::vector<Variant*> ruleMaxSlopes;
        std::vector<Variant*> ruleAlignToNormals;
        std::vector<Variant*> ruleScaleRanges;
        std::vector<Variant*> ruleBladeSizes;
        std::vector<Variant*> ruleCastShadows;
        std::vector<Variant*> ruleLayerWeights;
        std::vector<Variant*> ruleCollisionRadii;
        std::vector<Variant*> ruleCollisionHeights;
        std::vector<Variant*> ruleCanyonFilters;

        // Copy of the rule values for the generation (logic thread)
        std::vector<Rule> rules;

        // Render thread: the node below the planet node, parent of all tiles. Written once inside enqueueAndWait.
        Ogre::SceneNode* rootNode;

        // Logic thread: the (tile, rule) entries that exist, by key
        std::unordered_map<uint64_t, std::shared_ptr<TileRender>> activeTiles;
        // Logic thread: wanted keys not created yet, nearest first
        std::vector<uint64_t> pendingKeys;

        // Logic thread: collision data of the (tile, rule) entries of rules with a collision radius
        std::unordered_map<uint64_t, TileCollision> tileCollisions;
        // Planet transform when the collision bodies were created; they are destroyed as soon as the planet moves
        Ogre::Vector3 collisionPlanetPosition;
        Ogre::Quaternion collisionPlanetOrientation;
        // Diagnostic of the tree collision (counts updateCollisions calls, logs about every 2 s)
        unsigned int collisionDiagCounter = 0u;
        unsigned int collisionMovedCounter = 0u;

        // Occupancy version of the planet's city areas the tiles were generated with: tiles are generated again when a city changes
        unsigned int cityOccupancyVersion;
        // Surface hole (cave entrance) version and count of the planet the tiles were generated with
        unsigned int surfaceHoleVersion = 0u;
        unsigned int surfaceHoleCount = 0u;

        // Logic thread: the game objects around which nothing grows
        std::vector<KeepClearEntry> keepClearEntries;

        // Logic thread: the game objects of the 'Exclude Categories' and their bounding boxes
        std::vector<ExcludeEntry> excludeEntries;
        // Seconds until the game objects of the categories are collected again (new or deleted objects)
        Ogre::Real excludeRefreshTimer = 0.0f;

        Ogre::Vector3 lastScanCameraLocal;
        bool scanRequested;
        unsigned int meshCounter;
    };

} // namespace NOWA

#endif
