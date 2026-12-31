/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef PLANET_TERRA_COMPONENT_H
#define PLANET_TERRA_COMPONENT_H

#include "OgrePlugin.h"

#include "gameobject/GameObjectComponent.h"
#include "gameobject/PlanetTerraComponentBase.h"
#include "main/Events.h"
#include "planetocean/PlanetOcean.h"
#include "planetterra/PlanetTerra.h"

// OIS forward declarations (included via NOWAPrecompiled typically)
#include "OISKeyboard.h"
#include "OISMouse.h"

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <limits>
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace Ogre
{
    class HlmsPbsDatablock;
}

namespace OgreNewt
{
    class Body;
}

namespace NOWA
{
    /**
     * @brief Spherical planet terrain component with sculpting and multi-layer painting.
     *
     * Owns a PlanetTerra object (mesh, blend-weight texture, CPU height/blend data).
     * Automatically placed alongside a DatablockPbsComponent whose material starts
     * as "PlanetTerraDefaultMaterial" (4 terrain detail layers).
     *
     * The blend-weight texture ("<goName>_blendWeight", RGBA8) is wired automatically
     * into PBSM_DETAIL_WEIGHT in connect(). Channel R/G/B/A controls detail0..3 weight.
     *
     * Sculpt brush: moves vertices radially along the sphere surface.
     * Paint brush:  writes RGBA weights into the blend texture.
     * Shift held:   inverts the active brush.
     *
     * Undo: each complete mouse press→release stroke queues
     *   EventDataCommandTransactionBegin
     *   EventDataPlanetTerraModifyEnd(oldData, newData, goId)
     *   EventDataCommandTransactionEnd
     * The EditorManager stores old/new and calls setPlanetData() on undo/redo.
     *
     * Serialization: scalar properties in scene XML; heavy geometry in a binary
     * sidecar "<goName>_PlanetTerra_<id>.ptd" next to the scene file.
     */
    class EXPORTED PlanetTerraComponent : public PlanetTerraComponentBase, public Ogre::Plugin, public OIS::MouseListener, public OIS::KeyListener
    {
    public:
        PlanetTerraComponent();
        virtual ~PlanetTerraComponent();

        virtual void install(const Ogre::NameValuePairList* options) override;

        virtual void initialise() override;

        virtual void shutdown() override;

        virtual void uninstall() override;

        virtual const Ogre::String& getName() const override;

        virtual void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;

        /**
         * @brief Reads scalar properties from scene XML. Heavy geometry is loaded
         *        from the binary sidecar file in postInit().
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @brief Creates the PlanetTerra, loads sidecar data if present, and
         *        applies the default PBS datablock on first placement.
         */
        virtual bool postInit(void) override;

        /**
         * @brief Wires the runtime blend-weight TextureGpu* into PBSM_DETAIL_WEIGHT
         *        on the sibling DatablockPbsComponent. Called after all postInit()
         *        calls have completed so the PBS datablock is already active.
         */
        virtual bool connect(void) override;

        virtual bool disconnect(void) override;

        virtual bool onCloned(void) override;

        virtual void onAddComponent(void) override;

        virtual void onRemoveComponent(void) override;

        virtual void onOtherComponentRemoved(unsigned int index) override;

        virtual void onOtherComponentAdded(unsigned int index) override;

        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        virtual void update(Ogre::Real dt, bool notSimulating) override;

        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @brief Writes scalar properties to scene XML and saves the binary sidecar.
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see GameObjectComponent::isProcedural
         */
        virtual bool isProcedural(void) const override
        {
            return true;
        }

        virtual Ogre::String getClassName(void) const override;

        virtual Ogre::String getParentClassName(void) const override;

        static std::optional<NOWA::GameObjectTypeDescriptor> getStaticTypeDescriptor();

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("PlanetTerraComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "PlanetTerraComponent";
        }

        void setActivated(bool activated);

        bool isActivated(void) const;

        void setRadius(Ogre::Real radius);

        /**
         * @brief Returns a compact binary snapshot of the current height + blend data.
         *        Used internally for undo stroke capture.
         */
        virtual std::vector<unsigned char> getPlanetData(void) const;

        /**
         * @brief Restores height + blend data from a binary snapshot and uploads to GPU.
         *        Called by the EditorManager on undo/redo.
         */
        virtual void setPlanetData(const std::vector<unsigned char>& data);

        virtual Ogre::Real getRadius(void) const override;

        virtual const std::vector<Ogre::Vector2>& getUvCoords(void) const override;

        virtual std::tuple<bool, Ogre::Vector3, Ogre::Vector3, Ogre::Real> checkRayIntersect(const Ogre::Ray& ray, const Ogre::Vector3& position, const Ogre::Quaternion& orientation, const Ogre::Vector3& scale) const override;

        void setSegmentsH(unsigned int segs);
        unsigned int getSegmentsH(void) const;

        void setSegmentsV(unsigned int segs);
        unsigned int getSegmentsV(void) const;

        void setBlendTexSize(unsigned int size);
        unsigned int getBlendTexSize(void) const;

        /** @brief Sets edit mode: "Sculpt" or "Paint". */
        void setEditMode(const Ogre::String& mode);
        Ogre::String getEditMode(void) const;

        /** @brief Sets brush mode: "Pull", "Push", "Smooth", "Flatten" or "Inflate". */
        void setBrushMode(const Ogre::String& mode);
        Ogre::String getBrushMode(void) const;

        /** @brief Sets the active paint layer "0".."3" (maps to R/G/B/A blend channel). */
        void setPaintLayer(const Ogre::String& layer);
        Ogre::String getPaintLayer(void) const;
        int getPaintLayerId(void) const;

        /** @brief Loads the named brush image from the Brushes resource group. */
        void setBrushName(const Ogre::String& name);
        Ogre::String getBrushName(void) const;

        /** @brief Brush radius — world units in Sculpt mode, blend-texture pixels in Paint mode. */
        void setBrushSize(float size);
        float getBrushSize(void) const;

        /** @brief Brush strength per application step (0..1). */
        void setBrushIntensity(float intensity);
        float getBrushIntensity(void) const;

        /** @brief Brush edge falloff exponent. Higher = sharper edge. */
        void setBrushFalloff(float falloff);
        float getBrushFalloff(void) const;

        /**
         * @brief Sets the UV tiling scale for all four detail texture layers (diffuse + NM).
         *        Higher = more tiling = smaller apparent texture size on the sphere.
         *        Formula: scale = sphere_circumference / desired_tile_size_in_metres.
         *        For radius 50 (circumference ~314m): scale 128 = ~2.5m per tile.
         */
        void setBaseUVScale(float scale);
        float getBaseUVScale(void) const;

        void setDetailUVScale(float scale);
        float getDetailUVScale(void) const;

        /**
         * @brief Exports the planet mesh to "<goName>_Planet.mesh" in the scene folder.
         * @return true on success.
         */
        bool bakeMeshToFile(void);

        /** @brief Returns a raw pointer to the owned PlanetTerra object. */
        PlanetTerra* getPlanetTerra(void) const
        {
            return this->planet;
        }

        void setDynamic(bool dynamic);

        Ogre::Real getComputedMaxRadius() const;

        bool findFlatLandingVertex(const Ogre::Vector3& outwardDirWorld, float searchHalfAngleDeg, Ogre::Vector3& outWorldPos, Ogre::Vector3& outWorldNormal) const;

        // Fills outSamples with surface data for every non-seam vertex that passes the
        // slope and height filters.  worldOffset = planet GO world position.
        // Returns false if no PlanetTerra is built yet.
        bool collectSurfaceSamples(float slopeMaxDeg, float heightMinLocal, float heightMaxLocal, std::vector<PlanetTerra::SurfaceSample>& outSamples, Ogre::Vector3& outWorldOffset) const;

        bool collectSurfaceSamplesInCone(const Ogre::Vector3& capDirWorld, float capHalfAngleDeg, float slopeMaxDeg, float heightMinLocal, float heightMaxLocal, std::vector<PlanetTerra::SurfaceSample>& outSamples,
            Ogre::Vector3& outWorldOffset) const;

        // Bilinearly samples the terrain height/normal at an arbitrary world
        // direction from the planet centre, rather than snapping to the
        // nearest existing mesh vertex. Used by foliage placement to jitter
        // instance positions within a mesh cell (for density higher than the
        // underlying mesh's vertex resolution) while keeping them correctly
        // rooted on the true displaced surface. Returns false if no
        // PlanetTerra is built yet. outWorldPos/outWorldNormal are in world
        // space (world offset already applied), unlike the local-space
        // SurfaceSample fields above.
        bool sampleHeightAndNormalAtDirection(const Ogre::Vector3& dirWorld, Ogre::Vector3& outWorldPos, Ogre::Vector3& outWorldNormal) const;

        size_t getVertexCount(void) const;

        // ── Planet LOD (cube-sphere chunk quadtree) ─────────────────────────────
        // Runs only while simulating (update() is called after connect()). In the editor the
        // classic 64x64 PlanetTerra mesh is shown and sculpted as before.

        void setLodEnabled(bool lodEnabled);
        bool getLodEnabled(void) const;

        // Target edge length of one quad at the finest level in metres. The deepest quadtree level
        // is derived from it per planet: depth = log2((pi/2 * R) / (32 * quadSize)).
        void setLodTargetQuadSize(Ogre::Real quadSize);
        Ogre::Real getLodTargetQuadSize(void) const;

        // A chunk is split when the camera is closer than factor * chunk edge length.
        void setLodSplitFactor(Ogre::Real splitFactor);
        Ogre::Real getLodSplitFactor(void) const;

        // Fine detail noise on top of today's mountain shape, in metres. Invisible from orbit.
        void setLodDetailAmplitude(Ogre::Real amplitude);
        Ogre::Real getLodDetailAmplitude(void) const;

        // Largest wavelength of the detail noise in metres. Octaves go down to 2x the quad size.
        void setLodDetailWavelength(Ogre::Real wavelength);
        Ogre::Real getLodDetailWavelength(void) const;

        // Texture tile size in metres for the base and the 4 detail layers on LOD chunks.
        void setLodTextureTileSize(Ogre::Real tileSize);
        Ogre::Real getLodTextureTileSize(void) const;

        // Chunks closer than this (edge length) use the fine 'LOD Texture Tile Size'; farther chunks get
        // power-of-2 larger tiles, so no tiling grid is visible from far away.
        void setLodTextureDetailDistance(Ogre::Real distance);
        Ogre::Real getLodTextureDetailDistance(void) const;

        // Radius around the camera in which exact collision tiles of the LOD surface are built (0 = off).
        // Only while the planet stands still (landed). Then the coarse PhysicsArtifact hull is replaced by
        // a hull that lies safely below the visible surface.
        void setLodCollisionDistance(Ogre::Real distance);
        Ogre::Real getLodCollisionDistance(void) const;

        // Maximum chunk meshes built per frame (logic thread CPU + render thread upload).
        void setLodChunksPerFrame(unsigned int chunksPerFrame);
        unsigned int getLodChunksPerFrame(void) const;

        // Craters (moons): share of the crater cells that hold a crater, 0 = no craters. Only on the LOD surface (while simulating).
        void setCraterDensity(Ogre::Real density);
        Ogre::Real getCraterDensity(void) const;

        // Radius of the biggest craters in metres. Each smaller size level halves the radius.
        void setCraterMaxRadius(Ogre::Real maxRadius);
        Ogre::Real getCraterMaxRadius(void) const;

        // Radius of the smallest craters in metres (chunks also skip craters narrower than ~3 of their quads).
        void setCraterMinRadius(Ogre::Real minRadius);
        Ogre::Real getCraterMinRadius(void) const;

        // Crater depth relative to its radius (big craters automatically a bit shallower).
        void setCraterDepth(Ogre::Real depth);
        Ogre::Real getCraterDepth(void) const;

        // Seed of the crater layout, mixed with the game object id. Change it to get other craters.
        void setCraterSeed(unsigned int seed);
        unsigned int getCraterSeed(void) const;

        // Canyons: share of the planet surface that lies in canyon regions, 0 = no canyons. Only on the LOD surface (while simulating).
        void setCanyonCoverage(Ogre::Real coverage);
        Ogre::Real getCanyonCoverage(void) const;

        // Typical distance between two canyons of the network in metres (wavelength of the canyon noise).
        void setCanyonScale(Ogre::Real scale);
        Ogre::Real getCanyonScale(void) const;

        // Width of a canyon from rim to rim in metres (about, the noise makes it vary).
        void setCanyonWidth(Ogre::Real width);
        Ogre::Real getCanyonWidth(void) const;

        // Depth of the canyon floor below the surrounding terrain in metres.
        void setCanyonDepth(Ogre::Real depth);
        Ogre::Real getCanyonDepth(void) const;

        // Number of steps (benches) in the canyon walls, 0 = smooth walls.
        void setCanyonTerraceSteps(unsigned int steps);
        unsigned int getCanyonTerraceSteps(void) const;

        // Share of every step that is flat (0 = smooth slope, 0.9 = wide flat benches with steep risers).
        void setCanyonTerraceSharpness(Ogre::Real sharpness);
        Ogre::Real getCanyonTerraceSharpness(void) const;

        // Height of the terrain terraces (mesas, table mountains) in the canyon regions in metres, 0 = no terraces.
        void setMesaStepHeight(Ogre::Real stepHeight);
        Ogre::Real getMesaStepHeight(void) const;

        // Seed of the canyon layout, mixed with the game object id. Change it to get other canyons.
        void setCanyonSeed(unsigned int seed);
        unsigned int getCanyonSeed(void) const;

        // Canyon share at a planet-local direction: 0 = outside of any canyon, 1 = canyon floor (walls in between).
        // For foliage and rock placement rules. Logic thread only, 0 while the LOD is not active.
        Ogre::Real getCanyonMask(const Ogre::Vector3& dirLocal) const;

        // Canyon details at a planet-local direction for placement rules (PlanetFoliageComponent): outRegion 0..1 (inside a canyon region),
        // outWall 0 = rim .. 1 = canyon floor (before the terraces), outRimDistance = distance to the canyon centre line / half width (1 = rim, > 1 = outside).
        // Logic thread only. False while the LOD is not active or the planet has no canyons.
        bool getCanyonSample(const Ogre::Vector3& dirLocal, Ogre::Real& outRegion, Ogre::Real& outWall, Ogre::Real& outRimDistance) const;

        // Surface holes (cave entrances): a rectangle in the tangent plane at centreDirLocal (axisULocal along the tunnel, halfU / halfV in metres).
        // LOD chunks and collision tiles leave out every quad whose centre lies inside. Below the circle footprintRadius around the hole the
        // base collision hull (which lies a bit below the surface everywhere) is lowered by depth metres, so it never blocks the cave.
        // The chunk skirts (border strips hanging below every LOD chunk) are left out within skirtMargin metres around the rectangle, so they
        // never hang into the shallow start of a tunnel behind the entrance.
        // keepBorderQuads: only quads whose four corners all lie inside holes of this kind are left out, so the terrain still covers every
        // spot outside the rectangle (for replacement meshes that cover exactly the rectangle, e.g. dug voxel columns).
        // Takes effect immediately while the LOD runs (chunks and tiles are rebuilt), else when it starts. Logic thread only.
        void setSurfaceHole(unsigned long id, const Ogre::Vector3& centreDirLocal, const Ogre::Vector3& axisULocal, Ogre::Real halfU, Ogre::Real halfV, Ogre::Real footprintRadius, Ogre::Real depth, Ogre::Real skirtMargin = 12.0f,
            bool keepBorderQuads = false);
        void removeSurfaceHole(unsigned long id);
        // True if the planet-local direction lies inside a surface hole (foliage, placement)
        bool isInSurfaceHole(const Ogre::Vector3& dirLocal) const;
        // True if a surface hole lies within the given distance (metres on the surface) of the planet-local direction
        bool isNearSurfaceHole(const Ogre::Vector3& dirLocal, Ogre::Real distance) const;
        // Counts up with every added, changed or removed hole (foliage regenerates the tiles around a new hole)
        unsigned int getSurfaceHoleVersion(void) const;
        unsigned int getSurfaceHoleCount(void) const;

        // Static triangle collision in planet-local metres (e.g. a cave mesh). Created together with the LOD collision (planet standing still,
        // camera within 'LOD Collision Distance' + boundingRadius of centreLocal) and destroyed with it, exactly like the collision tiles
        // (same category, material group and PhysicsArtifact user data). Logic thread only.
        // immediate: while the LOD collision exists, the body is built right now (the old one of this id goes after), e.g. for dug ground
        // that replaces the terrain in the same frame, so nothing standing on it drops through.
        void setUndergroundCollision(unsigned long id, const std::vector<float>& vertices, const std::vector<int>& indices, const Ogre::Vector3& centreLocal, Ogre::Real boundingRadius, bool immediate = false);
        void removeUndergroundCollision(unsigned long id);

        // Hollow spaces in the ground (caves) as signed distance functions in planet-local metres: negative inside the hollow space.
        // Ground that is built from the height function (PlanetDigComponent) keeps them hollow. Only asked within boundingRadius of centreLocal.
        // The function must stay valid until removeUndergroundCarver (capture copies, not pointers). Logic thread only.
        using UndergroundCarver = std::function<Ogre::Real(const Ogre::Vector3&)>;
        void setUndergroundCarver(unsigned long id, const UndergroundCarver& carver, const Ogre::Vector3& centreLocal, Ogre::Real boundingRadius);
        void removeUndergroundCarver(unsigned long id);
        // Smallest signed distance of all carvers at the planet-local position (negative inside a cave), outside of every carver std::numeric_limits<Ogre::Real>::max()
        Ogre::Real getUndergroundCarveDistance(const Ogre::Vector3& localPos) const;

        // How deep the camera is inside a cave: 0 outside, up to 1 = dark. Set by the PlanetCaveComponent every frame, read by the
        // UniversumComponent, which takes the sun and the ambient light away by this amount. Logic thread only.
        void setCaveShelter(Ogre::Real caveShelter)
        {
            this->caveShelter = caveShelter;
        }

        Ogre::Real getCaveShelter(void) const
        {
            return this->caveShelter;
        }

        // True while the chunk LOD is running and its height function is ready (only while simulating).
        bool isLodActive(void) const;

        // Samples the LOD surface (today's shape + detail octaves) along a planet-local direction.
        // Same surface that the chunks render, so foliage stands exactly on the visible ground.
        // Logic thread only. Returns false if the LOD is not active.
        bool sampleSurfaceLocal(const Ogre::Vector3& dirLocal, Ogre::Vector3& outLocalPos, Ogre::Vector3& outLocalNormal) const;

        // Surface height above the base radius along a planet-local direction (LOD surface). Logic thread only.
        Ogre::Real getLodSurfaceHeight(const Ogre::Vector3& dirLocal) const;

        // Texture coordinates of the finest LOD chunks along a planet-local direction: outUv0 = blend weight map (cube face atlas, or
        // equirectangular without atlas), outUv1 = tiles of 'LOD Texture Tile Size' on the cube face (base + detail maps).
        // outTileSize = metres per UV1 tile. Meshes that replace the terrain (dug ground) look like it with the planet datablock.
        // Logic thread only. Returns false if the LOD is not active.
        bool getLodTerrainUv(const Ogre::Vector3& dirLocal, Ogre::Vector2& outUv0, Ogre::Vector2& outUv1, Ogre::Real& outTileSize) const;

        // Surface of the 64x64 PlanetTerra mesh along a planet-local direction: the ground the editor shows and game objects were placed on.
        // Also while the chunk LOD runs (then the LOD surface is rendered, which can differ by many metres, see getLodSurfaceHeight).
        // outLocalPos is planet-local (planet centre = origin). Logic thread only. Returns false if no PlanetTerra is built yet.
        bool sampleEditorSurfaceLocal(const Ogre::Vector3& dirLocal, Ogre::Vector3& outLocalPos) const;

        // ── Shared surface queries (ProceduralCityComponent, PlanetFoliageComponent) ────────────
        // City and foliage ask the planet through the same functions, so they never disagree about where something may stand.
        // All directions are planet-local (planet centre = origin, no rotation, no scale).

        /**
         * @brief Everything a placement rule needs at one point of the planet, see sampleSurfaceInfo.
         */
        struct SurfaceInfo
        {
            Ogre::Vector3 localPos = Ogre::Vector3::ZERO;      ///< Surface point, planet-local
            Ogre::Vector3 localNormal = Ogre::Vector3::UNIT_Y; ///< Surface normal, planet-local
            Ogre::Real height = 0.0f;                          ///< Height above the base radius in metres
            Ogre::Real slopeDegrees = 0.0f;                    ///< Angle between the surface normal and the radial direction
            Ogre::Vector4 layerWeights = Ogre::Vector4::ZERO;  ///< Painted layers 0..1: x = detail 0 (R), y = detail 1 (G), z = detail 2 (B), w = detail 3 (A)
            bool underWater = false;                           ///< The surface lies below the sea radius of a PlanetOceanComponent on this game object or in a water area (river)
            bool cityOccupied = false;                         ///< Inside an area registered with setCityOccupiedAreas (city streets and lots)
        };

        /**
         * @brief One occupied rectangle on the planet. It lies in the tangent plane at centreDir.
         */
        struct OccupiedArea
        {
            Ogre::Vector3 centreDir = Ogre::Vector3::UNIT_Y; ///< Planet-local unit direction of the rectangle centre
            Ogre::Vector3 axisU = Ogre::Vector3::UNIT_X;     ///< Planet-local unit tangent along the first half extent
            Ogre::Real halfU = 0.0f;                         ///< Half extent along axisU in metres (measured on the base sphere)
            Ogre::Real halfV = 0.0f;                         ///< Half extent along centreDir x axisU in metres
            bool flatten = false;                            ///< Levels the LOD terrain inside the rectangle to the editor mesh (no detail noise, no craters)
            Ogre::Real flattenFalloff = 0.0f;                ///< Metres outside the rectangle over which the levelled ground blends back into the natural terrain
            bool carve = false;                              ///< Lowers the LOD terrain inside the rectangle to carveRadius (never raises it), e.g. a river bed
            Ogre::Real carveRadius = 0.0f;                   ///< Planet-local distance from the planet centre the ground is carved down to
            Ogre::Real carveFalloff = 0.0f;                  ///< Metres outside the rectangle over which the carved ground rises back to the terrain
            bool water = false;                              ///< The rectangle is water (a river): sampleSurfaceInfo reports underWater, isUnderWater returns true
        };

        /**
         * @brief Samples all placement data at a planet-local direction: surface point and normal (LOD surface while the LOD runs,
         *        else the editor surface), height, slope, painted layer weights, water and city occupancy.
         * @param cityGround true: the surface point is always taken from the editor mesh, also while the LOD runs. That is the ground the
         *        LOD levels every flatten area to (see OccupiedArea::flatten), so a city that samples it lies on the levelled terrain
         *        no matter whether its areas are registered yet.
         * @return false if no surface is available yet.
         */
        bool sampleSurfaceInfo(const Ogre::Vector3& dirLocal, SurfaceInfo& outInfo, bool cityGround = false) const;

        /**
         * @brief Exact point of the rendered editor mesh (the triangles of the lat/lon grid) along a planet-local direction, with the triangle normal.
         *        Unlike the bilinear height sample this lies exactly on the visible surface, so meshes laid onto it (city streets) are not covered by it.
         * @return false if the planet has no mesh yet.
         */
        bool sampleMeshSurfaceLocal(const Ogre::Vector3& dirLocal, Ogre::Vector3& outLocalPos, Ogre::Vector3& outLocalNormal) const;

        /**
         * @brief Painted layer weights (0..1) at a planet-local direction, bilinear from the blend map.
         *        Without a painted blend map every layer is 1.
         */
        Ogre::Vector4 sampleLayerWeights(const Ogre::Vector3& dirLocal) const;

        /**
         * @brief True if the planet has a painted blend map (sampleLayerWeights returns real weights).
         */
        bool hasLayerWeights(void) const;

        /**
         * @brief Planet-local sea radius of an activated PlanetOceanComponent on this game object, 0 if there is no ocean.
         */
        Ogre::Real getSeaRadius(void) const;

        /**
         * @brief True if the surface at the planet-local direction lies below the sea radius or inside a water area (river, see OccupiedArea::water).
         */
        bool isUnderWater(const Ogre::Vector3& dirLocal) const;

        /**
         * @brief Slope in degrees at the planet-local direction (0 = flat, 90 = vertical wall).
         */
        Ogre::Real sampleSlopeDegrees(const Ogre::Vector3& dirLocal) const;

        /**
         * @brief Registers the occupied areas (streets, lots) of one owner, e.g. a ProceduralCityComponent. Replaces the earlier areas of
         *        this owner. Thread safe: the areas are published as one immutable snapshot. When the flatten areas changed, all LOD
         *        chunks and collision tiles are rebuilt with the levelled terrain.
         */
        void setCityOccupiedAreas(unsigned long ownerId, const std::vector<OccupiedArea>& areas);

        /**
         * @brief Removes all occupied areas of one owner.
         */
        void clearCityOccupiedAreas(unsigned long ownerId);

        /**
         * @brief True if the planet-local direction lies inside an occupied area of any owner.
         */
        bool isCityOccupied(const Ogre::Vector3& dirLocal) const;

        /**
         * @brief Counts up every time the occupied areas change. Foliage compares it to rebuild its tiles.
         */
        unsigned int getCityOccupancyVersion(void) const;

    protected:
        /** @brief Left-click begins a brush stroke; captures pre-stroke snapshot for undo. */
        virtual bool mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

        /** @brief Left-release finalises the stroke and queues the undo event. */
        virtual bool mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

        /** @brief Continues the active brush stroke while the mouse moves. */
        virtual bool mouseMoved(const OIS::MouseEvent& evt) override;

        /** @brief Tracks Shift for brush inversion. */
        virtual bool keyPressed(const OIS::KeyEvent& evt) override;

        virtual bool keyReleased(const OIS::KeyEvent& evt) override;

        /**
         * @brief Handles action buttons defined by Variant::AttrActionExec().
         *        Currently handles ActionBakeMesh().
         */
        virtual bool executeAction(const Ogre::String& actionId, NOWA::Variant* attribute) override;

    public:
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        static Ogre::String getStaticInfoText()
        {
            return "Spherical planet terrain with brush-based sculpting and multi-layer painting. "
                   "Blend-weight texture '<goName>_blendWeight' (RGBA8, 4 terrain layers) "
                   "must be referenced in the assigned PBS datablock.";
        }

        static bool canStaticAddComponent(GameObject* gameObject);

    public:
        // ── Attribute name constants ────────────────────────────────────────────
        static Ogre::String AttrActivated()
        {
            return "Activated";
        }
        static Ogre::String AttrRadius()
        {
            return "Radius";
        }
        static Ogre::String AttrSegmentsH()
        {
            return "SegmentsH";
        }
        static Ogre::String AttrSegmentsV()
        {
            return "SegmentsV";
        }
        static Ogre::String AttrBlendTexSize()
        {
            return "Blend TexSize";
        }
        static Ogre::String AttrDatablock()
        {
            return "Datablock";
        }
        static Ogre::String AttrEditMode()
        {
            return "EditMode";
        }
        static Ogre::String AttrBrushMode()
        {
            return "Brush Mode";
        }
        static Ogre::String AttrPaintLayer()
        {
            return "Paint Layer";
        }
        static Ogre::String AttrBrushName()
        {
            return "Brush Name";
        }
        static Ogre::String AttrBrushSize()
        {
            return "Brush Size";
        }
        static Ogre::String AttrBrushIntensity()
        {
            return "Brush Intensity";
        }
        static Ogre::String AttrBrushFalloff()
        {
            return "Brush Falloff";
        }
        static Ogre::String AttrBaseUVScale()
        {
            return "Base UV Scale";
        }

        static Ogre::String AttrDetailUVScale()
        {
            return "Detail UV Scale";
        }

        static Ogre::String AttrDetail0NMTextureName()
        {
            return "Detail0 NM Texture";
        }
        static Ogre::String AttrDetail1NMTextureName()
        {
            return "Detail1 NM Texture";
        }
        static Ogre::String AttrDetail2NMTextureName()
        {
            return "Detail2 NM Texture";
        }
        static Ogre::String AttrDetail3NMTextureName()
        {
            return "Detail3 NM Texture";
        }

        static Ogre::String AttrBakeMesh()
        {
            return "Bake Mesh";
        }

        static Ogre::String AttrLodEnabled()
        {
            return "LOD Enabled";
        }
        static Ogre::String AttrLodTargetQuadSize()
        {
            return "LOD Target Quad Size";
        }
        static Ogre::String AttrLodSplitFactor()
        {
            return "LOD Split Factor";
        }
        static Ogre::String AttrLodDetailAmplitude()
        {
            return "LOD Detail Amplitude";
        }
        static Ogre::String AttrLodDetailWavelength()
        {
            return "LOD Detail Wavelength";
        }
        static Ogre::String AttrLodTextureTileSize()
        {
            return "LOD Texture Tile Size";
        }
        static Ogre::String AttrLodChunksPerFrame()
        {
            return "LOD Chunks Per Frame";
        }
        static Ogre::String AttrLodTextureDetailDistance()
        {
            return "LOD Texture Detail Distance";
        }
        static Ogre::String AttrLodCollisionDistance()
        {
            return "LOD Collision Distance";
        }
        static Ogre::String AttrCraterDensity()
        {
            return "Crater Density";
        }
        static Ogre::String AttrCraterMaxRadius()
        {
            return "Crater Max Radius";
        }
        static Ogre::String AttrCraterMinRadius()
        {
            return "Crater Min Radius";
        }
        static Ogre::String AttrCraterDepth()
        {
            return "Crater Depth";
        }
        static Ogre::String AttrCraterSeed()
        {
            return "Crater Seed";
        }
        static Ogre::String AttrCanyonCoverage()
        {
            return "Canyon Coverage";
        }
        static Ogre::String AttrCanyonScale()
        {
            return "Canyon Scale";
        }
        static Ogre::String AttrCanyonWidth()
        {
            return "Canyon Width";
        }
        static Ogre::String AttrCanyonDepth()
        {
            return "Canyon Depth";
        }
        static Ogre::String AttrCanyonTerraceSteps()
        {
            return "Canyon Terrace Steps";
        }
        static Ogre::String AttrCanyonTerraceSharpness()
        {
            return "Canyon Terrace Sharpness";
        }
        static Ogre::String AttrMesaStepHeight()
        {
            return "Mesa Step Height";
        }
        static Ogre::String AttrCanyonSeed()
        {
            return "Canyon Seed";
        }

        static Ogre::String ActionBakeMesh()
        {
            return "PlanetTerraComponent.BakeMesh";
        }

        // Name of the default PBS material loaded from PlanetTerraDefaultMaterial.material.json.
        // Applied automatically on first placement via applyDefaultDatablockIfNeeded().
        static Ogre::String DefaultMaterialName()
        {
            return "PlanetTerraDefaultMaterial";
        }

    private:
        // Planet lifecycle
        void createPlanet(void);
        void destroyPlanet(void);

        void deletePlanetDataFile(void);

        // Wires the runtime blend TextureGpu* into PBSM_DETAIL_WEIGHT on the
        // HlmsPbsDatablock that is currently active on the planet Item's SubItem.
        // Must run on render thread — called from connect() and after any rebuild.
        void wireBlendTextureToPbsDatablock(void);

        // Direct render-thread variant — called from inside the createPlanet render command
        // to avoid a nested enqueueAndWait deadlock.
        void wireBlendTextureToPbsDatablockInternal(void);

        // Input listener registration (render thread required)
        void addInputListener(void);
        void removeInputListener(void);

        // Per-stroke brush application
        void doApplySculptBrush(const Ogre::Vector3& worldHitPos, const Ogre::Vector3& worldHitNorm);
        void doApplyPaintBrush(const Ogre::Vector2& hitUV);

        // Activates/deactivates OIS listeners based on activated + isEditorMeshModifyMode + isSelected.
        void updateModificationState(void);

        // Serialization helpers
        Ogre::String getPlanetDataFilePath(void) const;
        void savePlanetDataToFile(void);
        bool loadPlanetDataFromFile(void);

        // Queues TransactionBegin + EventDataPlanetTerraModifyEnd(old, new) + TransactionEnd.
        // The EditorManager is the sole listener; it stores old/new and calls
        // setPlanetData() directly when undo/redo is invoked. No re-subscription needed.
        void fireUndoEvent(const std::vector<unsigned char>& oldData);

        // Brush image loading
        void loadBrushImage(const Ogre::String& brushName);

        // Returns the BrushMode enum matching the current brushMode list selection.
        PlanetTerra::BrushMode getBrushModeEnum(void) const;

        bool isEditFocusOwner(void) const;

        // Event handlers
        void handleMeshModifyMode(NOWA::EventDataPtr eventData);
        void handleGameObjectSelected(NOWA::EventDataPtr eventData);
        void handleComponentManuallyDeleted(NOWA::EventDataPtr eventData);
        // Fired by GameObjectFactory after each component postInit completes.
        // Used to wire the blend texture after DatablockPbsComponent is fully ready.
        void handleNewComponent(NOWA::EventDataPtr eventData);

    private:
        // ── Planet LOD internals ───────────────────────────────────────────────
        // GPU side of one chunk. Created and destroyed on the render thread only; the logic
        // thread only reads 'ready' (atomic) and passes the shared_ptr around in render commands.
        struct LodChunkGpu
        {
            Ogre::Item* item = nullptr;
            Ogre::MeshPtr mesh;
            bool attached = false;          // render thread only
            std::atomic<bool> ready{false}; // set by the render thread after creation
        };
        using LodChunkGpuPtr = std::shared_ptr<LodChunkGpu>;

        // Logic side of one quadtree node that has (or gets) a mesh.
        struct LodChunk
        {
            LodChunkGpuPtr current;           // built mesh (may be attached)
            LodChunkGpuPtr pending;           // mesh in flight (first build or rebuild)
            unsigned int builtVersion = 0u;   // height version of 'current'
            unsigned int pendingVersion = 0u; // height version of 'pending'
            bool rendered = false;            // logic: 'current' is requested to be attached
        };

        // Collected per frame, executed in one render command.
        struct LodRenderBatch
        {
            std::vector<LodChunkGpuPtr> attach;
            std::vector<LodChunkGpuPtr> detach;
            std::vector<LodChunkGpuPtr> destroy;
            std::vector<std::pair<LodChunkGpuPtr, LodChunkGpuPtr>> swaps; // old, new
            int coarseVisible = -1;                                       // -1 unchanged, 0 hide, 1 show
            bool syncProperties = false;

            bool isEmpty(void) const
            {
                return attach.empty() && detach.empty() && destroy.empty() && swaps.empty() && -1 == coarseVisible && false == syncProperties;
            }
        };

        static uint64_t lodMakeKey(int face, int level, int x, int y);
        static void lodSplitKey(uint64_t key, int& face, int& level, int& x, int& y);
        static Ogre::Vector3 lodFaceToDirection(int face, Ogre::Real s, Ogre::Real t);

        void lodStart(void);
        void lodStop(void);
        void lodUpdate(Ogre::Real dt);
        void lodRefreshHeightSource(void);
        void lodInvalidateAll(void);
        void lodBuildPermutation(unsigned int seed);
        int lodComputeMaxDepth(void) const;

        Ogre::Real lodCoarseHeight(const Ogre::Vector3& dir) const;
        Ogre::Real lodDetailHeight(const Ogre::Vector3& dir) const;
        // Height of the copied editor mesh triangles (lodMeshVertices) along dir, above lodRadius. false if the copy is missing or no triangle is hit.
        bool lodMeshHeight(const Ogre::Vector3& dir, Ogre::Real& outHeight) const;
        Ogre::Real lodNoise3D(Ogre::Real x, Ogre::Real y, Ogre::Real z) const;
        // Edge length of a quad at the finest LOD level in metres
        Ogre::Real lodFinestQuadMetres(void) const;
        // How far detail noise, craters and canyons can move the surface away from the coarse shape (bounds, skirts, base hull)
        Ogre::Real lodFineMargin(void) const;

        // Craters: one crater at most per cell of a cube face grid, one grid per size level (radius halves per level).
        // Everything of a crater comes from the hash of its cell, so chunks, collision tiles and samples agree.
        struct CraterLevel
        {
            int cells = 1;                // cells per face edge
            Ogre::Real cellSize = 2.0f;   // in face parameters (face = -1..1)
            Ogre::Real maxRadius = 0.0f;  // metres
            Ogre::Real sizeFactor = 1.0f; // 1 = biggest level, 0 = smallest
        };
        struct CraterInstance
        {
            Ogre::Vector3 center = Ogre::Vector3::ZERO; // planet-local, on the base sphere
            Ogre::Real radius = 1.0f;
            Ogre::Real influenceSq = 0.0f;
            Ogre::Real depth = 0.0f;
            Ogre::Real floorHeight = -0.5f;
            Ogre::Real peakHeight = 0.0f;
        };
        void lodCraterRefreshParams(void);
        bool lodCraterMakeInstance(int face, int levelIndex, int x, int y, Ogre::Real minRadius, CraterInstance& out, Ogre::Real& outS, Ogre::Real& outT) const;
        Ogre::Real lodCraterHeight(const Ogre::Vector3& dir, Ogre::Real minRadius) const;
        void lodCraterGather(const Ogre::Vector3* borderDirs, size_t borderCount, Ogre::Real minRadius, std::vector<CraterInstance>& outCraters) const;
        Ogre::Real lodCraterHeightFromList(const Ogre::Vector3& dir, const std::vector<CraterInstance>& craters) const;
        static Ogre::Real lodCraterProfile(Ogre::Real x, Ogre::Real floorHeight, Ogre::Real peakHeight);
        static Ogre::Real lodCraterContribution(const Ogre::Vector3& point, const CraterInstance& crater);
        static Ogre::Real lodCraterMinRadius(Ogre::Real quadMetres);

        // Canyons: a network of branching canyons (zero lines of domain warped noise) inside canyon regions (low frequency noise),
        // stepped walls and optional mesa terraces. Pure function of the direction, so chunks, collision tiles and samples agree.
        void lodCanyonRefreshParams(void);
        struct CanyonSample
        {
            Ogre::Real region = 0.0f;  // 0 = outside of the canyon regions, 1 = inside
            Ogre::Real carve = 0.0f;   // 0 = rim and outside, 1 = canyon floor (terraced)
            Ogre::Real wall = 0.0f;    // like carve, but before the terraces (0 = rim, 1 = floor)
            Ogre::Real rimX = 1000.0f; // distance to the centre line / half width (>= 1 = outside of the canyon)
        };
        void lodCanyonField(const Ogre::Vector3& dir, CanyonSample& out) const;
        // Paints rock on the risers, dirt and sand on the benches and sand on the canyon floor into the blend atlas (lodBuildBlendAtlas)
        void lodCanyonPaintAtlas(int faceSize, int atlasWidth);
        // Coarse height -> height with mesa terraces and canyons
        Ogre::Real lodCanyonApply(const Ogre::Vector3& dir, Ogre::Real coarseHeight) const;
        // Rounds value to steps of stepSize, the share 'sharpness' of every step stays flat, the rest rises smoothly
        static Ogre::Real lodTerrace(Ogre::Real value, Ogre::Real stepSize, Ogre::Real sharpness);

        // Blend weight map as 6 cube faces (3 x 2 atlas, 1 texel border per face) while the LOD runs:
        // the equirectangular map is only resampled, so the poles show no pinch/swirl and no u-seam on the chunks.
        // Built on the logic thread in lodStart, uploaded/bound on the render thread.
        bool lodBuildBlendAtlas(void);
        Ogre::Vector2 lodAtlasUv(int face, Ogre::Real s, Ogre::Real t) const;
        void lodCreateAtlasTextureInternal(void);
        void lodDestroyAtlasTextureInternal(void);
        void lodBindBlendTextureInternal(bool useAtlas);

        void lodSelectNode(int face, int level, int x, int y, const Ogre::Vector3& cameraLocal, std::vector<std::pair<Ogre::Real, uint64_t>>& outLeaves, std::unordered_set<uint64_t>& outSplit) const;
        bool lodCover(uint64_t key, std::vector<uint64_t>& outRender) const;
        bool lodIsReady(uint64_t key) const;
        void lodRequestBuild(uint64_t key);
        void lodBuildChunkData(uint64_t key, float*& outVertices, size_t& outVertexCount, Ogre::uint16*& outIndices, size_t& outIndexCount, Ogre::Aabb& outAabb) const;
        void lodApplyTextureSetupInternal(Ogre::HlmsPbsDatablock* pbsDb);
        void lodSyncItemPropertiesInternal(Ogre::Item* sourceItem, Ogre::Item* chunkItem);
        void lodDestroyAllInternal(void);

        // Collision (logic thread, Newton bodies like PlanetFoliageComponent tile collisions)
        void lodUpdateCollision(const Ogre::Vector3& cameraLocal);
        void lodDestroyCollision(bool reactivateArtifact);

        // Surface holes + underground collision (see setSurfaceHole, setUndergroundCollision)
        struct SurfaceHole
        {
            Ogre::Vector3 centreDir = Ogre::Vector3::UNIT_Y;
            Ogre::Vector3 axisU = Ogre::Vector3::UNIT_X;
            Ogre::Vector3 axisV = Ogre::Vector3::UNIT_Z;
            Ogre::Real halfU = 1.0f;
            Ogre::Real halfV = 1.0f;
            Ogre::Real footprintRadius = 0.0f;
            Ogre::Real depth = 0.0f;
            Ogre::Real skirtMargin = 0.0f;
            bool keepBorderQuads = false;
        };
        struct UndergroundCollision
        {
            std::vector<float> vertices;
            std::vector<int> indices;
            Ogre::Vector3 centre = Ogre::Vector3::ZERO;
            Ogre::Real radius = 0.0f;
            OgreNewt::Body* body = nullptr;
        };
        // Holes that can touch the cap around centreDir with the given angle (radians)
        void lodGatherHoles(const Ogre::Vector3& centreDir, Ogre::Real angle, std::vector<const SurfaceHole*>& outHoles) const;
        // margin > 0: the rectangle grown by margin metres on all sides (skirt test)
        bool lodPointInHoles(const std::vector<const SurfaceHole*>& holes, const Ogre::Vector3& dir, Ogre::Real margin = 0.0f) const;
        // True if a quad (four corner directions) is left out: its centre lies in a normal hole, or all four corners lie in keepBorderQuads holes
        bool lodQuadInHoles(const std::vector<const SurfaceHole*>& holes, const Ogre::Vector3& d0, const Ogre::Vector3& d1, const Ogre::Vector3& d2, const Ogre::Vector3& d3) const;
        // Angle (radians) from the hole centre to the farthest corner, skirt margin included
        Ogre::Real lodHoleReachAngle(const SurfaceHole& hole, Ogre::Real radius) const;
        void lodUpdateUndergroundBodies(const Ogre::Vector3& cameraLocal, Ogre::Real distance);
        // Only the chunks and collision tiles a hole touches are rebuilt (no full height invalidation, which would also re-bake the shore)
        void lodInvalidateHoleArea(const SurfaceHole& hole);
        void lodDestroyBodies(std::vector<OgreNewt::Body*>& bodies);
        OgreNewt::Body* lodCreateStaticBody(const std::vector<float>& vertices, const std::vector<int>& indices, bool optimize);
        OgreNewt::Body* lodCreateBaseBody(void);
        OgreNewt::Body* lodCreateTileBody(uint64_t key);
        static uint64_t lodDirectionToKey(const Ogre::Vector3& dir, int level);
        bool lodRayIntersectLocal(const Ogre::Vector3& origin, const Ogre::Vector3& direction, Ogre::Real& outT) const;

        // Shore map for a PlanetOceanComponent on the same game object (logic thread): terrain height above the sea level
        // around the coast, baked tile by tile (nearest first) and handed to the PlanetOcean (render thread) for surf and foam.
        struct ShoreTileCandidate
        {
            int face = 0;
            int x = 0;
            int y = 0;
            Ogre::Vector3 center = Ogre::Vector3::UNIT_Y;
        };
        void shoreUpdate(const Ogre::Vector3& cameraLocal, Ogre::Real dt);
        void shoreReset(bool clearOcean);
        void shoreClassifyTiles(double budgetMs, const std::chrono::steady_clock::time_point& start);
        PlanetOcean::ShoreTilePtr shoreBakeTile(const ShoreTileCandidate& candidate) const;

    private:
        Ogre::String name;
        PlanetTerra* planet = nullptr;
        Ogre::RaySceneQuery* rayQuery = nullptr;
        bool postInitDone = false;
        bool planetLoadedFromFile = false;
        bool isEditorMeshModifyMode = false;
        bool isSelected = false;
        bool isPressing = false;
        bool isShiftPressed = false;
        bool brushStrokeActive = false;

        // Brush image data
        std::vector<float> brushData;
        int brushImageW = 0;
        int brushImageH = 0;

        // Pre-stroke snapshot for undo (captured on mousePressed)
        std::vector<unsigned char> brushStrokePreEditData;

        // Data loaded from sidecar file; applied in createPlanet() then cleared
        std::vector<float> loadedHeightData;
        std::vector<uint8_t> loadedBlendData;

        bool hasModifiedData;
        Ogre::String editFocusOwner;

        // Attributes
        Variant* activated = nullptr;
        Variant* radius = nullptr;
        Variant* segmentsH = nullptr;
        Variant* segmentsV = nullptr;
        Variant* blendTexSize = nullptr;
        Variant* datablock = nullptr;
        Variant* editMode = nullptr;
        Variant* brushMode = nullptr;
        Variant* paintLayer = nullptr;
        Variant* brushName = nullptr;
        Variant* brushSize = nullptr;
        Variant* brushIntensity = nullptr;
        Variant* brushFalloff = nullptr;
        Variant* bakeMesh = nullptr;
        Variant* baseUVScale = nullptr;
        Variant* detailUVScale = nullptr;
        Variant* detail0NMTextureName = nullptr;
        Variant* detail1NMTextureName = nullptr;
        Variant* detail2NMTextureName = nullptr;
        Variant* detail3NMTextureName = nullptr;
        Variant* lodEnabled = nullptr;
        Variant* lodTargetQuadSize = nullptr;
        Variant* lodSplitFactor = nullptr;
        Variant* lodDetailAmplitude = nullptr;
        Variant* lodDetailWavelength = nullptr;
        Variant* lodTextureTileSize = nullptr;
        Variant* lodChunksPerFrame = nullptr;
        Variant* lodTextureDetailDistance = nullptr;
        Variant* lodCollisionDistance = nullptr;
        Variant* craterDensity = nullptr;
        Variant* craterMaxRadius = nullptr;
        Variant* craterMinRadius = nullptr;
        Variant* craterDepth = nullptr;
        Variant* craterSeed = nullptr;
        Variant* canyonCoverage = nullptr;
        Variant* canyonScale = nullptr;
        Variant* canyonWidth = nullptr;
        Variant* canyonDepth = nullptr;
        Variant* canyonTerraceSteps = nullptr;
        Variant* canyonTerraceSharpness = nullptr;
        Variant* mesaStepHeight = nullptr;
        Variant* canyonSeed = nullptr;

        // Crater parameters cached for the height function (logic thread, refreshed with the LOD height source)
        std::vector<CraterLevel> craterLevels;
        Ogre::Real craterDensityValue = 0.0f;
        Ogre::Real craterDepthValue = 0.35f;
        Ogre::Real craterMaxInfluence = 0.0f;
        Ogre::Real craterMaxExtent = 0.0f;
        uint32_t craterSeedValue = 0u;

        // Canyon parameters cached for the height function (logic thread, refreshed with the LOD height source)
        bool canyonActive = false;
        Ogre::Real canyonRegionThreshold = 1.0f;
        Ogre::Real canyonInvScale = 0.0f;
        Ogre::Real canyonHalfWidthNoise = 0.0f;
        Ogre::Real canyonDepthValue = 0.0f;
        int canyonStepsValue = 0;
        Ogre::Real canyonSharpnessValue = 0.6f;
        Ogre::Real mesaStepValue = 0.0f;
        Ogre::Vector3 canyonSeedOffset = Ogre::Vector3::ZERO;

        // Cube face blend atlas (see lodBuildBlendAtlas)
        int lodAtlasFaceSize = 0; // logic thread: > 0 = chunk UV0 points into the atlas
        int lodAtlasWidth = 0;
        int lodAtlasHeight = 0;
        std::vector<uint8_t> lodAtlasData;       // RGBA8, handed to the render thread in lodStart
        Ogre::TextureGpu* lodAtlasTex = nullptr; // render thread
        bool lodAtlasBound = false;              // render thread: atlas is the detail weight map right now

        // LOD state (logic thread unless noted)
        bool lodRunning = false;     // between lodStart and lodStop
        bool lodTextureMode = false; // datablock uses LOD UV setup (read in enqueueAndWait commands)
        bool lodSelectionRequested = false;
        bool lodRenderDirty = false;
        bool lodCoarseVisible = true; // what the logic last requested for the 64x64 item
        int lodMaxDepth = 0;
        int lodSegH = 0;
        int lodSegV = 0;
        Ogre::Real lodRadius = 0.0f;
        Ogre::Real lodSyncTimer = 0.0f;
        unsigned int lodHeightVersion = 1u;
        Ogre::Vector3 lodLastCameraLocal = Ogre::Vector3(std::numeric_limits<Ogre::Real>::max());
        std::vector<float> lodCoarseHeights;        // (segV+1)*(segH+1), height above radius
        std::vector<Ogre::Vector3> lodMeshVertices; // copy of the editor mesh vertices: the ground of the city flatten areas
        Ogre::Real lodHeightMin = 0.0f;             // min/max of lodCoarseHeights (ray march bounds)
        Ogre::Real lodHeightMax = 0.0f;
        // Last LOD ray (all chunk items of this planet forward the same ray to checkRayIntersect)
        mutable bool lodRayCacheValid = false;
        mutable unsigned int lodRayCacheHeightVersion = 0u;
        mutable Ogre::Vector3 lodRayCacheOrigin = Ogre::Vector3::ZERO;
        mutable Ogre::Vector3 lodRayCacheDirection = Ogre::Vector3::ZERO;
        mutable Ogre::Vector3 lodRayCachePosition = Ogre::Vector3::ZERO;
        mutable Ogre::Quaternion lodRayCacheOrientation = Ogre::Quaternion::IDENTITY;
        mutable Ogre::Vector3 lodRayCacheScale = Ogre::Vector3::UNIT_SCALE;
        mutable std::tuple<bool, Ogre::Vector3, Ogre::Vector3, Ogre::Real> lodRayCacheResult;
        std::array<int, 512> lodPermutation{};
        std::unordered_map<uint64_t, LodChunk> lodChunks;
        std::unordered_set<uint64_t> lodSplitNodes;                    // split in the last selection (hysteresis + cover)
        std::vector<std::pair<Ogre::Real, uint64_t>> lodDesiredLeaves; // distance, key
        std::unordered_set<uint64_t> lodDesiredSet;
        std::unordered_set<uint64_t> lodRenderedKeys;
        LodRenderBatch lodBatch;

        // Collision (logic thread)
        std::unordered_map<uint64_t, OgreNewt::Body*> lodCollisionTiles;
        OgreNewt::Body* lodBaseBody = nullptr;
        // Logic thread: cave entrances and underground collision meshes by id
        std::unordered_map<unsigned long, SurfaceHole> surfaceHoles;
        std::unordered_map<unsigned long, UndergroundCollision> undergroundCollisions;
        struct UndergroundCarverEntry
        {
            UndergroundCarver carver;
            Ogre::Vector3 centre = Ogre::Vector3::ZERO;
            Ogre::Real radius = 0.0f;
        };
        std::unordered_map<unsigned long, UndergroundCarverEntry> undergroundCarvers;
        Ogre::Real caveShelter = 0.0f;
        unsigned int surfaceHoleVersion = 0u;
        unsigned int lodCollisionHoleVersion = 0u; // surfaceHoleVersion the base hull was built with
        bool lodArtifactDeactivated = false;
        int lodStationaryFrames = 0;
        Ogre::Vector3 lodCollisionPlanetPosition = Ogre::Vector3::ZERO;
        Ogre::Quaternion lodCollisionPlanetOrientation = Ogre::Quaternion::IDENTITY;
        unsigned int lodCollisionHeightVersion = 0u; // lodHeightVersion the collision tiles were built with

        // Shore map (logic thread)
        bool shoreActive = false;
        bool shoreRecreate = false;
        int shoreTexelsPerFace = 0;
        Ogre::Real shoreSeaRadius = 0.0f;
        Ogre::Real shoreMaxDepth = 0.0f;
        unsigned int shoreHeightVersion = 0u;
        size_t shoreClassifyNext = 0u;                   // next tile to classify: (face * tiles + y) * tiles + x
        std::vector<ShoreTileCandidate> shoreCandidates; // coastal tiles not baked yet, nearest at the back
        bool shoreCandidatesDirty = false;
        Ogre::Vector3 shoreSortCamera = Ogre::Vector3(std::numeric_limits<Ogre::Real>::max());
        std::vector<PlanetOcean::ShoreTilePtr> shoreTiles; // all baked tiles
        size_t shoreTilesSent = 0u;
        Ogre::Real shoreResyncTimer = 0.0f;

        // Render thread only
        std::vector<LodChunkGpuPtr> lodRenderChunks;
        unsigned int lodMeshCounter = 0u;

        // Shared surface queries: immutable snapshots, swapped atomically (std::atomic_load / std::atomic_store), no mutex
        struct LayerSnapshot
        {
            std::vector<uint8_t> data; // RGBA8, size * size
            int size = 0;
        };

        struct CityOccupancyGrid
        {
            std::unordered_map<unsigned long, std::vector<OccupiedArea>> areasByOwner;
            std::vector<OccupiedArea> areas;
            std::unordered_map<uint64_t, std::vector<uint32_t>> cells; // 3D cells of the surface points (cellSize metres)
            Ogre::Real radius = 1.0f;
            Ogre::Real cellSize = 32.0f;
            bool hasFlatten = false; // at least one area levels the terrain
            bool hasCarve = false;   // at least one area carves the terrain
            bool hasWater = false;   // at least one area is water
        };

        void markLayerSnapshotDirty(void);
        std::shared_ptr<const LayerSnapshot> getLayerSnapshot(void) const;
        void publishCityOccupancy(std::unordered_map<unsigned long, std::vector<OccupiedArea>>&& areasByOwner);
        static uint64_t occupancyCellKey(int x, int y, int z);
        // Ray from the planet centre along dir against the triangles of a lat/lon grid mesh (same triangles as PlanetTerra::generateBaseSphere).
        static bool meshGridRay(const std::vector<Ogre::Vector3>& vertices, int segH, int segV, const Ogre::Vector3& dir, Ogre::Real& outT, Ogre::Vector3* outNormal);
        // 0..1: 1 inside a flatten area, smooth back to 0 over its falloff
        static Ogre::Real cityFlattenWeight(const CityOccupancyGrid& grid, const Ogre::Vector3& dir);
        // Natural LOD height blended towards the editor mesh height inside the flatten areas of grid (grid may be null)
        Ogre::Real lodApplyCityFlatten(const CityOccupancyGrid* grid, const Ogre::Vector3& dir, Ogre::Real naturalHeight) const;
        // Lowest carved height of all carve areas at dir (height above the LOD radius), starting from the given height
        Ogre::Real cityCarveHeight(const CityOccupancyGrid& grid, const Ogre::Vector3& dir, Ogre::Real height) const;
        // True if dir lies inside a registered rectangle, with waterOnly only inside a water area
        static bool occupancyContains(const CityOccupancyGrid& grid, const Ogre::Vector3& dir, bool waterOnly);

        mutable std::shared_ptr<const LayerSnapshot> layerSnapshot;
        mutable std::atomic<bool> layerSnapshotDirty{true};
        std::shared_ptr<const CityOccupancyGrid> cityOccupancy;
        std::atomic<unsigned int> cityOccupancyVersion{0u};
        uint64_t cityFlattenHash = 0u;               // flatten areas of the last snapshot
        std::atomic<bool> cityFlattenChanged{false}; // set by publishCityOccupancy, consumed by lodUpdate
    };

    using PlanetTerraComponentPtr = boost::shared_ptr<PlanetTerraComponent>;

} // namespace NOWA

#endif