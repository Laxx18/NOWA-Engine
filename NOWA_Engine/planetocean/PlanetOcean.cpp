#include "NOWAPrecompiled.h"
#include "PlanetOcean.h"

#include "RenderQueueEnums.h"
#include "camera/CameraManager.h"
#include "main/AppStateManager.h"
#include "main/Core.h"

#include "ocean/OceanRenderable.h"
#include "ocean/OgreHlmsOcean.h"
#include "ocean/OgreHlmsOceanDatablock.h"

#include "OgreBitwise.h"
#include "OgreCamera.h"
#include "OgreHlmsManager.h"
#include "OgreLogManager.h"
#include "OgreMovableObject.h"
#include "OgreRoot.h"
#include "OgreSceneManager.h"
#include "OgreSceneNode.h"
#include "OgreStagingTexture.h"
#include "OgreTextureGpu.h"
#include "OgreTextureGpuManager.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

namespace
{
    // Maximum distance in metres between a flat ocean triangle and the true sea level sphere.
    // Keeps the coast line of the ocean in line with the exact LOD terrain.
    constexpr float kMaxSag = 0.2f;

    // Quads per cube face edge: lower and upper limit (upper: 6 * 512^2 quads, only for huge planets).
    constexpr int kMinQuadsPerFaceEdge = 8;
    constexpr int kMaxQuadsPerFaceEdge = 512;

    // Quads per patch edge (one draw per patch). 32 like the flat ocean cells. Always even (morph to the coarser grid).
    constexpr int kTargetQuadsPerPatch = 32;

    // Wave length of a near ocean wave = kWaveLengthBase / frequency (metres)
    constexpr float kWaveLengthBase = 40.0f;

    // Same face mapping as PlanetTerraComponent (LOD_FACE_AXIS / U / V) and the planet ocean vertex shader (800.VertexShader_piece_vs.any).
    const Ogre::Vector3 kFaceAxis[6] = {Ogre::Vector3(1.0f, 0.0f, 0.0f), Ogre::Vector3(-1.0f, 0.0f, 0.0f), Ogre::Vector3(0.0f, 1.0f, 0.0f), Ogre::Vector3(0.0f, -1.0f, 0.0f), Ogre::Vector3(0.0f, 0.0f, 1.0f), Ogre::Vector3(0.0f, 0.0f, -1.0f)};
    const Ogre::Vector3 kFaceU[6] = {Ogre::Vector3(0.0f, 0.0f, -1.0f), Ogre::Vector3(0.0f, 0.0f, 1.0f), Ogre::Vector3(1.0f, 0.0f, 0.0f), Ogre::Vector3(1.0f, 0.0f, 0.0f), Ogre::Vector3(1.0f, 0.0f, 0.0f), Ogre::Vector3(-1.0f, 0.0f, 0.0f)};
    const Ogre::Vector3 kFaceV[6] = {Ogre::Vector3(0.0f, 1.0f, 0.0f), Ogre::Vector3(0.0f, 1.0f, 0.0f), Ogre::Vector3(0.0f, 0.0f, -1.0f), Ogre::Vector3(0.0f, 0.0f, 1.0f), Ogre::Vector3(0.0f, 1.0f, 0.0f), Ogre::Vector3(0.0f, 1.0f, 0.0f)};

    // All created planet oceans (render thread only), see PlanetOcean::getForSceneNode
    std::vector<NOWA::PlanetOcean*>& planetOceanRegistry(void)
    {
        static std::vector<NOWA::PlanetOcean*> registry;
        return registry;
    }

    Ogre::Vector3 faceToDirection(int face, float s, float t)
    {
        // Equal-angle cube: s, t in [-1, 1] -> +-45 degrees
        const float a = std::tan(s * Ogre::Math::PI * 0.25f);
        const float b = std::tan(t * Ogre::Math::PI * 0.25f);
        Ogre::Vector3 dir = kFaceAxis[face] + kFaceU[face] * a + kFaceV[face] * b;
        dir.normalise();
        return dir;
    }
}

namespace NOWA
{
    class PlanetOceanSurface;

    // =========================================================================
    //  PlanetOceanCell: one quadtree patch of a cube face, rendered by HlmsOcean (property ocean_planet)
    //  No vertex buffer: like Ogre::OceanCell the vertex shader builds the grid from the vertex id
    //  (triangle strip with numVertsPerLine vertices per row). The grid has one extra ring of vertices
    //  around the patch (skirt). Cells are pooled: the quadtree only changes face, position, size and level.
    // =========================================================================

    class PlanetOceanCell : public Ogre::OceanRenderable
    {
    public:
        PlanetOceanCell(PlanetOceanSurface* surface, Ogre::VaoManager* vaoManager, int quads);
        ~PlanetOceanCell() override;

        bool isPlanetOcean(void) const override
        {
            return true;
        }

        bool getUseSkirts(void) const override
        {
            // The planet patches have their own skirt ring (planet branch of the vertex shader), not the flat ocean skirts
            return false;
        }

        Ogre::TextureGpu* getShoreMapTexture(void) const override;

        Ogre::uint32 getNumU32PerCell(void) const override
        {
            return 80u;
        }

        void uploadToGpu(Ogre::uint32* RESTRICT_ALIAS gpuPtr) const override;

        /// Sets the patch: cube face, start (s0, t0), size of one quad in face coordinates, quadtree level, morph end distance (0 = no morph)
        void setPatch(int face, float s0, float t0, float step, int level, float morphEnd)
        {
            this->face = face;
            this->s0 = s0;
            this->t0 = t0;
            this->step = step;
            this->level = level;
            this->morphEnd = morphEnd;
        }

        // Renderable overloads
        const Ogre::LightList& getLights(void) const override;
        void getRenderOperation(Ogre::v1::RenderOperation& op, bool casterPass) override;
        void getWorldTransforms(Ogre::Matrix4* xform) const override;
        bool getCastsShadows(void) const override;

    private:
        PlanetOceanSurface* surface;
        Ogre::VaoManager* vaoManager;
        int face;
        float s0;
        float t0;
        float step;
        int quads;
        int level;
        float morphEnd;
        Ogre::uint32 verticesPerLine;
    };

    // =========================================================================
    //  PlanetOceanSurface: movable object at the planet node that holds the patches
    // =========================================================================

    class PlanetOceanSurface : public Ogre::MovableObject
    {
    public:
        struct RootPatch
        {
            int face;
            float s0;
            float t0;
            float size;
        };

        // A patch is split while the camera is closer than SplitFactor * patch edge length. 3 keeps neighbouring patches
        // at most one level apart, so the morph in the vertex shader closes every gap.
        static constexpr float kSplitFactor = 3.0f;
        static constexpr int kMaxLevel = 14;
        static constexpr size_t kMaxCells = 2048u;
        // The water may move this much above the sea level (bounds and split distance), in metres
        static constexpr float kBoundsMargin = 25.0f;

        PlanetOceanSurface(Ogre::IdType id, Ogre::ObjectMemoryManager* objectMemoryManager, Ogre::SceneManager* sceneManager, Ogre::uint8 renderQueueId) :
            Ogre::MovableObject(id, objectMemoryManager, sceneManager, renderQueueId),
            vaoManager(nullptr),
            cellDatablock(nullptr),
            quadsPerPatch(32),
            usedCells(0u),
            radius(1.0f),
            uvScale(1.0f),
            oceanTime(0.0f),
            waveTimeScale(1.0f),
            waveFrequencyScale(1.0f),
            waveChaos(0.0f),
            wavesHeight(0.5f),
            detailFadeDistance(600.0f),
            nearWaves(true),
            nearQuadSize(1.0f),
            waveFadeDistance(400.0f),
            skirtDepth(1.0f),
            maxWaveOffset(0.0f),
            cameraLocal(Ogre::Vector3::ZERO),
            waveAmp(Ogre::Vector4::ZERO),
            waveHoriz(Ogre::Vector4::ZERO),
            wavePhase(Ogre::Vector4::ZERO),
            shoreMap(nullptr),
            shoreParams0(Ogre::Vector4::ZERO),
            shoreParams1(Ogre::Vector4::ZERO),
            shoreInfo(Ogre::Vector4::ZERO),
            hasCamera(false),
            cameraAboveSea(false),
            cameraDirection(Ogre::Vector3::UNIT_Y),
            horizonAngle(Ogre::Math::PI)
        {
            for (int i = 0; i < 4; ++i)
            {
                this->waveDir[i] = Ogre::Vector4(1.0f, 0.0f, 0.0f, 1.0f);
            }
        }

        ~PlanetOceanSurface() override
        {
            this->destroyCells();
        }

        const Ogre::String& getMovableType(void) const override
        {
            static const Ogre::String movableType = "PlanetOceanSurface";
            return movableType;
        }

        void buildCells(Ogre::VaoManager* vaoManager, float oceanRadius, int patchesPerFaceEdge, int quadsPerPatch)
        {
            this->destroyCells();

            this->vaoManager = vaoManager;
            this->radius = oceanRadius;
            this->quadsPerPatch = quadsPerPatch;

            const float size = 2.0f / static_cast<float>(patchesPerFaceEdge);
            for (int face = 0; face < 6; ++face)
            {
                for (int py = 0; py < patchesPerFaceEdge; ++py)
                {
                    for (int px = 0; px < patchesPerFaceEdge; ++px)
                    {
                        RootPatch root;
                        root.face = face;
                        root.s0 = -1.0f + static_cast<float>(px) * size;
                        root.t0 = -1.0f + static_cast<float>(py) * size;
                        root.size = size;
                        this->roots.push_back(root);
                    }
                }
            }

            // Sea level shell plus the waves. The shell never moves relative to the planet node.
            const float boundsRadius = oceanRadius + kBoundsMargin;
            this->setLocalAabb(Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3(boundsRadius)));

            this->showAllCells();
        }

        void destroyCells(void)
        {
            this->mRenderables.clear();
            for (PlanetOceanCell* cell : this->cellPool)
            {
                delete cell;
            }
            this->cellPool.clear();
            this->roots.clear();
            this->usedCells = 0u;
        }

        void setCellDatablock(Ogre::HlmsDatablock* datablock)
        {
            this->cellDatablock = datablock;
            for (PlanetOceanCell* cell : this->cellPool)
            {
                cell->setDatablock(datablock);
            }
        }

        /// Only the root patches (no camera known, e.g. before the first update)
        void showAllCells(void)
        {
            this->hasCamera = false;
            this->selectCells();
        }

        /// Quadtree around the camera (planet-local) and horizon culling
        void updateCells(const Ogre::Vector3& camera)
        {
            this->cameraLocal = camera;
            this->hasCamera = true;

            const float cameraDistance = camera.length();
            // Camera at or below the sea level (cave, under water): no horizon culling
            this->cameraAboveSea = cameraDistance > this->radius * 1.0001f;
            if (true == this->cameraAboveSea)
            {
                this->cameraDirection = camera / cameraDistance;
                // A point on the sphere is visible if its angle to the camera direction is below acos(R / d)
                this->horizonAngle = std::acos(Ogre::Math::Clamp(this->radius / cameraDistance, -1.0f, 1.0f));
            }

            this->selectCells();
        }

    private:
        void selectCells(void)
        {
            this->mRenderables.clear();
            this->usedCells = 0u;
            for (const RootPatch& root : this->roots)
            {
                this->selectNode(root.face, root.s0, root.t0, root.size, 0);
            }
        }

        void selectNode(int face, float s0, float t0, float size, int level)
        {
            const Ogre::Vector3 centerDirection = faceToDirection(face, s0 + size * 0.5f, t0 + size * 0.5f);
            const Ogre::Vector3 corners[4] = {faceToDirection(face, s0, t0), faceToDirection(face, s0 + size, t0), faceToDirection(face, s0, t0 + size), faceToDirection(face, s0 + size, t0 + size)};
            float angularRadius = 0.0f;
            for (const Ogre::Vector3& corner : corners)
            {
                angularRadius = std::max(angularRadius, std::acos(Ogre::Math::Clamp(corner.dotProduct(centerDirection), -1.0f, 1.0f)));
            }
            angularRadius *= 1.05f;

            if (true == this->hasCamera && true == this->cameraAboveSea)
            {
                const float angle = std::acos(Ogre::Math::Clamp(centerDirection.dotProduct(this->cameraDirection), -1.0f, 1.0f));
                if (angle - angularRadius > this->horizonAngle)
                {
                    return;
                }
            }

            // Equal-angle cube: one face coordinate unit = 45 degrees
            const float edge = size * Ogre::Math::PI * 0.25f * this->radius;

            if (true == this->hasCamera && true == this->nearWaves && level < kMaxLevel && this->usedCells + 4u <= kMaxCells)
            {
                const float quadSize = edge / static_cast<float>(this->quadsPerPatch);
                if (quadSize > this->nearQuadSize)
                {
                    // Conservative: never larger than the true distance to any point of the patch (the morph relies on that)
                    const float boundRadius = 2.0f * this->radius * std::sin(angularRadius * 0.5f) + this->maxWaveOffset + 1.0f;
                    const float distance = std::max(0.0f, (this->cameraLocal - centerDirection * this->radius).length() - boundRadius);
                    if (distance < kSplitFactor * edge)
                    {
                        const float half = size * 0.5f;
                        this->selectNode(face, s0, t0, half, level + 1);
                        this->selectNode(face, s0 + half, t0, half, level + 1);
                        this->selectNode(face, s0, t0 + half, half, level + 1);
                        this->selectNode(face, s0 + half, t0 + half, half, level + 1);
                        return;
                    }
                }
            }

            PlanetOceanCell* cell = this->acquireCell();
            // The parent was split because the camera was closer than SplitFactor * parent edge. Beyond that distance the
            // neighbours can be one level coarser, so the vertices must have reached the coarser grid there.
            const float morphEnd = level > 0 ? kSplitFactor * edge * 2.0f : 0.0f;
            cell->setPatch(face, s0, t0, size / static_cast<float>(this->quadsPerPatch), level, morphEnd);
            this->mRenderables.push_back(cell);
        }

        PlanetOceanCell* acquireCell(void)
        {
            if (this->usedCells >= this->cellPool.size())
            {
                PlanetOceanCell* cell = new PlanetOceanCell(this, this->vaoManager, this->quadsPerPatch);
                if (nullptr != this->cellDatablock)
                {
                    cell->setDatablock(this->cellDatablock);
                }
                this->cellPool.push_back(cell);
            }
            return this->cellPool[this->usedCells++];
        }

    public:
        std::vector<RootPatch> roots;
        std::vector<PlanetOceanCell*> cellPool;
        Ogre::VaoManager* vaoManager;
        Ogre::HlmsDatablock* cellDatablock;
        int quadsPerPatch;
        size_t usedCells;

        // Read by PlanetOceanCell::uploadToGpu (render thread)
        float radius;
        float uvScale;
        float oceanTime;
        float waveTimeScale;
        float waveFrequencyScale;
        float waveChaos;
        float wavesHeight;
        float detailFadeDistance;

        // Near ocean (quadtree + Gerstner waves)
        bool nearWaves;
        float nearQuadSize;
        float waveFadeDistance;
        float skirtDepth;
        float maxWaveOffset;
        Ogre::Vector3 cameraLocal;
        Ogre::Vector4 waveDir[4];
        Ogre::Vector4 waveAmp;
        Ogre::Vector4 waveHoriz;
        Ogre::Vector4 wavePhase;

        // Shore (PlanetOcean::updateShoreMap / setShoreSettings)
        Ogre::TextureGpu* shoreMap;
        Ogre::Vector4 shoreParams0; // x = surf wave length (m), y = surf speed (m/s), z = surf height (m), w = wave damping in shallow water
        Ogre::Vector4 shoreParams1; // x = shore foam intensity, y = shoreline foam width (m), z = max distance (m), w = shallow water tint
        Ogre::Vector4 shoreInfo;    // x = texels per cube face, y = max depth (m), zw = unused

    private:
        bool hasCamera;
        bool cameraAboveSea;
        Ogre::Vector3 cameraDirection;
        float horizonAngle;
    };

    // =========================================================================
    //  PlanetOceanCell implementation
    // =========================================================================

    PlanetOceanCell::PlanetOceanCell(PlanetOceanSurface* surface, Ogre::VaoManager* vaoManager, int quads) :
        surface(surface),
        vaoManager(vaoManager),
        face(0),
        s0(-1.0f),
        t0(-1.0f),
        step(0.0f),
        quads(std::max(2, quads)),
        level(0),
        morphEnd(0.0f),
        verticesPerLine(0u)
    {
        // Same strip layout as Ogre::OceanCell::setOrigin: one vertex row has (quads + 1) vertices plus the skirt vertex on both sides,
        // 2 strip vertices per grid vertex + 2 degenerate per row. Rows: quads + 1 plus one skirt row on both sides.
        const Ogre::uint32 verticesPerRow = static_cast<Ogre::uint32>(this->quads) + 3u;
        this->verticesPerLine = verticesPerRow * 2u + 2u;

        Ogre::VertexBufferPackedVec vertexBuffers;
        Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, nullptr, Ogre::OT_TRIANGLE_STRIP);
        vao->setPrimitiveRange(0u, this->verticesPerLine * (verticesPerRow - 1u));
        mVaoPerLod[Ogre::VpNormal].push_back(vao);
        mVaoPerLod[Ogre::VpShadow].push_back(vao);
    }

    PlanetOceanCell::~PlanetOceanCell()
    {
        Ogre::VertexArrayObjectArray::const_iterator itor = mVaoPerLod[Ogre::VpNormal].begin();
        Ogre::VertexArrayObjectArray::const_iterator end = mVaoPerLod[Ogre::VpNormal].end();
        while (itor != end)
        {
            this->vaoManager->destroyVertexArrayObject(*itor++);
        }
        mVaoPerLod[Ogre::VpNormal].clear();
        mVaoPerLod[Ogre::VpShadow].clear();
    }

    void PlanetOceanCell::uploadToGpu(Ogre::uint32* RESTRICT_ALIAS gpuPtr) const
    {
        // Must match the ocean_planet CellData in 500.Structs_piece_vs_piece_ps.any (80 u32)
        const Ogre::VertexArrayObject* vao = mVaoPerLod[Ogre::VpNormal][0];
        const Ogre::Matrix4& world = this->surface->_getParentNodeFullTransform();
        const PlanetOceanSurface* s = this->surface;
        float* RESTRICT_ALIAS floatPtr = (float* RESTRICT_ALIAS)gpuPtr;
        Ogre::int32* RESTRICT_ALIAS intPtr = (Ogre::int32 * RESTRICT_ALIAS) gpuPtr;

        // uint4 numVertsPerLine
        gpuPtr[0] = this->verticesPerLine;
        gpuPtr[1] = 0u;
        gpuPtr[2] = (vao->getPrimitiveCount() / this->verticesPerLine) - 2u;
        const float uvScale = s->uvScale;
        gpuPtr[3] = *reinterpret_cast<const Ogre::uint32*>(&uvScale);

        // int4 patchInfo
        intPtr[4] = this->face;
        intPtr[5] = this->quads;
        intPtr[6] = this->level;
        intPtr[7] = 0;

        // float4 patch
        floatPtr[8] = this->s0;
        floatPtr[9] = this->t0;
        floatPtr[10] = this->step;
        floatPtr[11] = s->radius;

        // float4 worldRow0
        floatPtr[12] = static_cast<float>(world[0][0]);
        floatPtr[13] = static_cast<float>(world[0][1]);
        floatPtr[14] = static_cast<float>(world[0][2]);
        floatPtr[15] = static_cast<float>(world[0][3]);

        // float4 oceanTime (same as the flat ocean)
        floatPtr[16] = s->oceanTime;
        floatPtr[17] = s->waveTimeScale;
        floatPtr[18] = s->waveFrequencyScale;
        floatPtr[19] = std::fabs(s->waveChaos);

        // float4 worldRow1
        floatPtr[20] = static_cast<float>(world[1][0]);
        floatPtr[21] = static_cast<float>(world[1][1]);
        floatPtr[22] = static_cast<float>(world[1][2]);
        floatPtr[23] = static_cast<float>(world[1][3]);

        // float4 worldRow2
        floatPtr[24] = static_cast<float>(world[2][0]);
        floatPtr[25] = static_cast<float>(world[2][1]);
        floatPtr[26] = static_cast<float>(world[2][2]);
        floatPtr[27] = static_cast<float>(world[2][3]);

        // float4 planetParams
        floatPtr[28] = s->wavesHeight;
        floatPtr[29] = s->detailFadeDistance;
        floatPtr[30] = s->skirtDepth;
        floatPtr[31] = s->waveFadeDistance;

        // float4 cameraLocal (w = morph end distance)
        floatPtr[32] = s->cameraLocal.x;
        floatPtr[33] = s->cameraLocal.y;
        floatPtr[34] = s->cameraLocal.z;
        floatPtr[35] = this->morphEnd;

        // float4 waveDir0..3
        for (int i = 0; i < 4; ++i)
        {
            floatPtr[36 + i * 4 + 0] = s->waveDir[i].x;
            floatPtr[36 + i * 4 + 1] = s->waveDir[i].y;
            floatPtr[36 + i * 4 + 2] = s->waveDir[i].z;
            floatPtr[36 + i * 4 + 3] = s->waveDir[i].w;
        }

        // float4 waveAmp, waveHoriz, wavePhase
        for (int i = 0; i < 4; ++i)
        {
            floatPtr[52 + i] = s->waveAmp[i];
            floatPtr[56 + i] = s->waveHoriz[i];
            floatPtr[60 + i] = s->wavePhase[i];
        }

        // float4 shoreParams0, shoreParams1, shoreInfo, reserved
        for (int i = 0; i < 4; ++i)
        {
            floatPtr[64 + i] = s->shoreParams0[i];
            floatPtr[68 + i] = s->shoreParams1[i];
            floatPtr[72 + i] = s->shoreInfo[i];
            floatPtr[76 + i] = 0.0f;
        }
    }

    Ogre::TextureGpu* PlanetOceanCell::getShoreMapTexture(void) const
    {
        return this->surface->shoreMap;
    }

    const Ogre::LightList& PlanetOceanCell::getLights(void) const
    {
        return this->surface->queryLights();
    }

    void PlanetOceanCell::getRenderOperation(Ogre::v1::RenderOperation& op, bool casterPass)
    {
        OGRE_EXCEPT(Ogre::Exception::ERR_NOT_IMPLEMENTED, "PlanetOceanCell does not implement getRenderOperation (wrong render queue mode).", "PlanetOceanCell::getRenderOperation");
    }

    void PlanetOceanCell::getWorldTransforms(Ogre::Matrix4* xform) const
    {
        OGRE_EXCEPT(Ogre::Exception::ERR_NOT_IMPLEMENTED, "PlanetOceanCell does not implement getWorldTransforms (wrong render queue mode).", "PlanetOceanCell::getWorldTransforms");
    }

    bool PlanetOceanCell::getCastsShadows(void) const
    {
        return false;
    }

    // =========================================================================
    //  PlanetOcean::Impl
    //  State added after the planet ocean rework. Lives here and not in PlanetOcean.h, so the class layout
    //  (sizeof) stays the same in NOWA_Engine.dll and in every plugin that creates a PlanetOcean.
    // =========================================================================

    struct PlanetOcean::Impl
    {
        PlanetOceanSurface* surface = nullptr;
        Ogre::HlmsOceanDatablock* datablock = nullptr;
        Ogre::String datablockName;
        Ogre::Vector3 shallowColour = Ogre::Vector3(0.0f, 0.12f, 0.18f);

        // Same defaults as OceanComponent
        float wavesIntensity = 0.8f;
        float wavesScale = 1.6f;
        float waveTimeScale = 2.0f;
        float waveFrequencyScale = 1.0f;
        float waveChaos = 0.0f;
        float detailFadeDistance = 600.0f;

        // Near ocean: quadtree patches around the camera with Gerstner waves (vertex shader)
        bool nearWaves = true;
        float nearQuadSize = 1.0f;
        float waveFadeDistance = 400.0f;
        // Own clock for the wave phases: double, never wraps (the texture time oceanTime wraps at 100000)
        double waveClock = 0.0;
        // Copy of waveClock for the logic thread (getWaveHeightLocal), written once per frame by update (render thread)
        std::atomic<double> publishedWaveClock{0.0};

        // Shore map (baked by the PlanetTerraComponent, see updateShoreMap)
        PlanetOcean::ShoreSettings shoreSettings;
        Ogre::TextureGpu* shoreTexture = nullptr;
        int shoreTexelsPerFace = 0;
        float shoreDeepFill = -5.0f;

        int quadsPerFaceEdge = 0;
        int patchesPerFaceEdge = 0;
        int quadsPerPatch = 0;
    };

    // =========================================================================
    //  Constructor / Destructor
    // =========================================================================

    PlanetOcean::PlanetOcean(const Ogre::String& objectName, Ogre::SceneManager* sceneManager) :
        objectName(objectName),
        sceneManager(sceneManager),
        attachedNode(nullptr),
        oceanItem(nullptr),
        vertexBuffer(nullptr),
        impl(new Impl()),
        reservedFloat(0.0f),
        vertexCount(0u),
        indexCount(0u),
        oceanTime(0.0f),
        waveAmplitudeScale(1.0f),
        radius(52.0f),
        segmentsH(32),
        segmentsV(32)
    {
        // Wave 0 -- primary long swell
        this->waves[0].directionAngle = 0.0f;
        this->waves[0].amplitude = 0.08f;
        this->waves[0].frequency = 2.0f;
        this->waves[0].speed = 0.3f;
        this->waves[0].steepness = 0.5f;

        // Wave 1 -- secondary cross swell
        this->waves[1].directionAngle = 1.2f;
        this->waves[1].amplitude = 0.05f;
        this->waves[1].frequency = 3.0f;
        this->waves[1].speed = 0.2f;
        this->waves[1].steepness = 0.4f;

        // Wave 2 -- short chop
        this->waves[2].directionAngle = 2.7f;
        this->waves[2].amplitude = 0.03f;
        this->waves[2].frequency = 5.0f;
        this->waves[2].speed = 0.4f;
        this->waves[2].steepness = 0.3f;

        // Wave 3 -- fine ripple
        this->waves[3].directionAngle = 4.3f;
        this->waves[3].amplitude = 0.02f;
        this->waves[3].frequency = 8.0f;
        this->waves[3].speed = 0.6f;
        this->waves[3].steepness = 0.2f;
    }

    PlanetOcean::~PlanetOcean()
    {
        this->destroy();

        delete this->impl;
        this->impl = nullptr;
    }

    // =========================================================================
    //  Lifecycle
    // =========================================================================

    bool PlanetOcean::create(float radius, int segmentsH, int segmentsV, Ogre::SceneNode* attachNode, const Ogre::String& datablockName)
    {
        if (nullptr == attachNode)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetOcean] No scene node for '" + this->objectName + "'.");
            return false;
        }

        // A second create() replaces the first one
        this->destroy();

        this->radius = radius;
        this->attachedNode = attachNode;

        Ogre::HlmsOcean* hlmsOcean = dynamic_cast<Ogre::HlmsOcean*>(Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_USER1));
        if (nullptr == hlmsOcean)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetOcean] HlmsOcean (HLMS_USER1) is not registered, cannot create '" + this->objectName + "'.");
            return false;
        }

        // Load the wave textures now, outside of rendering (like OceanComponent: lazy loading in fillBuffersFor -> "Don't advanceFrame while mapped!")
        hlmsOcean->ensureOceanTexturesLoaded();

        this->computeEffectiveSegments(segmentsH, segmentsV);

        // Same render queue as OceanComponent (Terra queue, not 0: WorkspaceBackgroundComponent paints over queue 0-1).
        // Memory manager like the planet node, all objects at one node must have the same static state.
        const Ogre::SceneMemoryMgrTypes memoryType = true == attachNode->isStatic() ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC;
        this->impl->surface = new PlanetOceanSurface(Ogre::Id::generateNewId<Ogre::MovableObject>(), &this->sceneManager->_getEntityMemoryManager(memoryType), this->sceneManager, NOWA::RENDER_QUEUE_TERRA);
        this->impl->surface->setName(this->objectName + "_PlanetOceanSurface");
        this->impl->surface->setCastShadows(false);
        // Visible from orbit, never culled by distance
        this->impl->surface->setRenderingDistance(std::numeric_limits<float>::max());

        Ogre::VaoManager* vaoManager = this->sceneManager->getDestinationRenderSystem()->getVaoManager();
        this->impl->surface->buildCells(vaoManager, this->radius, this->impl->patchesPerFaceEdge, this->impl->quadsPerPatch);

        this->pushSurfaceParams();
        this->createOceanDatablock(datablockName);
        this->pushShoreParams();

        this->attachedNode->attachObject(this->impl->surface);

        std::vector<PlanetOcean*>& registry = planetOceanRegistry();
        if (std::find(registry.begin(), registry.end(), this) == registry.end())
        {
            registry.push_back(this);
        }

        const size_t verticesPerPatch = static_cast<size_t>(this->impl->quadsPerPatch + 3) * static_cast<size_t>(this->impl->quadsPerPatch + 3);
        this->vertexCount = this->impl->surface->roots.size() * verticesPerPatch;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[PlanetOcean] Created HlmsOcean planet ocean '" + this->objectName + "' radius=" + Ogre::StringConverter::toString(this->radius) + " quadsPerFaceEdge=" + Ogre::StringConverter::toString(this->impl->quadsPerFaceEdge) +
                " root patches=" + Ogre::StringConverter::toString(static_cast<unsigned int>(this->impl->surface->roots.size())) + " (requested " + Ogre::StringConverter::toString(segmentsH) + "x" + Ogre::StringConverter::toString(segmentsV) + ")" +
                " verts=" + Ogre::StringConverter::toString(static_cast<unsigned int>(this->vertexCount)));
        return true;
    }

    void PlanetOcean::destroy()
    {
        if (nullptr == this->impl)
        {
            return;
        }

        std::vector<PlanetOcean*>& registry = planetOceanRegistry();
        registry.erase(std::remove(registry.begin(), registry.end(), this), registry.end());

        if (nullptr != this->impl->surface)
        {
            if (nullptr != this->impl->surface->getParentSceneNode())
            {
                this->impl->surface->getParentSceneNode()->detachObject(this->impl->surface);
            }
            delete this->impl->surface;
            this->impl->surface = nullptr;
        }

        // The patches are gone, so nothing references the datablock and the shore map anymore.
        this->destroyOceanDatablock();
        this->destroyShoreMapTexture();
        this->vertexCount = 0u;
    }

    void PlanetOcean::update(float deltaTime)
    {
        // Same time handling as Ogre::Ocean::update
        this->oceanTime += deltaTime * this->impl->waveTimeScale;
        if (this->oceanTime > 100000.0f)
        {
            this->oceanTime -= 100000.0f;
        }

        if (nullptr == this->impl->surface)
        {
            return;
        }

        this->impl->surface->oceanTime = this->oceanTime;

        // Near ocean waves: phases on the CPU in double precision (no float precision loss, no jump when oceanTime wraps).
        // Wave Time Scale 2 (default) = real time.
        this->impl->waveClock += static_cast<double>(deltaTime) * static_cast<double>(this->impl->waveTimeScale) * 0.5;
        this->impl->publishedWaveClock.store(this->impl->waveClock, std::memory_order_relaxed);
        this->updateWaveParams();

        // Quadtree around the camera, patches behind the planet horizon are not drawn
        Ogre::Camera* camera = nullptr;
        if (nullptr != AppStateManager::getSingletonPtr() && nullptr != AppStateManager::getSingletonPtr()->getCameraManager())
        {
            camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        }

        if (nullptr == camera || nullptr == this->attachedNode)
        {
            this->impl->surface->showAllCells();
            return;
        }

        const Ogre::Vector3 cameraLocal = this->attachedNode->_getFullTransform().inverseAffine() * camera->getDerivedPosition();
        this->impl->surface->updateCells(cameraLocal);
    }

    void PlanetOcean::computeWave(int index, double waveClock, Ogre::Vector4& outDirection, float& outAmplitude, float& outHorizontal, float& outPhase) const
    {
        const WaveParams& wave = this->waves[static_cast<size_t>(index)];

        const float waveLength = kWaveLengthBase / std::max(wave.frequency, 0.01f);
        const float waveNumber = Ogre::Math::TWO_PI / waveLength;
        const float amplitude = true == this->impl->nearWaves ? std::max(0.0f, wave.amplitude * this->waveAmplitudeScale) : 0.0f;
        // Gerstner: horizontal amplitude = steepness * amplitude, limited so the sum of k * horizontal stays <= 1 (no loops)
        const float horizontal = amplitude > 0.0f ? std::min(Ogre::Math::Clamp(wave.steepness, 0.0f, 1.0f) * amplitude, 0.25f / waveNumber) : 0.0f;
        // Speed = multiplier of the natural deep water wave speed (omega = sqrt(g * k))
        const double omega = static_cast<double>(wave.speed) * std::sqrt(9.81 * static_cast<double>(waveNumber));
        const float phase = static_cast<float>(std::fmod(omega * waveClock, 2.0 * 3.14159265358979323846));

        // Direction angle -> 3D direction (planet-local). The waves travel towards this direction and fade out near its poles.
        const float angle = wave.directionAngle;
        Ogre::Vector3 direction(std::cos(angle), 0.3f * std::sin(angle * 2.3f + 1.0f), std::sin(angle));
        direction.normalise();

        outDirection = Ogre::Vector4(direction.x, direction.y, direction.z, waveNumber);
        outAmplitude = amplitude;
        outHorizontal = horizontal;
        outPhase = phase;
    }

    float PlanetOcean::getWaveHeightLocal(const Ogre::Vector3& directionLocal, Ogre::Vector3* outNormalLocal) const
    {
        Ogre::Vector3 target = directionLocal;
        if (target.squaredLength() < 1e-12f)
        {
            if (nullptr != outNormalLocal)
            {
                *outNormalLocal = Ogre::Vector3::UNIT_Y;
            }
            return 0.0f;
        }
        target.normalise();

        if (nullptr != outNormalLocal)
        {
            *outNormalLocal = target;
        }
        if (false == this->impl->nearWaves || this->waves.size() < 4u)
        {
            return 0.0f;
        }

        // Same wave data as the shader at the current wave clock
        const double waveClock = this->impl->publishedWaveClock.load(std::memory_order_relaxed);
        Ogre::Vector4 waveDirection[4];
        float waveAmplitude[4];
        float waveHorizontal[4];
        float wavePhase[4];
        for (int i = 0; i < 4; ++i)
        {
            this->computeWave(i, waveClock, waveDirection[i], waveAmplitude[i], waveHorizontal[i], wavePhase[i]);
        }

        const float radius = this->radius;

        // planetGerstnerWave without the distance fade (that one only depends on the camera): offset of the undisplaced point 'dir'
        auto waveOffset = [&](const Ogre::Vector3& dir, Ogre::Vector3* outNormal) -> Ogre::Vector3
        {
            Ogre::Vector3 offset = Ogre::Vector3::ZERO;
            Ogre::Vector3 slope = Ogre::Vector3::ZERO;
            float compression = 0.0f;
            for (int i = 0; i < 4; ++i)
            {
                if (waveAmplitude[i] <= 0.0f)
                {
                    continue;
                }
                const Ogre::Vector3 waveDir(waveDirection[i].x, waveDirection[i].y, waveDirection[i].z);
                const float waveNumber = waveDirection[i].w;
                const Ogre::Vector3 tangentRaw = waveDir - dir * waveDir.dotProduct(dir);
                const float tangentLength = tangentRaw.length();
                const Ogre::Vector3 tangent = tangentRaw / std::max(tangentLength, 0.0001f);
                // Pole fade like planetWaveFade (smoothstep 0.05 .. 0.3)
                const float poleT = Ogre::Math::Clamp((tangentLength - 0.05f) / 0.25f, 0.0f, 1.0f);
                const float fade = poleT * poleT * (3.0f - 2.0f * poleT);
                const float theta = waveNumber * waveDir.dotProduct(dir) * radius - wavePhase[i];
                const float s = std::sin(theta);
                const float c = std::cos(theta);
                offset += tangent * (waveHorizontal[i] * fade * c) + dir * (waveAmplitude[i] * fade * s);
                if (nullptr != outNormal)
                {
                    const float waveFactor = waveNumber * tangentLength * fade;
                    slope += tangent * (waveAmplitude[i] * waveFactor * c);
                    compression += waveHorizontal[i] * waveFactor * s;
                }
            }
            if (nullptr != outNormal)
            {
                Ogre::Vector3 normal = dir * (1.0f - compression) - slope;
                *outNormal = normal.squaredLength() > 1e-12f ? normal.normalisedCopy() : dir;
            }
            return offset;
        };

        // The waves also move the water sideways: find the undisplaced point whose displaced position lies in the target direction
        Ogre::Vector3 source = target;
        for (int iteration = 0; iteration < 4; ++iteration)
        {
            Ogre::Vector3 displaced = source * radius + waveOffset(source, nullptr);
            displaced.normalise();
            source += target - displaced;
            source.normalise();
        }

        Ogre::Vector3 normal = target;
        const Ogre::Vector3 surfacePoint = source * radius + waveOffset(source, &normal);
        if (nullptr != outNormalLocal)
        {
            *outNormalLocal = normal;
        }
        return surfacePoint.length() - radius;
    }

    void PlanetOcean::updateWaveParams()
    {
        PlanetOceanSurface* surface = this->impl->surface;
        if (nullptr == surface)
        {
            return;
        }

        float maxOffset = 0.0f;
        for (int i = 0; i < 4; ++i)
        {
            Ogre::Vector4 direction;
            float amplitude = 0.0f;
            float horizontal = 0.0f;
            float phase = 0.0f;
            this->computeWave(i, this->impl->waveClock, direction, amplitude, horizontal, phase);

            surface->waveDir[i] = direction;
            surface->waveAmp[i] = amplitude;
            surface->waveHoriz[i] = horizontal;
            surface->wavePhase[i] = phase;

            maxOffset += amplitude + horizontal;
        }

        const float boundsMargin = PlanetOceanSurface::kBoundsMargin;
        surface->maxWaveOffset = std::min(maxOffset, boundsMargin);
        surface->skirtDepth = 1.0f + maxOffset * 2.0f;
        surface->nearWaves = this->impl->nearWaves;
        surface->nearQuadSize = std::max(this->impl->nearQuadSize, 0.1f);
        surface->waveFadeDistance = std::max(this->impl->waveFadeDistance, 1.0f);
    }

    // =========================================================================
    //  Material
    // =========================================================================

    void PlanetOcean::createOceanDatablock(const Ogre::String& sourceName)
    {
        if (nullptr == this->impl->surface)
        {
            return;
        }

        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
        Ogre::HlmsOcean* hlmsOcean = dynamic_cast<Ogre::HlmsOcean*>(hlmsManager->getHlms(Ogre::HLMS_USER1));
        if (nullptr == hlmsOcean)
        {
            return;
        }

        // Globally unique name, because destroyed datablock names can still be pending in Ogre.
        static Ogre::uint32 s_oceanDatablockId = 0u;
        ++s_oceanDatablockId;
        const Ogre::String newName = this->objectName + "_PlanetOceanDb_" + Ogre::StringConverter::toString(s_oceanDatablockId);

        Ogre::HlmsOceanDatablock* newDatablock = nullptr;

        Ogre::HlmsDatablock* sourceDatablock = false == sourceName.empty() ? hlmsManager->getDatablockNoDefault(sourceName) : nullptr;
        if (nullptr != sourceDatablock && sourceDatablock->getCreator() == hlmsOcean)
        {
            // An ocean datablock (e.g. from a *.material.json): this ocean works on its own copy
            newDatablock = static_cast<Ogre::HlmsOceanDatablock*>(sourceDatablock->clone(newName));
        }
        else
        {
            // Old PBS datablock name or none: new ocean datablock with OceanComponent-like defaults. Culling like the flat ocean,
            // the patches have the same winding (front face = outwards).
            Ogre::HlmsMacroblock macroblock;
            macroblock.mCullMode = Ogre::CULL_CLOCKWISE;
            newDatablock = static_cast<Ogre::HlmsOceanDatablock*>(hlmsOcean->createDatablock(newName, newName, macroblock, Ogre::HlmsBlendblock(), Ogre::HlmsParamVec()));

            newDatablock->setReflectionStrength(1.0f);
            newDatablock->setBaseRoughness(0.01f);
            newDatablock->setFoamRoughness(0.5f);
            newDatablock->setAmbientReduction(0.5f);
            // The planet colours are albedo values (e.g. deep 0 0.03 0.07), not boosted like the OceanComponent defaults (Diffuse Scale 0.01)
            newDatablock->setDiffuseScale(1.0f);
            newDatablock->setFoamIntensity(1.0f);
            newDatablock->setDeepColour(Ogre::Vector3(0.0f, 0.03f, 0.07f));
            newDatablock->setShallowColour(this->impl->shallowColour);
        }

        if (nullptr == newDatablock)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetOcean] Could not create the ocean datablock for '" + this->objectName + "'.");
            return;
        }

        this->impl->surface->setCellDatablock(newDatablock);

        // The old datablock is not used by the patches anymore
        this->destroyOceanDatablock();
        this->impl->datablock = newDatablock;
        this->impl->datablockName = newName;

        // Culling (double sided with surf) for the new datablock
        this->pushShoreParams();
    }

    void PlanetOcean::destroyOceanDatablock()
    {
        if (true == this->impl->datablockName.empty())
        {
            this->impl->datablock = nullptr;
            return;
        }

        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
        Ogre::HlmsDatablock* datablock = hlmsManager->getDatablockNoDefault(this->impl->datablockName);
        if (nullptr != datablock)
        {
            datablock->getCreator()->destroyDatablock(this->impl->datablockName);
        }
        this->impl->datablock = nullptr;
        this->impl->datablockName.clear();
    }

    void PlanetOcean::setDatablockByName(const Ogre::String& name)
    {
        if (nullptr == this->impl->surface || true == name.empty())
        {
            return;
        }

        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
        Ogre::HlmsDatablock* sourceDatablock = hlmsManager->getDatablockNoDefault(name);
        if (nullptr == sourceDatablock || sourceDatablock->getCreator() != hlmsManager->getHlms(Ogre::HLMS_USER1))
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[PlanetOcean] Datablock '" + name + "' is no HlmsOcean datablock, '" + this->objectName + "' keeps its ocean datablock.");
            return;
        }

        this->createOceanDatablock(name);
    }

    Ogre::HlmsOceanDatablock* PlanetOcean::getOceanDatablock() const
    {
        return this->impl->datablock;
    }

    void PlanetOcean::setOceanBrdf(Ogre::uint32 brdf)
    {
        if (nullptr != this->impl->datablock)
        {
            this->impl->datablock->setBrdf(static_cast<Ogre::OceanBrdf::OceanBrdf>(brdf));
        }
    }

    void PlanetOcean::setOceanWavesScale(float scale)
    {
        if (nullptr != this->impl->datablock)
        {
            this->impl->datablock->setWavesScale(scale);
        }
    }

    void PlanetOcean::setOceanReflectionStrength(float strength)
    {
        if (nullptr != this->impl->datablock)
        {
            this->impl->datablock->setReflectionStrength(strength);
        }
    }

    void PlanetOcean::setOceanFoamRoughness(float roughness)
    {
        if (nullptr != this->impl->datablock)
        {
            this->impl->datablock->setFoamRoughness(roughness);
        }
    }

    void PlanetOcean::setOceanAmbientReduction(float reduction)
    {
        if (nullptr != this->impl->datablock)
        {
            this->impl->datablock->setAmbientReduction(reduction);
        }
    }

    void PlanetOcean::setOceanDiffuseScale(float scale)
    {
        if (nullptr != this->impl->datablock)
        {
            this->impl->datablock->setDiffuseScale(scale);
        }
    }

    void PlanetOcean::setOceanFoamIntensity(float intensity)
    {
        if (nullptr != this->impl->datablock)
        {
            this->impl->datablock->setFoamIntensity(intensity);
        }
    }

    void PlanetOcean::setDeepColour(const Ogre::Vector3& colour)
    {
        if (nullptr != this->impl->datablock)
        {
            this->impl->datablock->setDeepColour(colour);
        }
    }

    void PlanetOcean::setShallowColour(const Ogre::Vector3& colour)
    {
        this->impl->shallowColour = colour;
        if (nullptr != this->impl->datablock)
        {
            this->impl->datablock->setShallowColour(colour);
        }
    }

    void PlanetOcean::setRoughness(float roughness)
    {
        if (nullptr != this->impl->datablock)
        {
            this->impl->datablock->setBaseRoughness(roughness);
        }
    }

    void PlanetOcean::setTransparency(float transparency)
    {
        if (nullptr != this->impl->datablock)
        {
            this->impl->datablock->setTransparency(transparency);
        }
    }

    void PlanetOcean::setReflectionTextureName(const Ogre::String& cubemapName)
    {
        if (nullptr == this->impl->datablock || true == cubemapName.empty())
        {
            return;
        }

        Ogre::HlmsOcean* hlmsOcean = dynamic_cast<Ogre::HlmsOcean*>(Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_USER1));
        if (nullptr != hlmsOcean)
        {
            hlmsOcean->setDatablockEnvReflection(this->impl->datablock, cubemapName);
        }
    }

    // =========================================================================
    //  HlmsOcean wave look
    // =========================================================================

    void PlanetOcean::pushSurfaceParams()
    {
        PlanetOceanSurface* surface = this->impl->surface;
        if (nullptr == surface)
        {
            return;
        }

        // Same conversions as Ogre::Ocean: uv scale = 1 / waves scale, cell scale.y = intensity * 0.9 + 0.1
        surface->uvScale = 1.0f / std::max(this->impl->wavesScale, 0.0001f);
        surface->wavesHeight = std::max(this->impl->wavesIntensity, 0.001f) * 0.9f + 0.1f;
        surface->waveTimeScale = this->impl->waveTimeScale;
        surface->waveFrequencyScale = this->impl->waveFrequencyScale;
        surface->waveChaos = this->impl->waveChaos;
        surface->detailFadeDistance = this->impl->detailFadeDistance;
        surface->oceanTime = this->oceanTime;
        this->updateWaveParams();
    }

    void PlanetOcean::setWavesIntensity(float intensity)
    {
        this->impl->wavesIntensity = std::max(intensity, 0.001f);
        this->pushSurfaceParams();
    }

    float PlanetOcean::getWavesIntensity() const
    {
        return this->impl->wavesIntensity;
    }

    void PlanetOcean::setWavesScale(float scale)
    {
        this->impl->wavesScale = std::max(scale, 0.0001f);
        this->pushSurfaceParams();
    }

    float PlanetOcean::getWavesScale() const
    {
        return this->impl->wavesScale;
    }

    void PlanetOcean::setWaveTimeScale(float timeScale)
    {
        this->impl->waveTimeScale = timeScale;
        this->pushSurfaceParams();
    }

    float PlanetOcean::getWaveTimeScale() const
    {
        return this->impl->waveTimeScale;
    }

    void PlanetOcean::setWaveFrequencyScale(float frequencyScale)
    {
        this->impl->waveFrequencyScale = frequencyScale;
        this->pushSurfaceParams();
    }

    float PlanetOcean::getWaveFrequencyScale() const
    {
        return this->impl->waveFrequencyScale;
    }

    void PlanetOcean::setWaveChaos(float chaos)
    {
        this->impl->waveChaos = chaos;
        this->pushSurfaceParams();
    }

    float PlanetOcean::getWaveChaos() const
    {
        return this->impl->waveChaos;
    }

    void PlanetOcean::setDetailFadeDistance(float distance)
    {
        this->impl->detailFadeDistance = std::max(distance, 1.0f);
        this->pushSurfaceParams();
    }

    float PlanetOcean::getDetailFadeDistance() const
    {
        return this->impl->detailFadeDistance;
    }

    void PlanetOcean::setNearWavesEnabled(bool enabled)
    {
        this->impl->nearWaves = enabled;
        this->pushSurfaceParams();
    }

    bool PlanetOcean::getNearWavesEnabled() const
    {
        return this->impl->nearWaves;
    }

    void PlanetOcean::setNearQuadSize(float size)
    {
        this->impl->nearQuadSize = std::max(size, 0.1f);
        this->pushSurfaceParams();
    }

    float PlanetOcean::getNearQuadSize() const
    {
        return this->impl->nearQuadSize;
    }

    void PlanetOcean::setWaveFadeDistance(float distance)
    {
        this->impl->waveFadeDistance = std::max(distance, 1.0f);
        this->pushSurfaceParams();
    }

    float PlanetOcean::getWaveFadeDistance() const
    {
        return this->impl->waveFadeDistance;
    }

    // =========================================================================
    //  Shore (surf, foam, shallow water)
    // =========================================================================

    PlanetOcean* PlanetOcean::getForSceneNode(const Ogre::SceneNode* sceneNode)
    {
        if (nullptr == sceneNode)
        {
            return nullptr;
        }
        for (PlanetOcean* ocean : planetOceanRegistry())
        {
            if (ocean->attachedNode == sceneNode)
            {
                return ocean;
            }
        }
        return nullptr;
    }

    void PlanetOcean::destroyShoreMapTexture()
    {
        // surface->shoreMap is updated in pushShoreParams (it compares the old pointer to flush the patch hashes)
        if (nullptr != this->impl->shoreTexture)
        {
            Ogre::TextureGpuManager* textureManager = this->sceneManager->getDestinationRenderSystem()->getTextureGpuManager();
            textureManager->destroyTexture(this->impl->shoreTexture);
            this->impl->shoreTexture = nullptr;
        }
        this->impl->shoreTexelsPerFace = 0;
    }

    void PlanetOcean::updateShoreMap(int texelsPerFace, float deepFill, const std::vector<ShoreTilePtr>& tiles, size_t firstNewTile, bool recreate)
    {
        if (nullptr == this->impl->surface || texelsPerFace < 32)
        {
            return;
        }

        Ogre::TextureGpuManager* textureManager = this->sceneManager->getDestinationRenderSystem()->getTextureGpuManager();
        const Ogre::uint32 atlasWidth = static_cast<Ogre::uint32>(texelsPerFace) * 3u;
        const Ogre::uint32 atlasHeight = static_cast<Ogre::uint32>(texelsPerFace) * 2u;

        const bool create = nullptr == this->impl->shoreTexture || this->impl->shoreTexelsPerFace != texelsPerFace || true == recreate || this->impl->shoreDeepFill != deepFill;

        if (true == create)
        {
            this->destroyShoreMapTexture();

            // Attention: destroyTexture removes the name only at the end of the frame, so every texture gets a never used name
            static Ogre::uint32 s_shoreMapId = 0u;
            ++s_shoreMapId;
            const Ogre::String textureName = this->objectName + "_PlanetOceanShoreMap_" + Ogre::StringConverter::toString(s_shoreMapId);

            Ogre::TextureGpu* texture = textureManager->createTexture(textureName, Ogre::GpuPageOutStrategy::Discard, 0u, Ogre::TextureTypes::Type2D);
            texture->setResolution(atlasWidth, atlasHeight);
            texture->setNumMipmaps(1u);
            texture->setPixelFormat(Ogre::PFG_R16_FLOAT);
            texture->_transitionTo(Ogre::GpuResidency::Resident, static_cast<Ogre::uint8*>(nullptr));
            texture->_setNextResidencyStatus(Ogre::GpuResidency::Resident);

            // Whole atlas at once: open sea everywhere, then all tiles
            std::vector<Ogre::uint16> atlas(static_cast<size_t>(atlasWidth) * static_cast<size_t>(atlasHeight), Ogre::Bitwise::floatToHalf(deepFill));
            for (const ShoreTilePtr& tile : tiles)
            {
                if (nullptr == tile || tile->face < 0 || tile->face > 5 || tile->size <= 0 || tile->heights.size() < static_cast<size_t>(tile->size) * static_cast<size_t>(tile->size))
                {
                    continue;
                }
                const Ogre::uint32 originX = static_cast<Ogre::uint32>(tile->face % 3) * static_cast<Ogre::uint32>(texelsPerFace) + static_cast<Ogre::uint32>(tile->x0);
                const Ogre::uint32 originY = static_cast<Ogre::uint32>(tile->face / 3) * static_cast<Ogre::uint32>(texelsPerFace) + static_cast<Ogre::uint32>(tile->y0);
                if (originX + tile->size > atlasWidth || originY + tile->size > atlasHeight)
                {
                    continue;
                }
                for (int y = 0; y < tile->size; ++y)
                {
                    memcpy(&atlas[static_cast<size_t>(originY + y) * atlasWidth + originX], &tile->heights[static_cast<size_t>(y) * static_cast<size_t>(tile->size)], static_cast<size_t>(tile->size) * sizeof(Ogre::uint16));
                }
            }

            Ogre::StagingTexture* stagingTexture = textureManager->getStagingTexture(atlasWidth, atlasHeight, 1u, 1u, Ogre::PFG_R16_FLOAT);
            stagingTexture->startMapRegion();
            Ogre::TextureBox textureBox = stagingTexture->mapRegion(atlasWidth, atlasHeight, 1u, 1u, Ogre::PFG_R16_FLOAT);
            for (Ogre::uint32 y = 0u; y < atlasHeight; ++y)
            {
                memcpy(textureBox.at(0u, y, 0u), &atlas[static_cast<size_t>(y) * atlasWidth], static_cast<size_t>(atlasWidth) * sizeof(Ogre::uint16));
            }
            stagingTexture->stopMapRegion();
            stagingTexture->upload(textureBox, texture, 0u, nullptr, nullptr, false);
            textureManager->removeStagingTexture(stagingTexture);
            texture->notifyDataIsReady();

            this->impl->shoreTexture = texture;
            this->impl->shoreTexelsPerFace = texelsPerFace;
            this->impl->shoreDeepFill = deepFill;
            this->pushShoreParams();
            return;
        }

        // Only the new tiles
        for (size_t i = firstNewTile; i < tiles.size(); ++i)
        {
            const ShoreTilePtr& tile = tiles[i];
            if (nullptr == tile || tile->face < 0 || tile->face > 5 || tile->size <= 0 || tile->heights.size() < static_cast<size_t>(tile->size) * static_cast<size_t>(tile->size))
            {
                continue;
            }
            const Ogre::uint32 size = static_cast<Ogre::uint32>(tile->size);
            const Ogre::uint32 originX = static_cast<Ogre::uint32>(tile->face % 3) * static_cast<Ogre::uint32>(texelsPerFace) + static_cast<Ogre::uint32>(tile->x0);
            const Ogre::uint32 originY = static_cast<Ogre::uint32>(tile->face / 3) * static_cast<Ogre::uint32>(texelsPerFace) + static_cast<Ogre::uint32>(tile->y0);
            if (originX + size > atlasWidth || originY + size > atlasHeight)
            {
                continue;
            }

            Ogre::StagingTexture* stagingTexture = textureManager->getStagingTexture(size, size, 1u, 1u, Ogre::PFG_R16_FLOAT);
            stagingTexture->startMapRegion();
            Ogre::TextureBox textureBox = stagingTexture->mapRegion(size, size, 1u, 1u, Ogre::PFG_R16_FLOAT);
            for (Ogre::uint32 y = 0u; y < size; ++y)
            {
                memcpy(textureBox.at(0u, y, 0u), &tile->heights[static_cast<size_t>(y) * size], static_cast<size_t>(size) * sizeof(Ogre::uint16));
            }
            stagingTexture->stopMapRegion();

            Ogre::TextureBox destinationBox(size, size, 1u, 1u, 2u, size * 2u, static_cast<size_t>(size) * size * 2u);
            destinationBox.x = originX;
            destinationBox.y = originY;
            stagingTexture->upload(textureBox, this->impl->shoreTexture, 0u, nullptr, &destinationBox, false);
            textureManager->removeStagingTexture(stagingTexture);
        }
    }

    void PlanetOcean::clearShoreMap()
    {
        if (nullptr == this->impl->shoreTexture)
        {
            return;
        }
        this->destroyShoreMapTexture();
        this->pushShoreParams();
    }

    bool PlanetOcean::hasShoreMap() const
    {
        return nullptr != this->impl->shoreTexture;
    }

    void PlanetOcean::setShoreSettings(const ShoreSettings& settings)
    {
        this->impl->shoreSettings = settings;
        this->pushShoreParams();
    }

    const PlanetOcean::ShoreSettings& PlanetOcean::getShoreSettings() const
    {
        return this->impl->shoreSettings;
    }

    void PlanetOcean::pushShoreParams()
    {
        PlanetOceanSurface* surface = this->impl->surface;
        if (nullptr == surface)
        {
            return;
        }

        const ShoreSettings& settings = this->impl->shoreSettings;
        surface->shoreParams0 = Ogre::Vector4(std::max(settings.surfWaveLength, 0.5f), settings.surfSpeed, true == settings.shoreWaves ? std::max(settings.surfHeight, 0.0f) : 0.0f, Ogre::Math::Clamp(settings.waveDamping, 0.0f, 1.0f));
        surface->shoreParams1 = Ogre::Vector4(settings.foamIntensity, std::max(settings.foamWidth, 0.01f), std::max(settings.maxDistance, 1.0f), settings.shallowTint);
        surface->shoreInfo = Ogre::Vector4(static_cast<float>(this->impl->shoreTexelsPerFace), std::max(settings.maxDepth, 0.1f), 0.0f, 0.0f);

        // The shader property "ocean_shore_map" depends on whether the patches have a shore map (HlmsOcean::calculateHashForPreCreate),
        // so the patches get a new hash when the map appears or disappears (like Ogre::Ocean::flushCellDatablock).
        Ogre::TextureGpu* newShoreMap = this->impl->shoreTexture;
        const bool shoreMapChanged = surface->shoreMap != newShoreMap;
        surface->shoreMap = newShoreMap;

        Ogre::HlmsOceanDatablock* datablock = this->impl->datablock;
        if (nullptr == datablock)
        {
            return;
        }

        // Double sided while there is surf: the overhanging lip shows its back faces (like OceanComponent with Shore Waves)
        const bool doubleSided = nullptr != newShoreMap && true == settings.shoreWaves && settings.surfHeight > 0.0f;
        Ogre::HlmsMacroblock macroblock = *datablock->getMacroblock();
        const Ogre::CullingMode cullMode = true == doubleSided ? Ogre::CULL_NONE : Ogre::CULL_CLOCKWISE;
        if (macroblock.mCullMode != cullMode)
        {
            macroblock.mCullMode = cullMode;
            datablock->setMacroblock(macroblock);
        }

        if (true == shoreMapChanged)
        {
            Ogre::HlmsOcean* hlmsOcean = static_cast<Ogre::HlmsOcean*>(datablock->getCreator());
            hlmsOcean->flushOceanDatablock(datablock);
        }
    }

    // =========================================================================
    //  Wave configuration (near ocean)
    // =========================================================================

    void PlanetOcean::setDynamic(bool dynamic)
    {
        if (nullptr != this->impl->surface)
        {
            this->impl->surface->setStatic(!dynamic);
        }
    }

    void PlanetOcean::setWave(int index, const WaveParams& params)
    {
        if (index < 0 || index >= static_cast<int>(this->waves.size()))
        {
            return;
        }
        this->waves[static_cast<size_t>(index)] = params;
    }

    PlanetOcean::WaveParams PlanetOcean::getWave(int index) const
    {
        WaveParams defaults;
        defaults.directionAngle = 0.0f;
        defaults.amplitude = 0.0f;
        defaults.frequency = 2.0f;
        defaults.speed = 0.3f;
        defaults.steepness = 0.5f;

        if (index < 0 || index >= static_cast<int>(this->waves.size()))
        {
            return defaults;
        }
        return this->waves[static_cast<size_t>(index)];
    }

    int PlanetOcean::getWaveCount()
    {
        return 4;
    }

    void PlanetOcean::setWaveAmplitudeScale(float scale)
    {
        this->waveAmplitudeScale = scale;
    }

    float PlanetOcean::getWaveAmplitudeScale() const
    {
        return this->waveAmplitudeScale;
    }

    // =========================================================================
    //  Accessors
    // =========================================================================

    Ogre::Item* PlanetOcean::getItem() const
    {
        return nullptr;
    }

    Ogre::MovableObject* PlanetOcean::getMovableObject() const
    {
        return this->impl->surface;
    }

    Ogre::SceneNode* PlanetOcean::getAttachedNode() const
    {
        return this->attachedNode;
    }

    Ogre::SceneManager* PlanetOcean::getSceneManager() const
    {
        return this->sceneManager;
    }

    float PlanetOcean::getRadius() const
    {
        return this->radius;
    }

    float PlanetOcean::getOceanTime() const
    {
        return this->oceanTime;
    }

    int PlanetOcean::getEffectiveSegmentsH() const
    {
        return this->segmentsH;
    }

    int PlanetOcean::getEffectiveSegmentsV() const
    {
        return this->segmentsV;
    }

    // =========================================================================
    //  Resolution
    // =========================================================================

    void PlanetOcean::computeEffectiveSegments(int requestedH, int requestedV)
    {
        // The old attributes count segments around the equator (H) and pole to pole (V). One cube face spans a quarter of the equator.
        int quadsPerFaceEdge = std::max(kMinQuadsPerFaceEdge, std::max((requestedH + 3) / 4, (requestedV + 1) / 2));

        if (this->radius > kMaxSag)
        {
            // Chord sag of a quad with the angular size a: its centre lies about a / sqrt(2) away from the corners,
            // sag = R * (1 - cos(a / sqrt(2))) <= MaxSag.
            const float maxQuadAngle = std::acos(1.0f - kMaxSag / this->radius) * Ogre::Math::Sqrt(2.0f);
            if (maxQuadAngle > 0.0f)
            {
                // Equal-angle cube face: 90 degrees per face edge
                const int needed = static_cast<int>(std::ceil(Ogre::Math::HALF_PI / maxQuadAngle));
                quadsPerFaceEdge = std::max(quadsPerFaceEdge, needed);
            }
        }

        quadsPerFaceEdge = std::min(quadsPerFaceEdge, kMaxQuadsPerFaceEdge);

        const int patchesPerFaceEdge = std::max(1, (quadsPerFaceEdge + kTargetQuadsPerPatch - 1) / kTargetQuadsPerPatch);
        int quadsPerPatch = std::max(4, (quadsPerFaceEdge + patchesPerFaceEdge - 1) / patchesPerFaceEdge);
        // Even, the morph moves every odd vertex onto the coarser grid
        quadsPerPatch += quadsPerPatch & 1;

        this->impl->patchesPerFaceEdge = patchesPerFaceEdge;
        this->impl->quadsPerPatch = quadsPerPatch;
        this->impl->quadsPerFaceEdge = patchesPerFaceEdge * quadsPerPatch;

        this->segmentsH = this->impl->quadsPerFaceEdge * 4;
        this->segmentsV = this->impl->quadsPerFaceEdge * 2;
    }

} // namespace NOWA
