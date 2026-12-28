#include "NOWAPrecompiled.h"
#include "HlmsRiverOcean.h"

#include "CommandBuffer/OgreCbTexture.h"
#include "CommandBuffer/OgreCommandBuffer.h"
#include "OgreHlmsManager.h"
#include "OgreRenderSystem.h"
#include "OgreRoot.h"
#include "OgreTextureGpuManager.h"

namespace NOWA
{
    HlmsRiverOcean::HlmsRiverOcean(Ogre::Archive* dataFolder, Ogre::ArchiveVec* libraryFolders) : Ogre::HlmsPbs(dataFolder, libraryFolders), foamTexture(nullptr), foamSamplerblock(nullptr)
    {
        mType = Ogre::HLMS_USER2;
        mTypeName = "RiverOcean";
        mTypeNameStr = "RiverOcean";

        // One texture slot for the foam texture (see river_foam_slot)
        mReservedTexSlots = 1u;
    }

    void HlmsRiverOcean::setFoamTexture(const Ogre::String& textureName)
    {
        if (nullptr != this->foamTexture && this->foamTextureName == textureName)
        {
            return;
        }

        Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
        if (nullptr == textureManager)
        {
            return;
        }

        if (nullptr == this->foamSamplerblock)
        {
            Ogre::HlmsSamplerblock samplerblock;
            samplerblock.mU = Ogre::TAM_WRAP;
            samplerblock.mV = Ogre::TAM_WRAP;
            samplerblock.mW = Ogre::TAM_WRAP;
            samplerblock.mMinFilter = Ogre::FO_ANISOTROPIC;
            samplerblock.mMagFilter = Ogre::FO_ANISOTROPIC;
            samplerblock.mMipFilter = Ogre::FO_LINEAR;
            samplerblock.mMaxAnisotropy = 8.0f;
            this->foamSamplerblock = Ogre::Root::getSingletonPtr()->getHlmsManager()->getSamplerblock(samplerblock);
        }

        try
        {
            this->foamTexture = textureManager->createOrRetrieveTexture(textureName, Ogre::GpuPageOutStrategy::Discard, Ogre::TextureFlags::PrefersLoadingFromFileAsSRGB, Ogre::TextureTypes::Type2D,
                Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
            this->foamTexture->scheduleTransitionTo(Ogre::GpuResidency::Resident);
            this->foamTextureName = textureName;
        }
        catch (const Ogre::Exception& exception)
        {
            this->foamTexture = nullptr;
            this->foamTextureName.clear();
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[HlmsRiverOcean] Could not load the foam texture '" + textureName + "': " + exception.getDescription());
        }
    }

    bool HlmsRiverOcean::hasFoamTexture(void) const
    {
        return nullptr != this->foamTexture;
    }

    Ogre::Hlms::PropertiesMergeStatus HlmsRiverOcean::notifyPropertiesMergedPreGenerationStep(size_t tid, Ogre::PiecesMap* inOutPieces)
    {
        PropertiesMergeStatus status = HlmsPbs::notifyPropertiesMergedPreGenerationStep(tid, inOutPieces);
        if (status == PropertiesMergeStatusError)
        {
            return status;
        }

        // The foam texture goes into the slot reserved by mReservedTexSlots: right after the tex buffers and the two Forward+ buffers
        const Ogre::int32 foamSlot = static_cast<Ogre::int32>(mReservedTexBufferSlots) + ((0 != getProperty(tid, Ogre::HlmsBaseProp::ForwardPlus)) ? 2 : 0);
        setProperty(tid, "river_foam_slot", foamSlot);
        if (0 != getProperty(tid, "river_foam"))
        {
            setTextureReg(tid, Ogre::PixelShader, "texRiverFoam", foamSlot);
        }
        return status;
    }

    Ogre::uint32 HlmsRiverOcean::fillBuffersForV1(const Ogre::HlmsCache* cache, const Ogre::QueuedRenderable& queuedRenderable, bool casterPass, Ogre::uint32 lastCacheHash, Ogre::CommandBuffer* commandBuffer)
    {
        return this->fillBuffersFor(cache, queuedRenderable, casterPass, lastCacheHash, commandBuffer, true);
    }

    Ogre::uint32 HlmsRiverOcean::fillBuffersForV2(const Ogre::HlmsCache* cache, const Ogre::QueuedRenderable& queuedRenderable, bool casterPass, Ogre::uint32 lastCacheHash, Ogre::CommandBuffer* commandBuffer)
    {
        return this->fillBuffersFor(cache, queuedRenderable, casterPass, lastCacheHash, commandBuffer, false);
    }

    Ogre::uint32 HlmsRiverOcean::fillBuffersFor(const Ogre::HlmsCache* cache, const Ogre::QueuedRenderable& queuedRenderable, bool casterPass, Ogre::uint32 lastCacheHash, Ogre::CommandBuffer* commandBuffer, bool isV1)
    {
        // Same slot as in notifyPropertiesMergedPreGenerationStep: the Forward+ buffers only exist in a normal pass with a grid buffer
        if (nullptr != this->foamTexture && false == casterPass)
        {
            const Ogre::uint16 foamSlot = static_cast<Ogre::uint16>(mReservedTexBufferSlots + ((nullptr != mGridBuffer) ? 2u : 0u));
            *commandBuffer->addCommand<Ogre::CbTexture>() = Ogre::CbTexture(foamSlot, this->foamTexture, this->foamSamplerblock);
        }
        return Ogre::HlmsPbs::fillBuffersFor(cache, queuedRenderable, casterPass, lastCacheHash, commandBuffer, isV1);
    }

    void HlmsRiverOcean::getDefaultPaths(Ogre::String& outDataFolderPath, Ogre::StringVector& outLibraryFoldersPaths)
    {
        Ogre::RenderSystem* renderSystem = Ogre::Root::getSingleton().getRenderSystem();
        Ogre::String shaderSyntax = "GLSL";
        if (renderSystem->getName() == "Direct3D11 Rendering Subsystem")
        {
            shaderSyntax = "HLSL";
        }
        else if (renderSystem->getName() == "Metal Rendering Subsystem")
        {
            shaderSyntax = "Metal";
        }

        outLibraryFoldersPaths.clear();
        outLibraryFoldersPaths.push_back("Hlms/Common/" + shaderSyntax);
        outLibraryFoldersPaths.push_back("Hlms/Common/Any");
        outLibraryFoldersPaths.push_back("Hlms/Pbs/Any");
        outLibraryFoldersPaths.push_back("Hlms/Pbs/Any/Main");
        outLibraryFoldersPaths.push_back("Hlms/RiverOcean/Any");

        outDataFolderPath = "Hlms/Pbs/" + shaderSyntax;
    }

    void HlmsRiverOcean::calculateHashForPreCreate(Ogre::Renderable* renderable, Ogre::PiecesMap* inOutPieces)
    {
        HlmsPbs::calculateHashForPreCreate(renderable, inOutPieces);
        setProperty(kNoTid, "river_ocean", 1);
        // The foam texture is declared for HLSL and GLSL (Vulkan included), Metal draws the white water without texture
        if (nullptr != this->foamTexture && "metal" != mShaderProfile)
        {
            setProperty(kNoTid, "river_foam", 1);
        }
    }

    void HlmsRiverOcean::calculateHashForPreCaster(Ogre::Renderable* renderable, Ogre::PiecesMap* inOutPieces, const Ogre::PiecesMap* normalPassPieces)
    {
        HlmsPbs::calculateHashForPreCaster(renderable, inOutPieces, normalPassPieces);
        setProperty(kNoTid, "river_ocean", 1);
    }

} // namespace NOWA
