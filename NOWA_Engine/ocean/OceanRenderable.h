#ifndef _OgreOceanRenderable_H_
#define _OgreOceanRenderable_H_

#include "OgrePrerequisites.h"
#include "OgreRenderable.h"

namespace Ogre
{
    class TextureGpu;

    /** Common base of everything HlmsOcean can render.
        OceanCell: one cell of the flat Ocean (OceanComponent).
        PlanetOceanCell: one patch of a spherical planet ocean (PlanetOcean, property ocean_planet).
        HlmsOcean only talks to this interface, so both kinds share the same Hlms, datablocks and pixel shader.
    @remarks
        Header only, no data members: OceanCell keeps its size and layout.
    */
    class OceanRenderable : public Renderable
    {
    public:
        ~OceanRenderable() override
        {
        }

        /// True for the spherical planet ocean (HlmsOcean property "ocean_planet").
        virtual bool isPlanetOcean(void) const
        {
            return false;
        }

        /// HlmsOcean property "use_skirts".
        virtual bool getUseSkirts(void) const = 0;

        /// Shore map bound in the third reserved texture slot (HlmsOcean property "ocean_shore_map"). nullptr = no shore effects.
        virtual TextureGpu* getShoreMapTexture(void) const = 0;

        /// Number of u32 that uploadToGpu writes. Must match struct CellData in 500.Structs_piece_vs_piece_ps.any:
        /// flat ocean 32 (cellDataArray[256]), planet ocean 64 (cellDataArray[128]). Both arrays are 32 KB.
        virtual uint32 getNumU32PerCell(void) const
        {
            return 32u;
        }

        /// Writes exactly getNumU32PerCell() u32 (struct CellData in 500.Structs_piece_vs_piece_ps.any).
        virtual void uploadToGpu(uint32* RESTRICT_ALIAS gpuPtr) const = 0;
    };
}

#endif
