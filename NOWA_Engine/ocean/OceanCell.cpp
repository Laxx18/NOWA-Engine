#include "NOWAPrecompiled.h"

#include "Ocean.h"
#include "OceanCell.h"

#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

#include <cmath>
#include <limits>

namespace Ogre
{
    OceanCell::OceanCell(Ocean* parentOcean) : m_gridX(0), m_gridZ(0), m_lodLevel(0), m_verticesPerLine(1), m_sizeX(0), m_sizeZ(0), m_vaoManager(0), m_parentOcean(parentOcean), m_useSkirts(false)
    {
    }
    //-----------------------------------------------------------------------------------
    OceanCell::~OceanCell()
    {
        VertexArrayObjectArray::const_iterator itor = mVaoPerLod[VpNormal].begin();
        VertexArrayObjectArray::const_iterator end = mVaoPerLod[VpNormal].end();

        while (itor != end)
        {
            m_vaoManager->destroyVertexArrayObject(*itor++);
        }

        mVaoPerLod[VpNormal].clear();
        mVaoPerLod[VpShadow].clear();
    }
    //-----------------------------------------------------------------------------------
    void OceanCell::initialize(VaoManager* vaoManager, bool useSkirts)
    {
        assert(mVaoPerLod[VpNormal].empty() && "Already initialized!");
        m_vaoManager = vaoManager;
        m_useSkirts = useSkirts;
        // Setup bufferless vao
        VertexBufferPackedVec vertexBuffers;
        VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, 0, OT_TRIANGLE_STRIP);
        mVaoPerLod[VpNormal].push_back(vao);
        mVaoPerLod[VpShadow].push_back(vao);
    }
    //-----------------------------------------------------------------------------------
    void OceanCell::setOrigin(const OceanGridPoint& gridPos, uint32 horizontalPixelDim, uint32 verticalPixelDim, uint32 lodLevel)
    {
        m_gridX = gridPos.x;
        m_gridZ = gridPos.z;
        m_lodLevel = lodLevel;

        horizontalPixelDim = std::min(horizontalPixelDim, m_parentOcean->m_width - static_cast<uint32>(m_gridX));
        verticalPixelDim = std::min(verticalPixelDim, m_parentOcean->m_depth - static_cast<uint32>(m_gridZ));

        m_sizeX = horizontalPixelDim;
        m_sizeZ = verticalPixelDim;

        // Divide by 2^lodLevel and round up
        horizontalPixelDim = (horizontalPixelDim + (1u << lodLevel) - 1u) >> lodLevel;
        verticalPixelDim = (verticalPixelDim + (1u << lodLevel) - 1u) >> lodLevel;

        // Add an extra vertex to fill the gaps to the next OceanCell.
        horizontalPixelDim += 1u;
        verticalPixelDim += 1u;

        horizontalPixelDim = std::max(horizontalPixelDim, 2u);
        verticalPixelDim = std::max(verticalPixelDim, 2u);

        if (m_useSkirts)
        {
            // Add two extra vertices & two extra rows for the skirts.
            horizontalPixelDim += 2u;
            verticalPixelDim += 2u;
        }

        m_verticesPerLine = horizontalPixelDim * 2u + 2u;

        assert(m_verticesPerLine * (verticalPixelDim - 1u) > 0u);

        VertexArrayObject* vao = mVaoPerLod[VpNormal][0];
        vao->setPrimitiveRange(0, m_verticesPerLine * (verticalPixelDim - 1u));
    }
    //-----------------------------------------------------------------------
    bool OceanCell::merge(OceanCell* next)
    {
        bool merged = false;

        if (m_lodLevel == next->m_lodLevel)
        {
            OceanGridPoint pos;
            pos.x = m_gridX;
            pos.z = m_gridZ;
            uint32 horizontalPixelDim = m_sizeX;
            uint32 verticalPixelDim = m_sizeZ;

            const uint32 thisGridX = static_cast<uint32>(this->m_gridX);
            const uint32 nextGridX = static_cast<uint32>(next->m_gridX);

            const uint32 thisGridZ = static_cast<uint32>(this->m_gridZ);
            const uint32 nextGridZ = static_cast<uint32>(next->m_gridZ);

            if ((thisGridX + this->m_sizeX == nextGridX || nextGridX + next->m_sizeX == thisGridX) && m_gridZ == next->m_gridZ && m_sizeZ == next->m_sizeZ)
            {
                // Merge horizontally
                pos.x = std::min(m_gridX, next->m_gridX);
                horizontalPixelDim += next->m_sizeX;

                this->setOrigin(pos, horizontalPixelDim, verticalPixelDim, m_lodLevel);
                merged = true;
            }
            else if ((thisGridZ + this->m_sizeZ == nextGridZ || nextGridZ + next->m_sizeZ == thisGridZ) && m_gridX == next->m_gridX && m_sizeX == next->m_sizeX)
            {
                // Merge vertically
                pos.z = std::min(m_gridZ, next->m_gridZ);
                verticalPixelDim += next->m_sizeZ;

                this->setOrigin(pos, horizontalPixelDim, verticalPixelDim, m_lodLevel);
                merged = true;
            }
        }

        return merged;
    }
    //-----------------------------------------------------------------------
    void OceanCell::uploadToGpu(uint32* RESTRICT_ALIAS gpuPtr) const
    {
        // uint32 rows = (m_sizeZ + (1u << m_lodLevel) - 1u) >> m_lodLevel;
        VertexArrayObject* vao = mVaoPerLod[VpNormal][0];

        // uvec4 numVertsPerLine
        gpuPtr[0] = m_verticesPerLine;
        gpuPtr[1] = m_lodLevel;
        gpuPtr[2] = (vao->getPrimitiveCount() / m_verticesPerLine) - 2u;
        gpuPtr[3] = *reinterpret_cast<uint32*>(&m_parentOcean->m_uvScale);
        // 4 bytes

        // ivec4 xzTexPosBounds
        ((int32 * RESTRICT_ALIAS) gpuPtr)[4] = m_gridX;
        ((int32 * RESTRICT_ALIAS) gpuPtr)[5] = m_gridZ;
        ((int32 * RESTRICT_ALIAS) gpuPtr)[6] = m_parentOcean->m_width - 1u;
        ((int32 * RESTRICT_ALIAS) gpuPtr)[7] = m_parentOcean->m_depth - 1u;
        // 8 bytes

        ((float* RESTRICT_ALIAS)gpuPtr)[8] = m_parentOcean->m_OceanOrigin.x;
        ((float* RESTRICT_ALIAS)gpuPtr)[9] = m_parentOcean->m_OceanOrigin.y;
        ((float* RESTRICT_ALIAS)gpuPtr)[10] = m_parentOcean->m_OceanOrigin.z;
        ((float* RESTRICT_ALIAS)gpuPtr)[11] = m_parentOcean->m_invWidth;
        // 12 bytes

        ((float* RESTRICT_ALIAS)gpuPtr)[12] = m_parentOcean->m_xzRelativeSize.x;
        ((float* RESTRICT_ALIAS)gpuPtr)[13] = m_parentOcean->m_height;
        ((float* RESTRICT_ALIAS)gpuPtr)[14] = m_parentOcean->m_xzRelativeSize.y;
        ((float* RESTRICT_ALIAS)gpuPtr)[15] = m_parentOcean->m_invDepth;
        // 16 bytes

        ((float* RESTRICT_ALIAS)gpuPtr)[16] = m_parentOcean->m_oceanTime;
        ((float* RESTRICT_ALIAS)gpuPtr)[17] = m_parentOcean->m_waveTimeScale;
        ((float* RESTRICT_ALIAS)gpuPtr)[18] = m_parentOcean->m_waveFrequencyScale;
        // Pack an "underwater" flag into the sign of oceanTime.w.
        // IMPORTANT: -0.0f compares as false in HLSL for (x < 0), so we enforce a tiny magnitude when underwater.
        float chaosPacked = std::fabs(m_parentOcean->m_waveChaos);
        if (m_parentOcean->m_isUnderwater)
        {
            const float minMag = std::numeric_limits<float>::min();
            if (chaosPacked < minMag)
            {
                chaosPacked = minMag;
            }
            chaosPacked = -chaosPacked;
        }
        ((float* RESTRICT_ALIAS)gpuPtr)[19] = chaosPacked;
        // 20 bytes

        // float4 shoreRect, shoreParams0, shoreParams1 (see Ocean::setShoreMap). Always uploaded, so the struct layout is the same
        // with and without shore map (HlmsOcean kU32PerCell = 32).
        const Vector4& shoreRect = m_parentOcean->m_shoreRect;
        const Vector4& shoreParams0 = m_parentOcean->m_shoreParams0;
        const Vector4& shoreParams1 = m_parentOcean->m_shoreParams1;
        for (size_t i = 0u; i < 4u; ++i)
        {
            ((float* RESTRICT_ALIAS)gpuPtr)[20u + i] = shoreRect[i];
            ((float* RESTRICT_ALIAS)gpuPtr)[24u + i] = shoreParams0[i];
            ((float* RESTRICT_ALIAS)gpuPtr)[28u + i] = shoreParams1[i];
        }
        // 32 bytes
    }
    //-----------------------------------------------------------------------
    TextureGpu* OceanCell::getShoreMapTexture(void) const
    {
        return nullptr != m_parentOcean ? m_parentOcean->getShoreMapTexture() : nullptr;
    }
    //-----------------------------------------------------------------------
    const LightList& OceanCell::getLights(void) const
    {
        return m_parentOcean->queryLights();
    }
    //-----------------------------------------------------------------------------
    void OceanCell::getRenderOperation(v1::RenderOperation& op, bool casterPass)
    {
        OGRE_EXCEPT(Exception::ERR_NOT_IMPLEMENTED,
            "Items do not implement getRenderOperation. You've put an Item in "
            "the wrong RenderQueue ID (which is set to be compatible with "
            "v1::Entity). Do not mix Items and Entities",
            "OceanCell::getRenderOperation");
    }
    //-----------------------------------------------------------------------------
    void OceanCell::getWorldTransforms(Matrix4* xform) const
    {
        OGRE_EXCEPT(Exception::ERR_NOT_IMPLEMENTED,
            "Items do not implement getWorldTransforms. You've put an Item in "
            "the wrong RenderQueue ID (which is set to be compatible with "
            "v1::Entity). Do not mix Items and Entities",
            "OceanCell::getWorldTransforms");
    }
    //-----------------------------------------------------------------------------
    bool OceanCell::getCastsShadows(void) const
    {
        OGRE_EXCEPT(Exception::ERR_NOT_IMPLEMENTED,
            "Items do not implement getCastsShadows. You've put an Item in "
            "the wrong RenderQueue ID (which is set to be compatible with "
            "v1::Entity). Do not mix Items and Entities",
            "OceanCell::getCastsShadows");
    }
}