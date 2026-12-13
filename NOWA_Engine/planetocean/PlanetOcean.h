#ifndef PLANET_OCEAN_H
#define PLANET_OCEAN_H

#include "OgreItem.h"
#include "OgreMesh2.h"
#include "OgrePrerequisites.h"
#include "OgreVector2.h"
#include "OgreVector3.h"
#include "OgreVector4.h"

#include "defines.h"

namespace Ogre
{
    class SceneManager;
    class SceneNode;
    class VertexBufferPacked;
    class HlmsPbsDatablock;
    class StagingTexture;
    class TextureGpu;
}

namespace NOWA
{
    /**
     * @class PlanetOcean
     * @brief Spherical ocean shell around a planet (macro ocean, seen from orbit and from the ground).
     *
     * Vertex format: pos(3) + normal(3) + tangent(4) + uv(2) = 12 floats.
     *
     * The shell is STATIC: it is built once and never displaced, so the sea level is the same everywhere.
     * The old CPU Gerstner displacement scaled the amplitude with radius/50 and used wave lengths of half a
     * planet, which lifted and lowered whole coast lines by several metres (tide-like flooding).
     *
     * The segment count is raised automatically so the flat triangles never sag more than MaxSag metres below
     * the true sea level (a 32x32 sphere sagged up to 4.6 m at R 958 and 12.6 m at R 2620).
     *
     * Surface detail: one seamless tiling normal map (generated once, with mipmaps) bound to the PBS detail
     * normal slots 0 and 1 with tile sizes in metres. Animation = scrolling the detail map offsets every frame
     * (only a const buffer update, no texture upload, no vertex upload).
     *
     * Each ocean works on its own clone of the given datablock, so several planets with different radii do not
     * overwrite each other's detail scale or colours.
     *
     * The wave parameters are stored for the upcoming near ocean (shader waves in metres); the macro shell does
     * not use them.
     */
    class EXPORTED PlanetOcean
    {
    public:
        struct WaveParams
        {
            float directionAngle; // Propagation direction angle in radians (0 = +X axis)
            float amplitude;      // Crest height in metres (absolute, NOT scaled by the planet radius)
            float frequency;      // Wave frequency (used by the near ocean)
            float speed;          // Phase speed in radians per second
            float steepness;      // Reserved for future Gerstner Q term
        };

    public:
        PlanetOcean(const Ogre::String& objectName, Ogre::SceneManager* sceneManager);
        ~PlanetOcean();

        // ---- Lifecycle (render thread only) ----------------------------------

        bool create(float radius, int segmentsH, int segmentsV, Ogre::SceneNode* attachNode, const Ogre::String& datablockName);

        void destroy();

        /** Advance time and scroll the detail normal maps. Render thread only. */
        void update(float deltaTime);

        // ---- Material --------------------------------------------------------

        void setDatablockByName(const Ogre::String& name);
        void setDeepColour(const Ogre::Vector3& colour);
        void setShallowColour(const Ogre::Vector3& colour);
        void setRoughness(float roughness);
        void setTransparency(float transparency);
        void setReflectionTextureName(const Ogre::String& cubemapName);

        // ---- Wave configuration ----------------------------------------------

        void setWave(int index, const WaveParams& params);
        WaveParams getWave(int index) const;
        static int getWaveCount();

        void setWaveAmplitudeScale(float scale);
        float getWaveAmplitudeScale() const;

        // ---- Accessors -------------------------------------------------------

        Ogre::Item* getItem() const;
        Ogre::SceneNode* getAttachedNode() const;
        Ogre::SceneManager* getSceneManager() const;
        float getRadius() const;
        float getOceanTime() const;

        /** Segment counts actually used for the mesh (after the automatic sag limit). */
        int getEffectiveSegmentsH() const;
        int getEffectiveSegmentsV() const;

        void setDynamic(bool dynamic);

    private:
        /** Raises segmentsH/segmentsV so the chord sag stays below MaxSag metres. */
        void computeEffectiveSegments(int requestedH, int requestedV);

        void generateBaseSphere();
        Ogre::Item* buildItem(const Ogre::String& meshName);

        Ogre::HlmsPbsDatablock* getPbsDatablock() const;

        /** Destroys the datablock clone of this ocean. The item must not use it anymore. */
        void destroyClonedDatablock();

        /** Generates the seamless detail normal map (with mipmaps) once and uploads it. */
        void initDetailNormalTexture();

        /** Binds the detail normal map to detail slots 0 and 1 and sets weights and tile scales. */
        void bindDetailNormalMaps();

        /** Scrolls the detail map offsets with the ocean time. Cheap, called every frame. */
        void updateDetailScroll();

    private:
        Ogre::String objectName;
        Ogre::SceneManager* sceneManager;
        Ogre::SceneNode* attachedNode;
        Ogre::Item* oceanItem;
        Ogre::MeshPtr oceanMesh;

        Ogre::VertexBufferPacked* vertexBuffer;
        Ogre::TextureGpu* detailNormalTexture;
        Ogre::String clonedDatablockName;

        // Base sphere data computed once at create().
        std::vector<Ogre::Vector3> baseDirs;
        std::vector<Ogre::Vector2> uvCoords;
        std::vector<Ogre::Vector4> tangents;
        std::vector<uint32_t> indices;

        size_t vertexCount;
        size_t indexCount;

        std::array<WaveParams, 4> waves;
        float oceanTime;
        float waveAmplitudeScale;

        Ogre::Vector3 shallowColour;

        float radius;
        int segmentsH;
        int segmentsV;
    };

} // namespace NOWA

#endif // PLANET_OCEAN_H
