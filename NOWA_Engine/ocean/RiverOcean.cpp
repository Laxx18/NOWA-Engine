#include "NOWAPrecompiled.h"
#include "RiverOcean.h"
#include "RenderQueueEnums.h"
#include "ocean/OceanRenderable.h"
#include "ocean/OgreHlmsOcean.h"
#include "ocean/OgreHlmsOceanDatablock.h"
#include "OgreHlmsManager.h"
#include "OgreLogManager.h"
#include "OgreMovableObject.h"
#include "OgreRoot.h"
#include "OgreSceneManager.h"
#include "OgreSceneNode.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace
{
    // Texture depth (slices) of the ocean wave texture, same as the vertex shader
    const double RIVER_OCEAN_TEXTURE_DEPTH = 128.0;
    // Second wave layer: bigger and slower, so the pattern never repeats visibly (same factor as the vertex shader)
    const double RIVER_OCEAN_LAYER2_SCALE = 0.37;
}

namespace NOWA
{
    class RiverOceanSurface;

    // =========================================================================
    //  RiverOceanCell: the water of one river section, rendered by HlmsOcean (property ocean_river)
    //  Unlike the flat and the planet ocean it has a real vertex buffer (the river ribbon).
    // =========================================================================

    class RiverOceanCell : public Ogre::OceanRenderable
    {
    public:
        RiverOceanCell(RiverOceanSurface* surface, RiverOcean::Impl* owner, Ogre::VaoManager* vaoManager, Ogre::VertexArrayObject* vao) :
            surface(surface),
            owner(owner),
            vaoManager(vaoManager)
        {
            mVaoPerLod[Ogre::VpNormal].push_back(vao);
            mVaoPerLod[Ogre::VpShadow].push_back(vao);
            // HlmsOcean switches to the river mode by this parameter (OceanProperty::RiverOceanParameter)
            this->setCustomParameter(Ogre::OceanProperty::RiverOceanParameter, Ogre::Vector4(1.0f, 0.0f, 0.0f, 0.0f));
        }

        ~RiverOceanCell() override
        {
            Ogre::VertexArrayObjectArray::const_iterator itor = mVaoPerLod[Ogre::VpNormal].begin();
            Ogre::VertexArrayObjectArray::const_iterator end = mVaoPerLod[Ogre::VpNormal].end();
            while (itor != end)
            {
                Ogre::VertexArrayObject* vao = *itor++;
                Ogre::IndexBufferPacked* indexBuffer = vao->getIndexBuffer();
                const Ogre::VertexBufferPackedVec vertexBuffers = vao->getVertexBuffers();
                this->vaoManager->destroyVertexArrayObject(vao);
                for (Ogre::VertexBufferPacked* vertexBuffer : vertexBuffers)
                {
                    this->vaoManager->destroyVertexBuffer(vertexBuffer);
                }
                if (nullptr != indexBuffer)
                {
                    this->vaoManager->destroyIndexBuffer(indexBuffer);
                }
            }
            mVaoPerLod[Ogre::VpNormal].clear();
            mVaoPerLod[Ogre::VpShadow].clear();
        }

        bool getUseSkirts(void) const override
        {
            return false;
        }

        Ogre::TextureGpu* getShoreMapTexture(void) const override
        {
            // The river brings depth and bank distance per vertex, it needs no shore map
            return nullptr;
        }

        Ogre::uint32 getNumU32PerCell(void) const override
        {
            return 32u;
        }

        void uploadToGpu(Ogre::uint32* RESTRICT_ALIAS gpuPtr) const override;

        const Ogre::LightList& getLights(void) const override;

        void getRenderOperation(Ogre::v1::RenderOperation& op, bool casterPass) override
        {
            OGRE_EXCEPT(Ogre::Exception::ERR_NOT_IMPLEMENTED, "RiverOceanCell does not implement getRenderOperation (wrong render queue mode).", "RiverOceanCell::getRenderOperation");
        }

        void getWorldTransforms(Ogre::Matrix4* xform) const override
        {
            OGRE_EXCEPT(Ogre::Exception::ERR_NOT_IMPLEMENTED, "RiverOceanCell does not implement getWorldTransforms (wrong render queue mode).", "RiverOceanCell::getWorldTransforms");
        }

        bool getCastsShadows(void) const override
        {
            return false;
        }

    private:
        RiverOceanSurface* surface;
        RiverOcean::Impl* owner;
        Ogre::VaoManager* vaoManager;
    };

    // =========================================================================
    //  RiverOceanSurface: movable object of one section at the river node
    // =========================================================================

    class RiverOceanSurface : public Ogre::MovableObject
    {
    public:
        RiverOceanSurface(Ogre::IdType id, Ogre::ObjectMemoryManager* objectMemoryManager, Ogre::SceneManager* sceneManager, Ogre::uint8 renderQueueId) :
            Ogre::MovableObject(id, objectMemoryManager, sceneManager, renderQueueId),
            cell(nullptr)
        {
        }

        ~RiverOceanSurface() override
        {
            mRenderables.clear();
            delete this->cell;
            this->cell = nullptr;
        }

        const Ogre::String& getMovableType(void) const override
        {
            static const Ogre::String movableType = "RiverOceanSurface";
            return movableType;
        }

        void setCell(RiverOceanCell* newCell, const Ogre::Aabb& localBounds)
        {
            mRenderables.clear();
            delete this->cell;
            this->cell = newCell;
            if (nullptr != this->cell)
            {
                mRenderables.push_back(this->cell);
            }
            this->setLocalAabb(localBounds);
        }

        RiverOceanCell* getCell(void) const
        {
            return this->cell;
        }

    private:
        RiverOceanCell* cell;
    };

    // =========================================================================
    //  RiverOcean::Impl
    // =========================================================================

    struct RiverOcean::Impl
    {
        Ogre::SceneManager* sceneManager = nullptr;
        Ogre::SceneNode* node = nullptr;
        Ogre::String name;
        Ogre::String datablockName;
        Ogre::HlmsOceanDatablock* datablock = nullptr;
        std::vector<RiverOceanSurface*> surfaces;
        RiverOcean::Look look;
        bool visible = true;

        // Flow clock in double precision: the texture offsets are wrapped on the CPU, so the shader only sees small values
        std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
        mutable Ogre::uint32 clockFrame = std::numeric_limits<Ogre::uint32>::max();
        mutable float flowOffset1 = 0.0f;
        mutable float flowOffset2 = 0.0f;
        mutable float textureDepth1 = 0.0f;
        mutable float textureDepth2 = 0.0f;

        // Once per frame (every cell of every section uses the same values, no seams between sections)
        void updateClock(void) const
        {
            const Ogre::uint32 frame = Ogre::Root::getSingleton().getNextFrameNumber();
            if (frame == this->clockFrame)
            {
                return;
            }
            this->clockFrame = frame;

            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - this->startTime).count();
            const double rate = static_cast<double>(this->look.flowSpeed) / static_cast<double>(std::max(this->look.normalSize, 0.05f));
            const double offset1 = seconds * rate;
            const double offset2 = seconds * rate * RIVER_OCEAN_LAYER2_SCALE;
            this->flowOffset1 = static_cast<float>(offset1 - std::floor(offset1));
            this->flowOffset2 = static_cast<float>(offset2 - std::floor(offset2));
            // Same slice speeds as the flat ocean (z1 = time * 0.08, z3 = time * 0.069)
            this->textureDepth1 = static_cast<float>(std::fmod(seconds * 0.08, RIVER_OCEAN_TEXTURE_DEPTH));
            this->textureDepth2 = static_cast<float>(std::fmod(seconds * 0.069, RIVER_OCEAN_TEXTURE_DEPTH));
        }

        void applyLook(void)
        {
            if (nullptr == this->datablock)
            {
                return;
            }
            this->datablock->setDeepColour(this->look.deepColour);
            this->datablock->setShallowColour(this->look.shallowColour);
            this->datablock->setReflectionStrength(this->look.reflectionStrength);
            this->datablock->setBaseRoughness(this->look.roughness);
            this->datablock->setFoamRoughness(this->look.foamRoughness);
            this->datablock->setFoamIntensity(this->look.foamIntensity);
            this->datablock->setDiffuseScale(this->look.diffuseScale);
            this->datablock->setAmbientReduction(0.5f);
            this->datablock->setTransparency(Ogre::Math::Clamp(this->look.transparency, 0.0f, 1.0f));
        }

        void destroySurfaces(void)
        {
            for (RiverOceanSurface* surface : this->surfaces)
            {
                if (nullptr != surface->getParentSceneNode())
                {
                    surface->getParentSceneNode()->detachObject(surface);
                }
                delete surface;
            }
            this->surfaces.clear();
        }
    };

    // =========================================================================
    //  RiverOceanCell
    // =========================================================================

    void RiverOceanCell::uploadToGpu(Ogre::uint32* RESTRICT_ALIAS gpuPtr) const
    {
        // Must match the ocean_river CellData in 500.Structs_piece_vs_piece_ps.any (32 u32)
        this->owner->updateClock();

        const Ogre::Matrix4& world = this->surface->_getParentNodeFullTransform();
        const RiverOcean::Look& look = this->owner->look;
        float* RESTRICT_ALIAS floatPtr = (float* RESTRICT_ALIAS)gpuPtr;

        // float4 worldRow0..2
        for (size_t row = 0; row < 3; ++row)
        {
            for (size_t column = 0; column < 4; ++column)
            {
                floatPtr[row * 4 + column] = static_cast<float>(world[row][column]);
            }
        }

        // float4 riverTime
        floatPtr[12] = this->owner->flowOffset1;
        floatPtr[13] = this->owner->flowOffset2;
        floatPtr[14] = this->owner->textureDepth1;
        floatPtr[15] = this->owner->textureDepth2;

        // float4 riverParams0
        floatPtr[16] = 1.0f / std::max(look.normalSize, 0.05f);
        floatPtr[17] = look.flowSpeed;
        floatPtr[18] = Ogre::Math::Clamp(look.wavesIntensity, 0.0f, 1.0f);
        floatPtr[19] = std::max(look.absorptionDepth, 0.05f);

        // float4 riverParams1
        floatPtr[20] = look.rapidsFoamSpeed;
        floatPtr[21] = std::max(look.rapidsFoamRange, 0.01f);
        floatPtr[22] = std::max(look.bankFoamWidth, 0.01f);
        floatPtr[23] = 0.0f;

        // float4 reserved0, reserved1
        for (size_t i = 24; i < 32; ++i)
        {
            floatPtr[i] = 0.0f;
        }
    }

    const Ogre::LightList& RiverOceanCell::getLights(void) const
    {
        return this->surface->queryLights();
    }

    // =========================================================================
    //  RiverOcean
    // =========================================================================

    RiverOcean::RiverOcean(Ogre::SceneManager* sceneManager, Ogre::SceneNode* node, const Ogre::String& name) :
        impl(new Impl())
    {
        this->impl->sceneManager = sceneManager;
        this->impl->node = node;
        this->impl->name = name;

        Ogre::HlmsOcean* hlmsOcean = dynamic_cast<Ogre::HlmsOcean*>(Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_USER1));
        if (nullptr == hlmsOcean)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[RiverOcean] HlmsOcean (HLMS_USER1) is not registered, cannot create the river water of '" + name + "'.");
            return;
        }

        // Load the wave textures now, outside of rendering (lazy loading in fillBuffersFor would map buffers while rendering)
        hlmsOcean->ensureOceanTexturesLoaded();

        // Globally unique name, destroyed datablock names can still be pending in Ogre
        static Ogre::uint32 s_riverOceanDatablockId = 0u;
        ++s_riverOceanDatablockId;
        this->impl->datablockName = name + "_RiverOceanDb_" + Ogre::StringConverter::toString(s_riverOceanDatablockId);

        // Both sides (waterfall curtains are seen from behind too), setTransparency sets the blend and macro blocks
        Ogre::HlmsMacroblock macroblock;
        macroblock.mCullMode = Ogre::CULL_NONE;
        this->impl->datablock = static_cast<Ogre::HlmsOceanDatablock*>(hlmsOcean->createDatablock(this->impl->datablockName, this->impl->datablockName, macroblock, Ogre::HlmsBlendblock(), Ogre::HlmsParamVec()));
        this->impl->applyLook();
    }

    RiverOcean::~RiverOcean()
    {
        this->impl->destroySurfaces();

        if (false == this->impl->datablockName.empty())
        {
            Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
            Ogre::HlmsDatablock* datablock = hlmsManager->getDatablockNoDefault(this->impl->datablockName);
            if (nullptr != datablock)
            {
                datablock->getCreator()->destroyDatablock(this->impl->datablockName);
            }
        }
        delete this->impl;
        this->impl = nullptr;
    }

    bool RiverOcean::isValid(void) const
    {
        return nullptr != this->impl->datablock;
    }

    void RiverOcean::setSections(const std::vector<std::vector<float>>& vertices, const std::vector<std::vector<Ogre::uint32>>& indices)
    {
        this->impl->destroySurfaces();

        if (nullptr == this->impl->datablock || nullptr == this->impl->node)
        {
            return;
        }

        Ogre::VaoManager* vaoManager = this->impl->sceneManager->getDestinationRenderSystem()->getVaoManager();
        const Ogre::SceneMemoryMgrTypes memoryType = true == this->impl->node->isStatic() ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC;

        Ogre::VertexElement2Vec vertexElements;
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TEXTURE_COORDINATES));
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TEXTURE_COORDINATES));

        const size_t sectionCount = std::min(vertices.size(), indices.size());
        for (size_t s = 0; s < sectionCount; ++s)
        {
            const std::vector<float>& sectionVertices = vertices[s];
            const std::vector<Ogre::uint32>& sectionIndices = indices[s];
            const size_t vertexCount = sectionVertices.size() / FLOATS_PER_VERTEX;
            if (0 == vertexCount || true == sectionIndices.empty())
            {
                continue;
            }

            Ogre::Vector3 minBounds(std::numeric_limits<Ogre::Real>::max());
            Ogre::Vector3 maxBounds(std::numeric_limits<Ogre::Real>::lowest());
            for (size_t v = 0; v < vertexCount; ++v)
            {
                const Ogre::Vector3 position(sectionVertices[v * FLOATS_PER_VERTEX + 0], sectionVertices[v * FLOATS_PER_VERTEX + 1], sectionVertices[v * FLOATS_PER_VERTEX + 2]);
                minBounds.makeFloor(position);
                maxBounds.makeCeil(position);
            }

            // Kept as shadow copy (never BT_IMMUTABLE without shadow copy and an immediate free, D3D11 creates immutable buffers later)
            const size_t vertexDataSize = vertexCount * FLOATS_PER_VERTEX * sizeof(float);
            float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertexDataSize, Ogre::MEMCATEGORY_GEOMETRY));
            memcpy(vertexData, sectionVertices.data(), vertexDataSize);

            Ogre::VertexBufferPacked* vertexBuffer = nullptr;
            try
            {
                vertexBuffer = vaoManager->createVertexBuffer(vertexElements, vertexCount, Ogre::BT_IMMUTABLE, vertexData, true);
            }
            catch (Ogre::Exception& exception)
            {
                OGRE_FREE_SIMD(vertexData, Ogre::MEMCATEGORY_GEOMETRY);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[RiverOcean] Vertex buffer creation failed: " + exception.getDescription());
                continue;
            }

            const size_t indexDataSize = sectionIndices.size() * sizeof(Ogre::uint32);
            Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(indexDataSize, Ogre::MEMCATEGORY_GEOMETRY));
            memcpy(indexData, sectionIndices.data(), indexDataSize);
            Ogre::IndexBufferPacked* indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, sectionIndices.size(), Ogre::BT_IMMUTABLE, indexData, true);

            Ogre::VertexBufferPackedVec vertexBuffers;
            vertexBuffers.push_back(vertexBuffer);
            Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

            // Same render queue as the oceans (Terra queue, WorkspaceBackgroundComponent paints over queue 0-1)
            RiverOceanSurface* surface = new RiverOceanSurface(Ogre::Id::generateNewId<Ogre::MovableObject>(), &this->impl->sceneManager->_getEntityMemoryManager(memoryType), this->impl->sceneManager, NOWA::RENDER_QUEUE_TERRA);
            surface->setName(this->impl->name + "_RiverOceanSurface_" + Ogre::StringConverter::toString(s));
            surface->setCastShadows(false);

            RiverOceanCell* cell = new RiverOceanCell(surface, this->impl, vaoManager, vao);
            Ogre::Aabb bounds;
            bounds.setExtents(minBounds - Ogre::Vector3(0.1f), maxBounds + Ogre::Vector3(0.1f));
            surface->setCell(cell, bounds);
            cell->setDatablock(this->impl->datablock);

            surface->setVisible(this->impl->visible);
            this->impl->node->attachObject(surface);
            this->impl->surfaces.push_back(surface);
        }
    }

    void RiverOcean::clearSections(void)
    {
        this->impl->destroySurfaces();
    }

    void RiverOcean::setLook(const Look& look)
    {
        this->impl->look = look;
        this->impl->applyLook();
    }

    const RiverOcean::Look& RiverOcean::getLook(void) const
    {
        return this->impl->look;
    }

    void RiverOcean::setVisible(bool visible)
    {
        this->impl->visible = visible;
        for (RiverOceanSurface* surface : this->impl->surfaces)
        {
            surface->setVisible(visible);
        }
    }

    Ogre::HlmsDatablock* RiverOcean::getDatablock(void) const
    {
        return this->impl->datablock;
    }

    const Ogre::String& RiverOcean::getDatablockName(void) const
    {
        return this->impl->datablockName;
    }
}
