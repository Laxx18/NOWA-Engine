
#ifndef _OgreOcean_H_
#define _OgreOcean_H_

#include "Ocean/OceanCell.h"
#include "OgreMovableObject.h"
#include "OgrePrerequisites.h"
#include "OgreShaderParams.h"
#include "OgreVector4.h"

namespace Ogre
{
    class HlmsOceanDatablock;

    struct OceanGridPoint
    {
        int32 x;
        int32 z;
    };

    struct OceanGridDirection
    {
        int x;
        int z;
    };

    class Ocean : public MovableObject
    {
        friend class OceanCell;
        friend class HlmsOcean;

        struct SavedState
        {
            RenderableArray m_renderables;
            size_t m_currentCell;
            Camera const* m_camera;
        };

        uint32 m_hlmsOceanIndex;

        std::vector<float> m_heightMap;
        uint32 m_width;
        uint32 m_depth; // PNG's Height
        float m_depthWidthRatio;
        float m_invWidth;
        float m_invDepth;
        float m_uvScale;

        Vector2 m_xzDimensions;
        Vector2 m_xzInvDimensions;
        Vector2 m_xzRelativeSize; // m_xzDimensions / [m_width, m_height]
        float m_height;
        float m_WavesIntensity;
        Vector3 m_OceanOrigin;
        uint32 m_basePixelDimension;

        bool m_useSkirts;
        float m_oceanTime;
        float m_waveTimeScale;
        float m_waveFrequencyScale;
        float m_waveChaos;
        bool m_isUnderwater;
        // Added to the camera position for the underwater test only (not for the cell placement). A side view camera stands in front
        // of the play plane (e.g. 11 m in z), outside the ocean rect, so its own position never counts as under water.
        Vector3 m_underwaterCheckOffset;

        // Shore map (optional, see setShoreMap): R = water depth 0..1 (0 = land/shoreline, 1 = maxDepth or deeper),
        // G = distance to the next shoreline 0..1 (1 = maxDistance or farther). Sampled in the vertex shader.
        TextureGpu* m_shoreMapTex;
        Vector4 m_shoreRect;    // x = originX, y = originZ, z = 1 / sizeX, w = 1 / sizeZ
        Vector4 m_shoreParams0; // x = surf wave length (m), y = surf speed (m/s), z = surf height (m), w = wave damping in shallow water 0..1
        Vector4 m_shoreParams1; // x = shore foam intensity 0..1, y = shoreline foam width (m), z = max distance (m), w = shallow water tint 0..1

        std::vector<OceanCell> m_OceanCells[2];
        std::vector<OceanCell*> m_collectedCells[2];
        size_t m_currentCell;

        // Ogre stuff
        CompositorManager2* m_compositorManager;
        Camera const* m_camera;
        SavedState m_savedState;

        inline OceanGridPoint worldToGrid(const Vector3& vPos) const;
        inline Vector2 gridToWorld(const OceanGridPoint& gPos) const;

        bool isVisible(const OceanGridPoint& gPos, const OceanGridPoint& gSize) const;

        void addRenderable(const OceanGridPoint& gridPos, const OceanGridPoint& cellSize, uint32 lodLevel);

        void optimizeCellsAndAdd(void);

        void updateLocalBounds(void);

        void createOceanCells();

        void destroyShoreMapTexture(void);

        void flushCellDatablock(void);

        void sortCellsByDepth(const Vector3& cameraPos);

    public:
        Ocean(IdType id, ObjectMemoryManager* objectMemoryManager, SceneManager* sceneManager, uint8 renderQueueId, CompositorManager2* compositorManager, const Camera* camera);

        ~Ocean() override;

        /** Must be called every frame so we can check the camera's position
            (passed in the constructor) and update our visible batches (and LODs).
        */
        void update(Ogre::Real dt);

        void create(const Vector3 center, const Vector2& dimensions);

        void setWavesIntensity(float intensity);

        void setWavesScale(float scale);

        // Add this method declaration
        void setBasePixelDimension(uint32 basePixelDimension);

        // Add getter too
        uint32 getBasePixelDimension() const
        {
            return m_basePixelDimension;
        }

        /// Enable/disable skirts. Must be set before create() to affect geometry.
        void setUseSkirts(bool useSkirts)
        {
            m_useSkirts = useSkirts;
        }
        bool getUseSkirts(void) const
        {
            return m_useSkirts;
        }

        /// Extra runtime controls packed into cellData.oceanTime.yzw:
        ///  y = time scale, z = frequency scale, w = chaos
        void setWaveTimeScale(float timeScale)
        {
            m_waveTimeScale = timeScale;
        }
        float getWaveTimeScale(void) const
        {
            return m_waveTimeScale;
        }

        void setWaveFrequencyScale(float freqScale)
        {
            m_waveFrequencyScale = freqScale;
        }
        float getWaveFrequencyScale(void) const
        {
            return m_waveFrequencyScale;
        }

        void setWaveChaos(float chaos)
        {
            m_waveChaos = chaos;
        }
        float getWaveChaos(void) const
        {
            return m_waveChaos;
        }

        /// True when the active camera is below the ocean surface level (with small hysteresis).
        bool isUnderwater(void) const
        {
            return m_isUnderwater;
        }

        /// Offset added to the camera position for the underwater test (e.g. 0 0 -11 for a side view camera 11 m in front of the play plane).
        void setUnderwaterCheckOffset(const Vector3& offset)
        {
            m_underwaterCheckOffset = offset;
        }
        const Vector3& getUnderwaterCheckOffset(void) const
        {
            return m_underwaterCheckOffset;
        }

        /// True when the given world position is below the ocean base surface level.
        bool isUnderwater(const Vector3& worldPos) const;

        /// True when the given SceneNode's derived position is below the ocean base surface level.
        bool isUnderwater(const SceneNode* sceneNode) const;

        /// load must already have been called.
        void setDatablock(HlmsDatablock* datablock);

        void setCamera(Ogre::Camera* camera);

        // MovableObject overloads
        const String& getMovableType() const override;

        const Camera* getCamera() const
        {
            return m_camera;
        }
        void setCamera(const Camera* camera)
        {
            m_camera = camera;
        }

        /// Swaps current state with a saved one. Useful for rendering shadow maps
        void _swapSavedState(void);

        const Vector2& getXZDimensions(void) const
        {
            return m_xzDimensions;
        }
        const Vector2& getXZInvDimensions(void) const
        {
            return m_xzInvDimensions;
        }
        const Vector3& getOceanOrigin(void) const
        {
            return m_OceanOrigin;
        }

        /** Uploads a baked shore map (RGBA8, row major, width * height * 4 bytes). R = depth 0..1, G = distance to the shore 0..1.
            originXZ/sizeXZ: world rectangle that the map covers. Creates/recreates the GPU texture if the resolution changed.
            Must be called on the render thread (outside of rendering).
        */
        void setShoreMap(const uint8* rgbaPixels, uint32 width, uint32 height, const Vector2& originXZ, const Vector2& sizeXZ);

        /// Removes the shore map, the ocean renders without shore effects again. Render thread.
        void clearShoreMap(void);

        TextureGpu* getShoreMapTexture(void) const
        {
            return m_shoreMapTex;
        }

        /// @see m_shoreParams0 / m_shoreParams1
        void setShoreParams(const Vector4& params0, const Vector4& params1)
        {
            m_shoreParams0 = params0;
            m_shoreParams1 = params1;
        }
        const Vector4& getShoreRect(void) const
        {
            return m_shoreRect;
        }
        const Vector4& getShoreParams0(void) const
        {
            return m_shoreParams0;
        }
        const Vector4& getShoreParams1(void) const
        {
            return m_shoreParams1;
        }
    };

    // Factory so SceneManager::destroyMovableObject() works for type "Ocean"
    class OceanFactory : public MovableObjectFactory
    {
    public:
        static const String FACTORY_TYPE_NAME;

        const String& getType(void) const override;

    protected:
        MovableObject* createInstanceImpl(IdType id, ObjectMemoryManager* objectMemoryManager, SceneManager* manager, const NameValuePairList* params) override;

    public:
        void destroyInstance(MovableObject* obj) override;
    };
}

#endif