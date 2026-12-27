#ifndef RIVER_OCEAN_H
#define RIVER_OCEAN_H

#include "defines.h"
#include "OgrePrerequisites.h"
#include "OgreVector3.h"

#include <vector>

namespace Ogre
{
    class HlmsDatablock;
    class SceneManager;
    class SceneNode;
}

namespace NOWA
{
    /**
     * @class RiverOcean
     * @brief River water drawn by HlmsOcean in river mode (property "ocean_river"): the ocean water look (wave texture, foam,
     *        fresnel reflection, env probe) on the real vertices of a river ribbon.
     *        Every section is an own movable object with one OceanRenderable, so sections are culled on their own.
     *        Per vertex the river gives depth, flow speed and bank distance: the pixel shader colours the water by depth (Beer-Lambert),
     *        puts white water on rapids and along the banks and lets the bed shine through in the shallows.
     *        The texture flows with the water: v = flow time (integral of ds / speed) like the Pbs river, so rapids flow faster.
     * @note  All methods must be called on the render thread. The class layout is hidden in Impl, so the size stays the same
     *        for every DLL that creates a RiverOcean.
     */
    class EXPORTED RiverOcean
    {
    public:
        /// Floats per vertex: position xyz (node local), across (m from the centre), flow time (s), water depth (m), flow speed (m/s),
        /// normal xyz (node local), distance to the nearer bank (m)
        static const size_t FLOATS_PER_VERTEX = 11;

        struct Look
        {
            /// Colour of deep water
            Ogre::Vector3 deepColour = Ogre::Vector3(0.02f, 0.09f, 0.08f);
            /// Colour of shallow water (and of the wave crests)
            Ogre::Vector3 shallowColour = Ogre::Vector3(0.32f, 0.36f, 0.24f);
            /// Water depth in metres after which the water has taken on about 63 % of the deep colour
            Ogre::Real absorptionDepth = 1.5f;
            /// 1 = opaque. The shallows are clearer than this, deep water uses it.
            Ogre::Real transparency = 0.8f;
            Ogre::Real reflectionStrength = 1.0f;
            Ogre::Real roughness = 0.02f;
            Ogre::Real foamRoughness = 0.5f;
            Ogre::Real foamIntensity = 1.0f;
            Ogre::Real diffuseScale = 1.0f;
            /// Strength of the small waves (normals, crests)
            Ogre::Real wavesIntensity = 0.6f;
            /// Size in metres of one repetition of the wave texture
            Ogre::Real normalSize = 4.0f;
            /// Speed in m/s at which the texture moves where the flow time grows by one second per second
            Ogre::Real flowSpeed = 1.0f;
            /// Flow speed in m/s at which white water starts
            Ogre::Real rapidsFoamSpeed = 2.5f;
            /// Speed range in m/s over which the white water grows to full strength
            Ogre::Real rapidsFoamRange = 1.5f;
            /// Width in metres of the foam band along the banks
            Ogre::Real bankFoamWidth = 0.8f;
        };

        /// Creates the HlmsOcean datablock. node = the river node, the vertices are local to it.
        RiverOcean(Ogre::SceneManager* sceneManager, Ogre::SceneNode* node, const Ogre::String& name);

        ~RiverOcean();

        /// False if HlmsOcean is not registered (nothing is drawn then)
        bool isValid(void) const;

        /// Replaces all sections. vertices[s] holds FLOATS_PER_VERTEX floats per vertex, indices[s] a triangle list.
        void setSections(const std::vector<std::vector<float>>& vertices, const std::vector<std::vector<Ogre::uint32>>& indices);

        void clearSections(void);

        void setLook(const Look& look);

        const Look& getLook(void) const;

        void setVisible(bool visible);

        Ogre::HlmsDatablock* getDatablock(void) const;

        /// Name of the HlmsOcean datablock (unique per river)
        const Ogre::String& getDatablockName(void) const;

    public:
        struct Impl;

    private:
        RiverOcean(const RiverOcean&) = delete;
        RiverOcean& operator=(const RiverOcean&) = delete;

        Impl* impl;
    };
}

#endif
