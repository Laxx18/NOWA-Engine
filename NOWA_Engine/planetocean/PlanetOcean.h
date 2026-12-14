#ifndef PLANET_OCEAN_H
#define PLANET_OCEAN_H

#include "OgreItem.h"
#include "OgreMesh2.h"
#include "OgrePrerequisites.h"
#include "OgreVector2.h"
#include "OgreVector3.h"
#include "OgreVector4.h"

#include "defines.h"

#include <memory>
#include <vector>

namespace Ogre
{
    class SceneManager;
    class SceneNode;
    class VertexBufferPacked;
    class HlmsPbsDatablock;
    class HlmsOceanDatablock;
    class MovableObject;
    class StagingTexture;
    class TextureGpu;
}

namespace NOWA
{
    /**
     * @class PlanetOcean
     * @brief Spherical ocean around a planet, rendered with HlmsOcean in planet mode (property ocean_planet).
     *
     * The ocean is a cube sphere (6 equal-angle faces, same face mapping as the PlanetTerraComponent LOD) split into
     * patches. Every patch is an Ogre::OceanRenderable without vertex buffer: the vertex shader builds the vertices
     * from the vertex id like the flat OceanCell, but on the sphere (planet-local metres, planet node world matrix).
     *
     * The sea level never moves: the radius is the same everywhere (no tide/flooding), only the small near ocean waves go up and down around it.
     * The look comes from the HlmsOcean pixel shader (same wave texture, Fresnel, reflection, foam as OceanComponent),
     * sampled triplanar in planet-local metres, and faded out with the distance (rougher surface seen from orbit).
     *
     * The patch resolution is raised automatically so the flat triangles never sag more than MaxSag metres below the
     * true sea level, so the coast line matches the exact LOD terrain.
     *
     * Each ocean has its own HlmsOceanDatablock. If the given datablock name is an HlmsOcean datablock, it is cloned,
     * else (e.g. the old PBS "PlanetOceanDefaultMaterial") a new ocean datablock with OceanComponent-like defaults is created.
     *
     * Patches behind the planet horizon are skipped in update() (camera = active camera).
     *
     * Near ocean: around the camera the patches are split like the PlanetTerraComponent LOD (quadtree per cube face, a patch is
     * split while the camera is closer than 3 x its edge length, down to the near quad size). There the vertex shader adds
     * 4 Gerstner waves (setWave, in metres, faded out with the distance). Odd vertices morph onto the coarser grid towards the
     * border of the finer area (CDLOD), every patch has a skirt, so there are no gaps.
     */
    class EXPORTED PlanetOcean
    {
    public:
        struct WaveParams
        {
            float directionAngle; // Propagation direction angle in radians (0 = +X axis)
            float amplitude;      // Crest height in metres (absolute, NOT scaled by the planet radius)
            float frequency;      // Waves per 40 m: wave length = 40 m / frequency
            float speed;          // Multiplier of the natural deep water wave speed (1 = physical)
            float steepness;      // Gerstner steepness 0..1 (sharper crests), limited so the surface never loops
        };

    public:
        PlanetOcean(const Ogre::String& objectName, Ogre::SceneManager* sceneManager);
        ~PlanetOcean();

        // ---- Lifecycle (render thread only) ----------------------------------

        bool create(float radius, int segmentsH, int segmentsV, Ogre::SceneNode* attachNode, const Ogre::String& datablockName);

        void destroy();

        /** Advances the ocean time and skips the patches behind the horizon. Render thread only. */
        void update(float deltaTime);

        // ---- Material (render thread) ----------------------------------------

        /** Clones the given HlmsOcean datablock for this ocean. Other datablocks (e.g. PBS) are ignored, the current ocean datablock stays. */
        void setDatablockByName(const Ogre::String& name);
        void setDeepColour(const Ogre::Vector3& colour);
        void setShallowColour(const Ogre::Vector3& colour);
        /** Base roughness of the calm water. */
        void setRoughness(float roughness);
        /** 1 = opaque, smaller = alpha blended (HlmsOceanDatablock::setTransparency). */
        void setTransparency(float transparency);
        void setReflectionTextureName(const Ogre::String& cubemapName);

        /** The datablock of this ocean (for OceanEffectComponent like settings: reflection strength, foam, diffuse scale ...). */
        Ogre::HlmsOceanDatablock* getOceanDatablock() const;

        // Datablock look settings. Attention: HlmsOceanDatablock is not exported from NOWA_Engine, so plugins must set it via these
        // methods (calling the datablock directly gives unresolved externals in the plugin).
        /** Ogre::OceanBrdf::OceanBrdf flags (HlmsOceanDatablock::setBrdf). */
        void setOceanBrdf(Ogre::uint32 brdf);
        void setOceanWavesScale(float scale);
        void setOceanReflectionStrength(float strength);
        void setOceanFoamRoughness(float roughness);
        void setOceanAmbientReduction(float reduction);
        void setOceanDiffuseScale(float scale);
        void setOceanFoamIntensity(float intensity);

        // ---- HlmsOcean wave look (same meaning as Ogre::Ocean / OceanComponent) ----

        /** Wave strength of the normals and foam (Ocean::setWavesIntensity). */
        void setWavesIntensity(float intensity);
        float getWavesIntensity() const;

        /** Size of the wave texture in metres (Ocean::setWavesScale, larger = bigger waves). */
        void setWavesScale(float scale);
        float getWavesScale() const;

        void setWaveTimeScale(float timeScale);
        float getWaveTimeScale() const;

        void setWaveFrequencyScale(float frequencyScale);
        float getWaveFrequencyScale() const;

        void setWaveChaos(float chaos);
        float getWaveChaos() const;

        /** Distance in metres at which the small wave detail is completely faded out (the wave texture has no mipmaps). */
        void setDetailFadeDistance(float distance);
        float getDetailFadeDistance() const;

        // ---- Near ocean (quadtree patches with Gerstner waves around the camera) ----

        /** Quadtree + Gerstner waves on/off. Off = only the static patches (like phase 1). */
        void setNearWavesEnabled(bool enabled);
        bool getNearWavesEnabled() const;

        /** Smallest quad size in metres near the camera. */
        void setNearQuadSize(float size);
        float getNearQuadSize() const;

        /** Distance in metres at which the Gerstner waves are faded out completely (short waves fade earlier). */
        void setWaveFadeDistance(float distance);
        float getWaveFadeDistance() const;

        // ---- Shore (surf, foam, shallow water) ------------------------------------

        /** One baked tile of the shore map: terrain height above the sea level in metres (half floats), row major (y, then x).
            Texel (x, y) of a cube face lies at s = -1 + (x + 0.5) * 2 / texelsPerFace, t = -1 + (y + 0.5) * 2 / texelsPerFace
            (same face mapping as the PlanetTerraComponent LOD). */
        struct ShoreTile
        {
            int face = 0;
            int x0 = 0;
            int y0 = 0;
            int size = 0;
            std::vector<Ogre::uint16> heights;
        };
        typedef std::shared_ptr<const ShoreTile> ShoreTilePtr;

        struct ShoreSettings
        {
            bool shoreWaves = true;    // Breaking surf (double sided datablock for the overhanging lip)
            float maxDepth = 4.0f;     // Water deeper than this (m) is open sea
            float maxDistance = 25.0f; // Surf and calm water up to this distance from the coast line (m)
            float surfWaveLength = 8.0f;
            float surfSpeed = 2.5f;
            float surfHeight = 0.35f;
            float waveDamping = 0.7f; // Calmer water in the shallows (0 = none, 1 = flat)
            float foamIntensity = 1.0f;
            float foamWidth = 1.5f; // Foam line at the coast (m)
            float shallowTint = 0.6f;
        };

        // ---- Gameplay: water surface (logic thread) ----

        /** Height of the water surface above the sea level (Radius) in metres, straight above/below the given planet-local direction,
            with the same near ocean Gerstner waves as the vertex shader (the horizontal Gerstner motion is inverted). The calmer water
            and the surf at the coast (shore map) are not included: there it differs by up to Surf Height.
            Safe on the logic thread: the wave settings only change in render commands the logic thread waits for, the wave clock is atomic.
            @param outNormalLocal Optional planet-local normal of the water surface there. */
        float getWaveHeightLocal(const Ogre::Vector3& directionLocal, Ogre::Vector3* outNormalLocal = nullptr) const;

        /** The planet ocean attached to the given scene node, or nullptr. Render thread. */
        static PlanetOcean* getForSceneNode(const Ogre::SceneNode* sceneNode);

        /** Render thread. Uploads baked shore tiles (PlanetTerraComponent). The shore map is a 3 x 2 atlas of the cube faces (R16 float),
            texels without a tile are open sea (deepFill metres). If the map does not exist yet, has another resolution or recreate is set,
            it is created and all tiles are uploaded, else only the tiles from firstNewTile on. */
        void updateShoreMap(int texelsPerFace, float deepFill, const std::vector<ShoreTilePtr>& tiles, size_t firstNewTile, bool recreate);

        /** Render thread. Removes the shore map (no surf, no shore foam). */
        void clearShoreMap();

        bool hasShoreMap() const;

        /** Render thread. Surf, foam and shallow water settings (like OceanComponent). */
        void setShoreSettings(const ShoreSettings& settings);
        const ShoreSettings& getShoreSettings() const;

        // ---- Wave configuration (near ocean) ---------------------------------

        void setWave(int index, const WaveParams& params);
        WaveParams getWave(int index) const;
        static int getWaveCount();

        void setWaveAmplitudeScale(float scale);
        float getWaveAmplitudeScale() const;

        // ---- Accessors -------------------------------------------------------

        /** There is no Item anymore (HlmsOcean patches), always nullptr. Use getMovableObject. */
        Ogre::Item* getItem() const;
        /** The movable object that holds the ocean patches (attached to the planet node). */
        Ogre::MovableObject* getMovableObject() const;
        Ogre::SceneNode* getAttachedNode() const;
        Ogre::SceneManager* getSceneManager() const;
        float getRadius() const;
        float getOceanTime() const;

        /** Resolution actually used (equator quads = 4 * quads per cube face edge, after the automatic sag limit). */
        int getEffectiveSegmentsH() const;
        int getEffectiveSegmentsV() const;

        void setDynamic(bool dynamic);

    private:
        /** Quads per cube face edge so the chord sag stays below MaxSag metres. Sets segmentsH/segmentsV. */
        void computeEffectiveSegments(int requestedH, int requestedV);

        /** Creates (or clones) the HlmsOcean datablock of this ocean and assigns it to all patches. */
        void createOceanDatablock(const Ogre::String& sourceName);

        /** Destroys the ocean datablock. The patches must not use it anymore. */
        void destroyOceanDatablock();

        /** Writes the wave settings into the patch data (read by HlmsOcean when the patches are rendered). */
        void pushSurfaceParams();

        /** Gerstner wave data of the near ocean (directions, amplitudes, phases) for the patches. Render thread. */
        void updateWaveParams();
        /** Wave i at the given clock: direction (xyz, planet-local) + wave number (w), amplitude, horizontal amplitude, phase. Same as the shader data. */
        void computeWave(int index, double waveClock, Ogre::Vector4& outDirection, float& outAmplitude, float& outHorizontal, float& outPhase) const;

        /** Shore settings and shore map into the patch data, culling of the datablock (double sided with surf). Render thread. */
        void pushShoreParams();

        void destroyShoreMapTexture();

    private:
        // ATTENTION: The data member layout below is FROZEN (identical to the layout before the planet ocean rework).
        // PlanetOcean is allocated with "new" in the PlanetOceanComponent plugin, so sizeof(PlanetOcean) is taken
        // from the plugin build, while the constructor runs in NOWA_Engine.dll. A different layout in the two
        // modules writes past the allocation (heap corruption on scene load). New state goes into Impl (PlanetOcean.cpp).
        struct Impl;

        Ogre::String objectName;
        Ogre::SceneManager* sceneManager;
        Ogre::SceneNode* attachedNode;
        Ogre::Item* oceanItem;   // unused since HlmsOcean (always nullptr), kept for the layout
        Ogre::MeshPtr oceanMesh; // unused since HlmsOcean, kept for the layout

        Ogre::VertexBufferPacked* vertexBuffer; // unused since HlmsOcean, kept for the layout
        Impl* impl;                             // was Ogre::TextureGpu* noiseTexture (same size and offset)
        float reservedFloat;                    // was float normalMapWeight (kept for the layout)

        // Unused since HlmsOcean (no CPU vertices), kept for the layout.
        std::vector<Ogre::Vector3> baseDirs;
        std::vector<Ogre::Vector2> uvCoords;
        std::vector<Ogre::Vector4> tangents;
        std::vector<uint32_t> indices;

        size_t vertexCount; // generated vertices of all patches (for the log)
        size_t indexCount;  // unused

        std::array<WaveParams, 4> waves;
        float oceanTime;
        float waveAmplitudeScale;

        float radius;
        int segmentsH;
        int segmentsV;
    };

} // namespace NOWA

#endif // PLANET_OCEAN_H
