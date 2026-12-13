#include "NOWAPrecompiled.h"
#include "PlanetOcean.h"

#include "main/Core.h"

#include "OgreHlmsManager.h"
#include "OgreHlmsPbs.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreItem.h"
#include "OgreLogManager.h"
#include "OgreMesh2.h"
#include "OgreMeshManager2.h"
#include "OgreRoot.h"
#include "OgreSceneManager.h"
#include "OgreSceneNode.h"
#include "OgreStagingTexture.h"
#include "OgreSubMesh2.h"
#include "OgreTextureBox.h"
#include "OgreTextureGpuManager.h"
#include "Vao/OgreIndexBufferPacked.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"
#include "Vao/OgreVertexBufferPacked.h"

#include <cmath>

namespace
{
    // Maximum distance in metres between a flat ocean triangle and the true sea level sphere.
    // Keeps the coast line of the macro ocean in line with the exact LOD terrain.
    constexpr float kMaxSag = 0.2f;

    // Upper limit for the automatic segment count (74k vertices, ~5 MB per ocean).
    constexpr int kMaxSegmentsH = 384;
    constexpr int kMaxSegmentsV = 192;

    // Detail normal map: resolution and tile sizes in metres.
    constexpr Ogre::uint32 kDetailTexSize = 128u;
    constexpr Ogre::uint8 kDetailMipCount = 8u; // 128, 64, 32, 16, 8, 4, 2, 1
    constexpr float kDetailTile0 = 24.0f;
    constexpr float kDetailTile1 = 6.5f;
    constexpr float kDetailWeight0 = 0.8f;
    constexpr float kDetailWeight1 = 0.5f;

    // Scroll speeds in tiles per second (tile 0: ~0.3 m/s, tile 1: ~0.23 m/s, crossing directions).
    constexpr float kScroll0U = 0.011f;
    constexpr float kScroll0V = 0.006f;
    constexpr float kScroll1U = -0.031f;
    constexpr float kScroll1V = 0.017f;
}

namespace NOWA
{
    // =========================================================================
    //  Constructor / Destructor
    // =========================================================================

    PlanetOcean::PlanetOcean(const Ogre::String& objectName, Ogre::SceneManager* sceneManager) :
        objectName(objectName),
        sceneManager(sceneManager),
        attachedNode(nullptr),
        oceanItem(nullptr),
        vertexBuffer(nullptr),
        detailNormalTexture(nullptr),
        vertexCount(0u),
        indexCount(0u),
        oceanTime(0.0f),
        waveAmplitudeScale(1.0f),
        shallowColour(0.0f, 0.12f, 0.18f),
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
    }

    // =========================================================================
    //  Lifecycle
    // =========================================================================

    bool PlanetOcean::create(float radius, int segmentsH, int segmentsV, Ogre::SceneNode* attachNode, const Ogre::String& datablockName)
    {
        this->radius = radius;
        this->attachedNode = attachNode;

        this->computeEffectiveSegments(segmentsH, segmentsV);
        this->generateBaseSphere();

        const Ogre::String meshName = this->objectName + "_OceanMesh";
        this->oceanItem = this->buildItem(meshName);

        if (nullptr == this->oceanItem)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetOcean] Failed to build item for '" + this->objectName + "'.");
            return false;
        }

        this->setDatablockByName(datablockName);
        this->initDetailNormalTexture();
        this->bindDetailNormalMaps();
        this->updateDetailScroll();

        if (this->oceanItem->isStatic() != attachedNode->isStatic())
        {
            this->oceanItem->setStatic(attachedNode->isStatic());
        }

        this->attachedNode->attachObject(this->oceanItem);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[PlanetOcean] Created ocean '" + this->objectName + "' radius=" + Ogre::StringConverter::toString(this->radius) + " segH=" + Ogre::StringConverter::toString(this->segmentsH) + " segV=" + Ogre::StringConverter::toString(this->segmentsV) +
                " (requested " + Ogre::StringConverter::toString(segmentsH) + "x" + Ogre::StringConverter::toString(segmentsV) + ")" + " verts=" + Ogre::StringConverter::toString(static_cast<unsigned int>(this->vertexCount)));
        return true;
    }

    void PlanetOcean::destroy()
    {
        if (nullptr != this->oceanItem)
        {
            if (nullptr != this->attachedNode)
            {
                this->attachedNode->detachObject(this->oceanItem);
            }
            this->sceneManager->destroyItem(this->oceanItem);
            this->oceanItem = nullptr;
        }

        if (this->oceanMesh)
        {
            Ogre::MeshManager::getSingleton().remove(this->oceanMesh->getHandle());
            this->oceanMesh.reset();
        }

        // vertexBuffer is owned by the VAO, destroyed with the mesh above.
        this->vertexBuffer = nullptr;

        // The item is gone, so nothing references the clone anymore.
        this->destroyClonedDatablock();

        if (nullptr != this->detailNormalTexture)
        {
            Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager()->destroyTexture(this->detailNormalTexture);
            this->detailNormalTexture = nullptr;
        }
    }

    void PlanetOcean::update(float deltaTime)
    {
        this->oceanTime += deltaTime;

        // The macro shell is static (no vertex upload). Only the detail normal maps scroll.
        this->updateDetailScroll();
    }

    // =========================================================================
    //  Material helpers
    // =========================================================================

    Ogre::HlmsPbsDatablock* PlanetOcean::getPbsDatablock() const
    {
        if (nullptr == this->oceanItem)
        {
            return nullptr;
        }
        return dynamic_cast<Ogre::HlmsPbsDatablock*>(this->oceanItem->getSubItem(0)->getDatablock());
    }

    void PlanetOcean::destroyClonedDatablock()
    {
        if (true == this->clonedDatablockName.empty())
        {
            return;
        }

        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
        Ogre::HlmsDatablock* clonedDatablock = hlmsManager->getDatablockNoDefault(this->clonedDatablockName);
        if (nullptr != clonedDatablock)
        {
            clonedDatablock->getCreator()->destroyDatablock(this->clonedDatablockName);
        }
        this->clonedDatablockName.clear();
    }

    void PlanetOcean::setDatablockByName(const Ogre::String& name)
    {
        if (nullptr == this->oceanItem || name.empty())
        {
            return;
        }

        Ogre::HlmsDatablock* sourceDatablock = Ogre::Root::getSingleton().getHlmsManager()->getDatablockNoDefault(name);
        if (nullptr == sourceDatablock)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetOcean] Datablock '" + name + "' not found.");
            return;
        }

        // Every ocean gets its own clone: detail tile scale depends on the radius, colours are per planet.
        // A globally unique name, because destroyed datablock names can still be pending in Ogre.
        static Ogre::uint32 s_datablockCloneId = 0u;
        ++s_datablockCloneId;
        const Ogre::String cloneName = this->objectName + "_PlanetOceanDb_" + Ogre::StringConverter::toString(s_datablockCloneId);

        Ogre::HlmsDatablock* clonedDatablock = sourceDatablock->clone(cloneName);
        if (nullptr == clonedDatablock)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetOcean] Could not clone datablock '" + name + "', using it shared.");
            this->oceanItem->getSubItem(0)->setDatablock(sourceDatablock);
            this->destroyClonedDatablock();
            return;
        }

        this->oceanItem->getSubItem(0)->setDatablock(clonedDatablock);

        // Old clone is not used by the item anymore.
        this->destroyClonedDatablock();
        this->clonedDatablockName = cloneName;

        // No emissive: the old shallow colour emissive made the whole ocean glow in one flat teal.
        Ogre::HlmsPbsDatablock* pbsDatablock = dynamic_cast<Ogre::HlmsPbsDatablock*>(clonedDatablock);
        if (nullptr != pbsDatablock)
        {
            pbsDatablock->setEmissive(Ogre::Vector3::ZERO);
        }

        if (nullptr != this->detailNormalTexture)
        {
            this->bindDetailNormalMaps();
        }
    }

    void PlanetOcean::setDeepColour(const Ogre::Vector3& colour)
    {
        Ogre::HlmsPbsDatablock* db = this->getPbsDatablock();
        if (nullptr != db)
        {
            db->setDiffuse(colour);
        }
    }

    void PlanetOcean::setShallowColour(const Ogre::Vector3& colour)
    {
        // Stored for the depth based shallow tint of the ocean shader. It is NOT written as emissive anymore:
        // emissive ignores light, depth and view angle and painted the whole ocean in one flat teal.
        this->shallowColour = colour;

        Ogre::HlmsPbsDatablock* db = this->getPbsDatablock();
        if (nullptr != db)
        {
            db->setEmissive(Ogre::Vector3::ZERO);
        }
    }

    void PlanetOcean::setRoughness(float roughness)
    {
        Ogre::HlmsPbsDatablock* db = this->getPbsDatablock();
        if (nullptr != db)
        {
            db->setRoughness(roughness);
        }
    }

    void PlanetOcean::setTransparency(float transparency)
    {
        Ogre::HlmsPbsDatablock* db = this->getPbsDatablock();
        if (nullptr != db)
        {
            db->setTransparency(transparency, Ogre::HlmsPbsDatablock::Transparent, true);
        }
    }

    void PlanetOcean::setReflectionTextureName(const Ogre::String& cubemapName)
    {
        if (nullptr == this->oceanItem || cubemapName.empty())
        {
            return;
        }

        Ogre::HlmsPbsDatablock* db = this->getPbsDatablock();
        if (nullptr == db)
        {
            return;
        }

        Ogre::TextureGpuManager* texMgr = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();

        Ogre::TextureGpu* cubemap = texMgr->createOrRetrieveTexture(cubemapName, Ogre::GpuPageOutStrategy::SaveToSystemRam, 0u, Ogre::TextureTypes::TypeCube, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME,
            Ogre::TextureFilter::FilterTypes::TypeGenerateDefaultMipmaps, 0u);

        if (nullptr != cubemap)
        {
            cubemap->scheduleTransitionTo(Ogre::GpuResidency::Resident);

            Ogre::HlmsSamplerblock samplerRef;
            samplerRef.mU = Ogre::TAM_WRAP;
            samplerRef.mV = Ogre::TAM_WRAP;
            samplerRef.mW = Ogre::TAM_WRAP;

            db->setTexture(Ogre::PBSM_REFLECTION, cubemap, &samplerRef);
        }
    }

    // =========================================================================
    //  Detail normal map -- generated ONCE in create()
    //
    //  Seamless 128x128 tile: every wave has whole-number cycles per tile, so the
    //  texture wraps without seams. Mip levels are built on the CPU by averaging
    //  the normals and renormalising (far water gets calmer instead of shimmering).
    //  Bound to detail normal slots 0 and 1 with two tile sizes in metres; the
    //  animation is only the scrolling offset in updateDetailScroll().
    // =========================================================================

    void PlanetOcean::initDetailNormalTexture()
    {
        if (nullptr == this->oceanItem)
        {
            return;
        }

        Ogre::TextureGpuManager* texMgr = this->sceneManager->getDestinationRenderSystem()->getTextureGpuManager();

        if (nullptr != this->detailNormalTexture)
        {
            texMgr->destroyTexture(this->detailNormalTexture);
            this->detailNormalTexture = nullptr;
        }

        struct DetailWave
        {
            float kx;        // whole cycles per tile in u
            float ky;        // whole cycles per tile in v
            float steepness; // slope contribution
            float phase;
        };

        // Sum of steepness ~0.53 -> max tilt ~28 degrees, typical much less.
        const DetailWave detailWaves[10] = {{1.0f, 2.0f, 0.100f, 0.0f}, {2.0f, -1.0f, 0.090f, 1.3f}, {-3.0f, 1.0f, 0.070f, 2.1f}, {3.0f, 4.0f, 0.060f, 0.7f}, {-5.0f, 2.0f, 0.050f, 4.0f}, {4.0f, -5.0f, 0.045f, 5.2f}, {7.0f, 3.0f, 0.035f, 3.3f},
            {-6.0f, -7.0f, 0.030f, 1.9f}, {9.0f, -4.0f, 0.025f, 0.4f}, {-2.0f, 11.0f, 0.020f, 2.8f}};

        const float TWO_PI = Ogre::Math::TWO_PI;

        // Mip 0 normals as floats.
        std::vector<Ogre::Vector3> normals(static_cast<size_t>(kDetailTexSize) * kDetailTexSize);

        for (Ogre::uint32 py = 0u; py < kDetailTexSize; ++py)
        {
            for (Ogre::uint32 px = 0u; px < kDetailTexSize; ++px)
            {
                const float u = static_cast<float>(px) / static_cast<float>(kDetailTexSize);
                const float v = static_cast<float>(py) / static_cast<float>(kDetailTexSize);

                float dhdu = 0.0f;
                float dhdv = 0.0f;

                for (int w = 0; w < 10; ++w)
                {
                    const DetailWave& dw = detailWaves[w];
                    const float len = std::sqrt(dw.kx * dw.kx + dw.ky * dw.ky);
                    const float phase = (dw.kx * u + dw.ky * v) * TWO_PI + dw.phase;
                    const float c = dw.steepness * std::cos(phase);
                    dhdu += c * dw.kx / len;
                    dhdv += c * dw.ky / len;
                }

                Ogre::Vector3 n(-dhdu, -dhdv, 1.0f);
                n.normalise();
                normals[static_cast<size_t>(py) * kDetailTexSize + px] = n;
            }
        }

        // Globally unique name: destroyTexture() defers name removal to the end of the frame.
        static Ogre::uint32 s_detailTexId = 0u;
        ++s_detailTexId;
        const Ogre::String texName = this->objectName + "_WaterDetailNormal_" + Ogre::StringConverter::toString(s_detailTexId);

        this->detailNormalTexture = texMgr->createTexture(texName, Ogre::GpuPageOutStrategy::Discard, 0u, Ogre::TextureTypes::Type2D);
        this->detailNormalTexture->setResolution(kDetailTexSize, kDetailTexSize);
        this->detailNormalTexture->setNumMipmaps(kDetailMipCount);
        this->detailNormalTexture->setPixelFormat(Ogre::PFG_RGBA8_UNORM);
        this->detailNormalTexture->_transitionTo(Ogre::GpuResidency::Resident, static_cast<Ogre::uint8*>(nullptr));
        this->detailNormalTexture->_setNextResidencyStatus(Ogre::GpuResidency::Resident);

        Ogre::uint32 mipSize = kDetailTexSize;
        std::vector<Ogre::Vector3> mipNormals = normals;

        for (Ogre::uint8 mip = 0u; mip < kDetailMipCount; ++mip)
        {
            if (mip > 0u)
            {
                // Box filter the previous level, renormalise.
                const Ogre::uint32 prevSize = mipSize;
                mipSize = std::max(1u, mipSize / 2u);

                std::vector<Ogre::Vector3> next(static_cast<size_t>(mipSize) * mipSize);
                for (Ogre::uint32 y = 0u; y < mipSize; ++y)
                {
                    for (Ogre::uint32 x = 0u; x < mipSize; ++x)
                    {
                        const Ogre::uint32 x0 = std::min(prevSize - 1u, x * 2u);
                        const Ogre::uint32 x1 = std::min(prevSize - 1u, x * 2u + 1u);
                        const Ogre::uint32 y0 = std::min(prevSize - 1u, y * 2u);
                        const Ogre::uint32 y1 = std::min(prevSize - 1u, y * 2u + 1u);

                        Ogre::Vector3 sum =
                            mipNormals[static_cast<size_t>(y0) * prevSize + x0] + mipNormals[static_cast<size_t>(y0) * prevSize + x1] + mipNormals[static_cast<size_t>(y1) * prevSize + x0] + mipNormals[static_cast<size_t>(y1) * prevSize + x1];
                        sum.normalise();
                        next[static_cast<size_t>(y) * mipSize + x] = sum;
                    }
                }
                mipNormals.swap(next);
            }

            Ogre::StagingTexture* stagingTex = texMgr->getStagingTexture(mipSize, mipSize, 1u, 1u, Ogre::PFG_RGBA8_UNORM);
            stagingTex->startMapRegion();
            Ogre::TextureBox texBox = stagingTex->mapRegion(mipSize, mipSize, 1u, 1u, Ogre::PFG_RGBA8_UNORM);

            for (Ogre::uint32 j = 0u; j < mipSize; ++j)
            {
                for (Ogre::uint32 i = 0u; i < mipSize; ++i)
                {
                    const Ogre::Vector3& n = mipNormals[static_cast<size_t>(j) * mipSize + i];
                    Ogre::uint8* dst = reinterpret_cast<Ogre::uint8*>(texBox.at(i, j, 0u));
                    dst[0] = static_cast<Ogre::uint8>(Ogre::Math::Clamp((n.x + 1.0f) * 127.5f, 0.0f, 255.0f));
                    dst[1] = static_cast<Ogre::uint8>(Ogre::Math::Clamp((n.y + 1.0f) * 127.5f, 0.0f, 255.0f));
                    dst[2] = static_cast<Ogre::uint8>(Ogre::Math::Clamp((n.z + 1.0f) * 127.5f, 0.0f, 255.0f));
                    dst[3] = 255u;
                }
            }

            stagingTex->stopMapRegion();
            stagingTex->upload(texBox, this->detailNormalTexture, mip, nullptr, nullptr, false);
            texMgr->removeStagingTexture(stagingTex);
        }

        this->detailNormalTexture->notifyDataIsReady();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetOcean] Detail normal map created: " + texName + " (" + Ogre::StringConverter::toString(kDetailTexSize) + "x" + Ogre::StringConverter::toString(kDetailTexSize) + ", " +
                                                                               Ogre::StringConverter::toString(static_cast<int>(kDetailMipCount)) + " mips).");
    }

    void PlanetOcean::bindDetailNormalMaps()
    {
        Ogre::HlmsPbsDatablock* db = this->getPbsDatablock();
        if (nullptr == db || nullptr == this->detailNormalTexture)
        {
            return;
        }

        Ogre::HlmsSamplerblock samplerRef;
        samplerRef.mU = Ogre::TAM_WRAP;
        samplerRef.mV = Ogre::TAM_WRAP;
        samplerRef.mW = Ogre::TAM_WRAP;
        samplerRef.mMinFilter = Ogre::FO_LINEAR;
        samplerRef.mMagFilter = Ogre::FO_LINEAR;
        samplerRef.mMipFilter = Ogre::FO_LINEAR;

        db->setTexture(Ogre::PBSM_DETAIL0_NM, this->detailNormalTexture, &samplerRef);
        db->setTexture(Ogre::PBSM_DETAIL1_NM, this->detailNormalTexture, &samplerRef);

        db->setDetailNormalWeight(0u, kDetailWeight0);
        db->setDetailNormalWeight(1u, kDetailWeight1);
    }

    void PlanetOcean::updateDetailScroll()
    {
        Ogre::HlmsPbsDatablock* db = this->getPbsDatablock();
        if (nullptr == db || nullptr == this->detailNormalTexture)
        {
            return;
        }

        // UV0 is equirectangular: u spans the equator (2 * PI * R), v spans pole to pole (PI * R).
        // Whole-number scales so the tile wraps seamlessly at the u = 0 / 1 seam.
        float nodeScale = 1.0f;
        if (nullptr != this->attachedNode)
        {
            nodeScale = this->attachedNode->getScale().x;
        }
        const float worldRadius = this->radius * nodeScale;

        const float scale0U = std::max(1.0f, std::round(Ogre::Math::TWO_PI * worldRadius / kDetailTile0));
        const float scale0V = std::max(1.0f, std::round(Ogre::Math::PI * worldRadius / kDetailTile0));
        const float scale1U = std::max(1.0f, std::round(Ogre::Math::TWO_PI * worldRadius / kDetailTile1));
        const float scale1V = std::max(1.0f, std::round(Ogre::Math::PI * worldRadius / kDetailTile1));

        const float t = this->oceanTime;

        // Offsets wrapped to [0, 1): keeps float precision over long sessions.
        const float offset0U = t * kScroll0U - std::floor(t * kScroll0U);
        const float offset0V = t * kScroll0V - std::floor(t * kScroll0V);
        const float offset1U = t * kScroll1U - std::floor(t * kScroll1U);
        const float offset1V = t * kScroll1V - std::floor(t * kScroll1V);

        db->setDetailMapOffsetScale(0u, Ogre::Vector4(offset0U, offset0V, scale0U, scale0V));
        db->setDetailMapOffsetScale(1u, Ogre::Vector4(offset1U, offset1V, scale1U, scale1V));
    }

    void PlanetOcean::setDynamic(bool dynamic)
    {
        if (nullptr != oceanItem)
        {
            this->oceanItem->setStatic(!dynamic);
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
        return this->oceanItem;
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
    //  Geometry generation (called once at create())
    // =========================================================================

    void PlanetOcean::computeEffectiveSegments(int requestedH, int requestedV)
    {
        int segH = std::max(3, requestedH);
        int segV = std::max(2, requestedV);

        if (this->radius > kMaxSag)
        {
            // Chord sag of an arc with half angle a: R * (1 - cos(a)). The centre of a quad lies about
            // sqrt(2) further away from its corners than an edge midpoint, hence the division.
            const float halfAngle = std::acos(1.0f - kMaxSag / this->radius) / Ogre::Math::Sqrt(2.0f);
            if (halfAngle > 0.0f)
            {
                const int neededH = static_cast<int>(std::ceil(Ogre::Math::PI / halfAngle));
                const int neededV = static_cast<int>(std::ceil(Ogre::Math::PI / (2.0f * halfAngle)));
                segH = std::max(segH, std::min(neededH, kMaxSegmentsH));
                segV = std::max(segV, std::min(neededV, kMaxSegmentsV));
            }
        }

        this->segmentsH = segH;
        this->segmentsV = segV;
    }

    void PlanetOcean::generateBaseSphere()
    {
        this->vertexCount = static_cast<size_t>((this->segmentsH + 1) * (this->segmentsV + 1));
        this->indexCount = static_cast<size_t>(this->segmentsH) * static_cast<size_t>(this->segmentsV) * 6u;

        this->baseDirs.resize(this->vertexCount);
        this->uvCoords.resize(this->vertexCount);
        this->tangents.resize(this->vertexCount);
        this->indices.resize(this->indexCount);

        const float PI = Ogre::Math::PI;
        const float TWO_PI = Ogre::Math::TWO_PI;

        // Vertices.
        size_t vIdx = 0u;
        for (int v = 0; v <= this->segmentsV; ++v)
        {
            const float phi = static_cast<float>(v) / static_cast<float>(this->segmentsV) * PI;
            const float sinPhi = std::sin(phi);
            const float cosPhi = std::cos(phi);

            for (int h = 0; h <= this->segmentsH; ++h)
            {
                const float theta = static_cast<float>(h) / static_cast<float>(this->segmentsH) * TWO_PI;

                Ogre::Vector3 dir(sinPhi * std::cos(theta), cosPhi, sinPhi * std::sin(theta));
                this->baseDirs[vIdx] = dir;

                this->uvCoords[vIdx] = Ogre::Vector2(static_cast<float>(h) / static_cast<float>(this->segmentsH), static_cast<float>(v) / static_cast<float>(this->segmentsV));

                // Tangent = direction of increasing u (longitude): d(pos)/d(theta) normalised.
                Ogre::Vector3 T(-std::sin(theta), 0.0f, std::cos(theta));
                // At poles switch to a safe fallback.
                if (sinPhi < 0.01f)
                {
                    T = Ogre::Vector3(1.0f, 0.0f, 0.0f);
                }
                T.normalise();

                // cross(N, T) points along increasing v (towards the south pole) everywhere on this sphere,
                // so the handedness is the same for every vertex. The old code flipped it for u > 0.5,
                // which mirrored the normal map on half of the planet.
                this->tangents[vIdx] = Ogre::Vector4(T.x, T.y, T.z, 1.0f);

                ++vIdx;
            }
        }

        // Indices -- CCW winding for outward normals.
        size_t iIdx = 0u;
        for (int v = 0; v < this->segmentsV; ++v)
        {
            for (int h = 0; h < this->segmentsH; ++h)
            {
                const uint32_t tl = static_cast<uint32_t>(v * (this->segmentsH + 1) + h);
                const uint32_t tr = static_cast<uint32_t>(v * (this->segmentsH + 1) + h + 1);
                const uint32_t bl = static_cast<uint32_t>((v + 1) * (this->segmentsH + 1) + h);
                const uint32_t br = static_cast<uint32_t>((v + 1) * (this->segmentsH + 1) + h + 1);

                this->indices[iIdx++] = tl;
                this->indices[iIdx++] = bl;
                this->indices[iIdx++] = tr;

                this->indices[iIdx++] = tr;
                this->indices[iIdx++] = bl;
                this->indices[iIdx++] = br;
            }
        }
    }

    Ogre::Item* PlanetOcean::buildItem(const Ogre::String& meshName)
    {
        Ogre::VaoManager* vaoManager = this->sceneManager->getDestinationRenderSystem()->getVaoManager();

        // Standard 12-float vertex layout.
        Ogre::VertexElement2Vec elems;
        elems.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
        elems.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
        elems.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
        elems.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

        constexpr size_t fpv = 12u;

        // Position = baseDirs * radius, normal = baseDirs. Never changes afterwards.
        float* vd = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(this->vertexCount * fpv * sizeof(float), Ogre::MEMCATEGORY_GEOMETRY));

        for (size_t i = 0u; i < this->vertexCount; ++i)
        {
            const Ogre::Vector3& d = this->baseDirs[i];
            const Ogre::Vector4& tg = this->tangents[i];
            const Ogre::Vector2& uv = this->uvCoords[i];

            size_t o = i * fpv;
            vd[o++] = d.x * this->radius;
            vd[o++] = d.y * this->radius;
            vd[o++] = d.z * this->radius;
            vd[o++] = d.x; // normal = unit sphere dir
            vd[o++] = d.y;
            vd[o++] = d.z;
            vd[o++] = tg.x;
            vd[o++] = tg.y;
            vd[o++] = tg.z;
            vd[o++] = tg.w;
            vd[o++] = uv.x;
            vd[o] = uv.y;
        }

        // BT_DYNAMIC_DEFAULT like before (data is copied, CPU array freed right away). Not BT_IMMUTABLE with
        // keepAsShadow = false: D3D11 creates immutable buffers delayed and still reads the initial data later.
        this->vertexBuffer = vaoManager->createVertexBuffer(elems, this->vertexCount, Ogre::BT_DYNAMIC_DEFAULT, vd, false);
        OGRE_FREE_SIMD(vd, Ogre::MEMCATEGORY_GEOMETRY);

        // Index buffer.
        uint32_t* id = reinterpret_cast<uint32_t*>(OGRE_MALLOC_SIMD(this->indexCount * sizeof(uint32_t), Ogre::MEMCATEGORY_GEOMETRY));
        for (size_t i = 0u; i < this->indexCount; ++i)
        {
            id[i] = this->indices[i];
        }

        Ogre::IndexBufferPacked* indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, this->indexCount, Ogre::BT_IMMUTABLE, id, true);

        Ogre::VertexBufferPackedVec vertexBuffers;
        vertexBuffers.push_back(this->vertexBuffer);

        Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

        Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().createManual(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
        Ogre::SubMesh* subMesh = mesh->createSubMesh();
        subMesh->mVao[Ogre::VpNormal].push_back(vao);
        subMesh->mVao[Ogre::VpShadow].push_back(vao);

        // Bounds: static shell plus a small margin.
        const float boundsRadius = this->radius + 2.0f;
        mesh->_setBounds(Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3(boundsRadius)), false);
        mesh->_setBoundingSphereRadius(boundsRadius);

        // The CPU copies are only needed while building.
        this->baseDirs.clear();
        this->baseDirs.shrink_to_fit();
        this->uvCoords.clear();
        this->uvCoords.shrink_to_fit();
        this->tangents.clear();
        this->tangents.shrink_to_fit();
        this->indices.clear();
        this->indices.shrink_to_fit();

        this->oceanMesh = mesh;
        return this->sceneManager->createItem(mesh, Ogre::SCENE_DYNAMIC);
    }

} // namespace NOWA
