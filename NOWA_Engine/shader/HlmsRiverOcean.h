#ifndef HLMS_RIVER_OCEAN_H
#define HLMS_RIVER_OCEAN_H

#include "OgreHlmsPbs.h"
#include "defines.h"

namespace NOWA
{
    /**
     * @class HlmsRiverOcean
     * @brief Own Hlms for river water (RiverComponent 'Water Shader' Ocean), registered as HLMS_USER2.
     *        It is the PBS Hlms (lighting, shadows, reflections, detail normal maps) plus the pieces in media/Hlms/RiverOcean/Any.
     *        No existing Hlms or shader template is touched.
     *
     *        Vertex format of river water: position, normal, tangent, uv0 (float2), uv1 (float4).
     *        - uv0: metres across / Normal Size, flow time * Flow Speed / Normal Size (detail normal maps and foam texture).
     *        - uv1: water depth in metres, flow speed in m/s, distance to the bank in metres, unused.
     *
     *        The look comes from the three user values of the HlmsPbsDatablock (HlmsPbsDatablock::setUserValue):
     *        - userValue 0: deep colour (xyz), absorption depth in metres (w).
     *        - userValue 1: shallow colour (xyz), alpha of deep water (w).
     *        - userValue 2: foam texture offset along the flow (x, changes every frame), flow speed from which white water appears (y),
     *                       width of the bank foam in metres (z), foam intensity (w).
     *
     *        The foam texture is bound to the first texture slot that PBS reserves (mReservedTexSlots), like the noise volume of HlmsWind.
     */
    class EXPORTED HlmsRiverOcean : public Ogre::HlmsPbs
    {
    public:
        HlmsRiverOcean(Ogre::Archive* dataFolder, Ogre::ArchiveVec* libraryFolders);

        virtual ~HlmsRiverOcean() = default;

        /**
         * @brief Loads the foam texture (render thread). Must be called before the first river datablock of this Hlms is used,
         *        the shaders only sample foam if the texture exists when they are created. Calling it again with the same name does nothing.
         */
        void setFoamTexture(const Ogre::String& textureName);

        /**
         * @brief True if the foam texture is loaded.
         */
        bool hasFoamTexture(void) const;

        PropertiesMergeStatus notifyPropertiesMergedPreGenerationStep(size_t tid, Ogre::PiecesMap* inOutPieces) override;

        Ogre::uint32 fillBuffersForV1(const Ogre::HlmsCache* cache, const Ogre::QueuedRenderable& queuedRenderable, bool casterPass, Ogre::uint32 lastCacheHash, Ogre::CommandBuffer* commandBuffer) override;

        Ogre::uint32 fillBuffersForV2(const Ogre::HlmsCache* cache, const Ogre::QueuedRenderable& queuedRenderable, bool casterPass, Ogre::uint32 lastCacheHash, Ogre::CommandBuffer* commandBuffer) override;

        Ogre::uint32 fillBuffersFor(const Ogre::HlmsCache* cache, const Ogre::QueuedRenderable& queuedRenderable, bool casterPass, Ogre::uint32 lastCacheHash, Ogre::CommandBuffer* commandBuffer, bool isV1);

        /**
         * @brief Paths like HlmsPbs plus "Hlms/RiverOcean/Any".
         */
        static void getDefaultPaths(Ogre::String& outDataFolderPath, Ogre::StringVector& outLibraryFoldersPaths);

    private:
        virtual void calculateHashForPreCreate(Ogre::Renderable* renderable, Ogre::PiecesMap* inOutPieces) override;

        virtual void calculateHashForPreCaster(Ogre::Renderable* renderable, Ogre::PiecesMap* inOutPieces, const Ogre::PiecesMap* normalPassPieces) override;

    private:
        Ogre::TextureGpu* foamTexture;
        Ogre::HlmsSamplerblock const* foamSamplerblock;
        Ogre::String foamTextureName;
    };

} // namespace NOWA

#endif // HLMS_RIVER_OCEAN_H
