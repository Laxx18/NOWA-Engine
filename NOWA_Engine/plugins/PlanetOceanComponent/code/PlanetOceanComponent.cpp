#include "NOWAPrecompiled.h"
#include "PlanetOceanComponent.h"
#include "gameobject/GameObjectFactory.h"
#include "main/AppStateManager.h"
#include "main/EventManager.h"
#include "modules/LuaScriptApi.h"
#include "ocean/OgreHlmsOceanDatablock.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"

#include <limits>

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    namespace
    {
        // Same mapping as OceanComponent::mapStringToOceanBrdf
        Ogre::OceanBrdf::OceanBrdf mapStringToPlanetOceanBrdf(const Ogre::String& strBrdf)
        {
            uint32_t brdf = Ogre::OceanBrdf::Default;

            if ("CookTorrance" == strBrdf)
            {
                brdf = Ogre::OceanBrdf::CookTorrance;
            }
            else if ("BlinnPhong" == strBrdf)
            {
                brdf = Ogre::OceanBrdf::BlinnPhong;
            }
            else if ("DefaultUncorrelated" == strBrdf)
            {
                brdf = Ogre::OceanBrdf::Default | Ogre::OceanBrdf::FLAG_UNCORRELATED;
            }
            else if ("DefaultSeparateDiffuseFresnel" == strBrdf)
            {
                brdf = Ogre::OceanBrdf::Default | Ogre::OceanBrdf::FLAG_SPERATE_DIFFUSE_FRESNEL;
            }
            else if ("CookTorranceSeparateDiffuseFresnel" == strBrdf)
            {
                brdf = Ogre::OceanBrdf::CookTorrance | Ogre::OceanBrdf::FLAG_SPERATE_DIFFUSE_FRESNEL;
            }
            else if ("BlinnPhongSeparateDiffuseFresnel" == strBrdf)
            {
                brdf = Ogre::OceanBrdf::BlinnPhong | Ogre::OceanBrdf::FLAG_SPERATE_DIFFUSE_FRESNEL;
            }

            return static_cast<Ogre::OceanBrdf::OceanBrdf>(brdf);
        }
    }

    PlanetOceanComponent::PlanetOceanComponent() :
        GameObjectComponent(),
        name("PlanetOceanComponent"),
        ocean(nullptr),
        postInitDone(false),
        activated(new Variant(PlanetOceanComponent::AttrActivated(), true, this->attributes)),
        radius(new Variant(PlanetOceanComponent::AttrRadius(), 52.0f, this->attributes)),
        segmentsH(new Variant(PlanetOceanComponent::AttrSegmentsH(), static_cast<unsigned int>(32), this->attributes)),
        segmentsV(new Variant(PlanetOceanComponent::AttrSegmentsV(), static_cast<unsigned int>(32), this->attributes)),
        datablock(new Variant(PlanetOceanComponent::AttrDatablock(), PlanetOceanComponent::DefaultMaterialName(), this->attributes)),
        deepColour(new Variant(PlanetOceanComponent::AttrDeepColour(), Ogre::Vector3(0.0f, 0.03f, 0.07f), this->attributes)),
        shallowColour(new Variant(PlanetOceanComponent::AttrShallowColour(), Ogre::Vector3(0.0f, 0.12f, 0.18f), this->attributes)),
        roughness(new Variant(PlanetOceanComponent::AttrRoughness(), 0.08f, this->attributes)),
        transparency(new Variant(PlanetOceanComponent::AttrTransparency(), 0.95f, this->attributes)),
        reflectionMap(new Variant(PlanetOceanComponent::AttrReflectionMap(), Ogre::String(""), this->attributes)),
        waveAmplitudeScale(new Variant(PlanetOceanComponent::AttrWaveAmplitudeScale(), 1.0f, this->attributes)),
        wave0Amplitude(new Variant(PlanetOceanComponent::AttrWave0Amplitude(), 0.2f, this->attributes)),
        wave0Frequency(new Variant(PlanetOceanComponent::AttrWave0Frequency(), 2.0f, this->attributes)),
        wave0Speed(new Variant(PlanetOceanComponent::AttrWave0Speed(), 0.8f, this->attributes)),
        wave0Direction(new Variant(PlanetOceanComponent::AttrWave0Direction(), 0.0f, this->attributes)),
        wave1Amplitude(new Variant(PlanetOceanComponent::AttrWave1Amplitude(), 0.05f, this->attributes)),
        wave1Frequency(new Variant(PlanetOceanComponent::AttrWave1Frequency(), 3.0f, this->attributes)),
        wave1Speed(new Variant(PlanetOceanComponent::AttrWave1Speed(), 0.3f, this->attributes)),
        wave1Direction(new Variant(PlanetOceanComponent::AttrWave1Direction(), 1.2f, this->attributes)),
        wave2Amplitude(new Variant(PlanetOceanComponent::AttrWave2Amplitude(), 0.03f, this->attributes)),
        wave2Frequency(new Variant(PlanetOceanComponent::AttrWave2Frequency(), 5.0f, this->attributes)),
        wave2Speed(new Variant(PlanetOceanComponent::AttrWave2Speed(), 0.4f, this->attributes)),
        wave2Direction(new Variant(PlanetOceanComponent::AttrWave2Direction(), 2.7f, this->attributes)),
        wave3Amplitude(new Variant(PlanetOceanComponent::AttrWave3Amplitude(), 0.02f, this->attributes)),
        wave3Frequency(new Variant(PlanetOceanComponent::AttrWave3Frequency(), 8.0f, this->attributes)),
        wave3Speed(new Variant(PlanetOceanComponent::AttrWave3Speed(), 0.6f, this->attributes)),
        wave3Direction(new Variant(PlanetOceanComponent::AttrWave3Direction(), 4.3f, this->attributes)),
        shoreWall(new Variant(PlanetOceanComponent::AttrShoreWall(), true, this->attributes)),
        shoreWallWadingDepth(new Variant(PlanetOceanComponent::AttrShoreWallWadingDepth(), 0.3f, this->attributes)),
        shoreWallHeight(new Variant(PlanetOceanComponent::AttrShoreWallHeight(), 8.0f, this->attributes)),
        brdf(new Variant(PlanetOceanComponent::AttrBrdf(), {"Default", "CookTorrance", "BlinnPhong", "DefaultUncorrelated", "DefaultSeparateDiffuseFresnel", "CookTorranceSeparateDiffuseFresnel", "BlinnPhongSeparateDiffuseFresnel"},
            this->attributes)),
        shaderWavesScale(new Variant(PlanetOceanComponent::AttrShaderWavesScale(), 1.0f, this->attributes)),
        wavesIntensity(new Variant(PlanetOceanComponent::AttrWavesIntensity(), 0.8f, this->attributes)),
        oceanWavesScale(new Variant(PlanetOceanComponent::AttrOceanWavesScale(), 1.6f, this->attributes)),
        waveTimeScale(new Variant(PlanetOceanComponent::AttrWaveTimeScale(), 2.0f, this->attributes)),
        waveFrequencyScale(new Variant(PlanetOceanComponent::AttrWaveFrequencyScale(), 1.0f, this->attributes)),
        reflectionStrength(new Variant(PlanetOceanComponent::AttrReflectionStrength(), 1.0f, this->attributes)),
        foamRoughness(new Variant(PlanetOceanComponent::AttrFoamRoughness(), 0.5f, this->attributes)),
        ambientReduction(new Variant(PlanetOceanComponent::AttrAmbientReduction(), 0.5f, this->attributes)),
        diffuseScale(new Variant(PlanetOceanComponent::AttrDiffuseScale(), 1.0f, this->attributes)),
        foamIntensity(new Variant(PlanetOceanComponent::AttrFoamIntensity(), 1.0f, this->attributes)),
        detailFadeDistance(new Variant(PlanetOceanComponent::AttrDetailFadeDistance(), 600.0f, this->attributes)),
        nearWaves(new Variant(PlanetOceanComponent::AttrNearWaves(), true, this->attributes)),
        nearQuadSize(new Variant(PlanetOceanComponent::AttrNearQuadSize(), 1.0f, this->attributes)),
        waveFadeDistance(new Variant(PlanetOceanComponent::AttrWaveFadeDistance(), 400.0f, this->attributes)),
        shoreWaves(new Variant(PlanetOceanComponent::AttrShoreWaves(), true, this->attributes)),
        shoreMapResolution(new Variant(PlanetOceanComponent::AttrShoreMapResolution(), static_cast<unsigned int>(2048), this->attributes)),
        shoreMaxDepth(new Variant(PlanetOceanComponent::AttrShoreMaxDepth(), 4.0f, this->attributes)),
        shoreMaxDistance(new Variant(PlanetOceanComponent::AttrShoreMaxDistance(), 25.0f, this->attributes)),
        surfWaveLength(new Variant(PlanetOceanComponent::AttrSurfWaveLength(), 8.0f, this->attributes)),
        surfSpeed(new Variant(PlanetOceanComponent::AttrSurfSpeed(), 2.5f, this->attributes)),
        surfHeight(new Variant(PlanetOceanComponent::AttrSurfHeight(), 0.35f, this->attributes)),
        shoreWaveDamping(new Variant(PlanetOceanComponent::AttrShoreWaveDamping(), 0.7f, this->attributes)),
        shoreFoamIntensity(new Variant(PlanetOceanComponent::AttrShoreFoamIntensity(), 1.0f, this->attributes)),
        shoreFoamWidth(new Variant(PlanetOceanComponent::AttrShoreFoamWidth(), 1.5f, this->attributes)),
        shallowTint(new Variant(PlanetOceanComponent::AttrShallowTint(), 0.6f, this->attributes))
    {
        this->activated->setDescription("Enable or disable the ocean animation.");
        this->radius->setDescription("Sea level radius (planet-local). Terrain below this radius is under water, terrain above it is land.");
        this->segmentsH->setDescription("Minimum horizontal tessellation of the sphere. Raised automatically so the flat triangles never sag more than 0.2 m below the sea level (see log: effective segments).");
        this->segmentsV->setDescription("Minimum vertical tessellation of the sphere. Raised automatically like SegmentsH.");
        this->datablock->setDescription("PBS material name. Defaults to PlanetOceanDefaultMaterial.");
        this->deepColour->setDescription("Deep ocean diffuse colour.");
        this->shallowColour->setDescription("Shallow water tint (used by the depth based ocean shader). No longer written as emissive.");
        this->roughness->setDescription("PBS roughness [0.001, 1]. Uses specular_fresnel workflow. 0.06 = calm ocean. Keep metalness at 0 for water.");
        this->transparency->setDescription("Water transparency [0=opaque, 1=fully transparent].");
        this->reflectionMap->setDescription("Optional cubemap texture name for environment reflections. Leave empty to skip.");
        this->waveAmplitudeScale->setDescription("Global amplitude multiplier for all waves of the near ocean. 0 = flat. The sea level (Radius) itself never moves.");
        this->wave0Amplitude->setDescription("Wave 0: crest height in metres (absolute, not scaled by the planet radius). Used by the near ocean.");
        this->wave0Frequency->setDescription("Wave 0: waves per 40 m (wave length = 40 m / frequency).");
        this->wave0Speed->setDescription("Wave 0: speed as multiplier of the natural deep water wave speed (1 = physical).");
        this->wave0Direction->setDescription("Wave 0: propagation direction angle in radians (0 = +X axis).");
        this->wave1Amplitude->setDescription("Wave 1: crest height in metres (absolute). Used by the near ocean.");
        this->wave1Frequency->setDescription("Wave 1: waves per 40 m (wave length = 40 m / frequency).");
        this->wave1Speed->setDescription("Wave 1: speed as multiplier of the natural deep water wave speed (1 = physical).");
        this->wave1Direction->setDescription("Wave 1: propagation direction angle in radians.");
        this->wave2Amplitude->setDescription("Wave 2: crest height in metres (absolute). Used by the near ocean.");
        this->wave2Frequency->setDescription("Wave 2: waves per 40 m (wave length = 40 m / frequency).");
        this->wave2Speed->setDescription("Wave 2: speed as multiplier of the natural deep water wave speed (1 = physical).");
        this->wave2Direction->setDescription("Wave 2: propagation direction angle in radians.");
        this->wave3Amplitude->setDescription("Wave 3: crest height in metres (absolute). Used by the near ocean.");
        this->wave3Frequency->setDescription("Wave 3: waves per 40 m (wave length = 40 m / frequency).");
        this->wave3Speed->setDescription("Wave 3: speed as multiplier of the natural deep water wave speed (1 = physical).");
        this->wave3Direction->setDescription("Wave 3: propagation direction angle in radians.");
        this->shoreWall->setDescription("Invisible collision fence along the coast line, so characters stop at the water (no swimming). "
                                        "Built by the PlanetTerraComponent on the same game object into its exact LOD collision tiles near the camera.");
        this->shoreWallWadingDepth->setDescription("How deep a character may wade into the water before the fence stops him, in metres.");
        this->shoreWallHeight->setDescription("Height of the invisible fence above the coast line, in metres. Must be higher than the jump height.");
        this->shoreWallWadingDepth->setConstraints(0.0f, 5.0f);
        this->shoreWallHeight->setConstraints(0.5f, 100.0f);

        this->brdf->setDescription("BRDF of the ocean datablock (same as OceanComponent).");
        this->shaderWavesScale->setDescription("Shader-side wave detail scale (ocean datablock waves scale).");
        this->wavesIntensity->setDescription("Wave strength of the normals and foam, like OceanComponent Waves Intensity. The sea level itself never moves.");
        this->oceanWavesScale->setDescription("Size of the wave texture in metres, like OceanComponent Ocean Waves Scale. Larger = bigger waves.");
        this->waveTimeScale->setDescription("Speed of the wave animation.");
        this->waveFrequencyScale->setDescription("Frequency of the wave texture. Larger = smaller, denser waves.");
        this->reflectionStrength->setDescription("Strength of the sky/cubemap reflection.");
        this->foamRoughness->setDescription("Roughness of the foam.");
        this->ambientReduction->setDescription("Reduces the ambient light on the water.");
        this->diffuseScale->setDescription("Multiplies deep and shallow colour. The planet colours are albedo values, so 1 is neutral "
                                           "(OceanComponent uses 0.01 with boosted colours).");
        this->foamIntensity->setDescription("Strength of the foam on the wave crests.");
        this->detailFadeDistance->setDescription("Distance in metres at which the small wave detail is completely faded out. "
                                                 "Farther away the water gets a calm, rougher look (seen from orbit).");

        this->shaderWavesScale->setConstraints(0.01f, 10.0f);
        this->wavesIntensity->setConstraints(0.0f, 10.0f);
        this->oceanWavesScale->setConstraints(0.01f, 10.0f);
        this->waveTimeScale->setConstraints(0.0f, 10.0f);
        this->waveFrequencyScale->setConstraints(0.0f, 10.0f);
        this->reflectionStrength->setConstraints(0.0f, 5.0f);
        this->foamRoughness->setConstraints(0.0f, 1.0f);
        this->ambientReduction->setConstraints(0.0f, 5.0f);
        this->diffuseScale->setConstraints(0.0f, 5.0f);
        this->foamIntensity->setConstraints(0.0f, 10.0f);
        this->detailFadeDistance->setConstraints(10.0f, 100000.0f);

        this->nearWaves->setDescription("Near the camera the ocean is refined (quadtree like the PlanetTerra LOD) and gets real waves (Wave0..3). "
                                        "Off = only the static sea level shell.");
        this->nearQuadSize->setDescription("Smallest quad size in metres near the camera. Smaller = rounder waves, more vertices.");
        this->waveFadeDistance->setDescription("Distance in metres at which the waves are faded out completely. Short waves fade out earlier (24 x wave length).");
        this->nearQuadSize->setConstraints(0.25f, 16.0f);
        this->waveFadeDistance->setConstraints(10.0f, 10000.0f);

        this->shoreWaves->setDescription("Surf waves that run toward the coast (with overhanging lip) and foam at the beach. Needs a PlanetTerraComponent on the same game object (bakes the shore map).");
        this->shoreMapResolution->setDescription("Texels per cube face edge of the shore map that the PlanetTerraComponent bakes (terrain height around the coast). 0 = no shore effects. Higher = sharper coast line, more memory (3N x 2N half floats: "
                                                 "2048 = 48 MB, 4096 = 192 MB). Max 4096. Freed when the camera is more than 8 km above the sea.");
        this->shoreMaxDepth->setDescription("Water depth in metres at which the shallow water effects (tint, surf, foam) end.");
        this->shoreMaxDepth->setConstraints(0.1f, 100.0f);
        this->shoreMaxDistance->setDescription("Distance from the coast line in metres over which the surf builds up.");
        this->shoreMaxDistance->setConstraints(1.0f, 1000.0f);
        this->surfWaveLength->setDescription("Distance between two surf waves in metres.");
        this->surfWaveLength->setConstraints(0.5f, 200.0f);
        this->surfSpeed->setDescription("Speed of the surf waves toward the coast in metres per second.");
        this->surfSpeed->setConstraints(0.0f, 50.0f);
        this->surfHeight->setDescription("Height of the surf waves in metres. 0 = no surf geometry (foam and tint stay).");
        this->surfHeight->setConstraints(0.0f, 10.0f);
        this->shoreWaveDamping->setDescription("How much the open sea waves calm down in the shallow water (0 = not at all, 1 = flat at the beach).");
        this->shoreWaveDamping->setConstraints(0.0f, 1.0f);
        this->shoreFoamIntensity->setDescription("Strength of the beach foam and the foam on the breaking surf.");
        this->shoreFoamIntensity->setConstraints(0.0f, 10.0f);
        this->shoreFoamWidth->setDescription("Width of the foam band at the coast line in metres.");
        this->shoreFoamWidth->setConstraints(0.01f, 100.0f);
        this->shallowTint->setDescription("How strongly shallow water takes the Shallow Colour (0 = off).");
        this->shallowTint->setConstraints(0.0f, 1.0f);

        this->addAttributeFilePathData(this->reflectionMap);
    }

    PlanetOceanComponent::~PlanetOceanComponent()
    {
    }

    // =========================================================================
    //  Ogre::Plugin interface
    // =========================================================================

    void PlanetOceanComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<PlanetOceanComponent>(PlanetOceanComponent::getStaticClassId(), PlanetOceanComponent::getStaticClassName());
    }

    void PlanetOceanComponent::initialise()
    {
    }

    void PlanetOceanComponent::shutdown()
    {
    }

    void PlanetOceanComponent::uninstall()
    {
    }

    void PlanetOceanComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    const Ogre::String& PlanetOceanComponent::getName() const
    {
        return this->name;
    }

    // =========================================================================
    //  GameObjectComponent interface
    // =========================================================================

    bool PlanetOceanComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrRadius())
        {
            this->radius->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSegmentsH())
        {
            this->segmentsH->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSegmentsV())
        {
            this->segmentsV->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDatablock())
        {
            this->datablock->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDeepColour())
        {
            this->deepColour->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShallowColour())
        {
            this->shallowColour->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrRoughness())
        {
            this->roughness->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrTransparency())
        {
            this->transparency->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrReflectionMap())
        {
            this->reflectionMap->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Attention: here were two unconditional next_sibling calls. They skipped "Wave Amplitude Scale" and "Wave0 Amplitude", so all
        // following attributes (waves, shore wall ...) were never loaded from the scene (and a null element would have crashed).
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWaveAmplitudeScale())
        {
            this->waveAmplitudeScale->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave0Amplitude())
        {
            this->wave0Amplitude->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave0Frequency())
        {
            this->wave0Frequency->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave0Speed())
        {
            this->wave0Speed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave0Direction())
        {
            this->wave0Direction->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave1Amplitude())
        {
            this->wave1Amplitude->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave1Frequency())
        {
            this->wave1Frequency->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave1Speed())
        {
            this->wave1Speed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave1Direction())
        {
            this->wave1Direction->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave2Amplitude())
        {
            this->wave2Amplitude->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave2Frequency())
        {
            this->wave2Frequency->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave2Speed())
        {
            this->wave2Speed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave2Direction())
        {
            this->wave2Direction->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave3Amplitude())
        {
            this->wave3Amplitude->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave3Frequency())
        {
            this->wave3Frequency->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave3Speed())
        {
            this->wave3Speed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWave3Direction())
        {
            this->wave3Direction->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShoreWall())
        {
            this->shoreWall->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShoreWallWadingDepth())
        {
            this->shoreWallWadingDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShoreWallHeight())
        {
            this->shoreWallHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBrdf())
        {
            this->brdf->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShaderWavesScale())
        {
            this->shaderWavesScale->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWavesIntensity())
        {
            this->wavesIntensity->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrOceanWavesScale())
        {
            this->oceanWavesScale->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWaveTimeScale())
        {
            this->waveTimeScale->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWaveFrequencyScale())
        {
            this->waveFrequencyScale->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrReflectionStrength())
        {
            this->reflectionStrength->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrFoamRoughness())
        {
            this->foamRoughness->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrAmbientReduction())
        {
            this->ambientReduction->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDiffuseScale())
        {
            this->diffuseScale->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrFoamIntensity())
        {
            this->foamIntensity->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDetailFadeDistance())
        {
            this->detailFadeDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrNearWaves())
        {
            this->nearWaves->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrNearQuadSize())
        {
            this->nearQuadSize->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrWaveFadeDistance())
        {
            this->waveFadeDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShoreWaves())
        {
            this->shoreWaves->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShoreMapResolution())
        {
            this->shoreMapResolution->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShoreMaxDepth())
        {
            this->shoreMaxDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShoreMaxDistance())
        {
            this->shoreMaxDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSurfWaveLength())
        {
            this->surfWaveLength->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSurfSpeed())
        {
            this->surfSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSurfHeight())
        {
            this->surfHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShoreWaveDamping())
        {
            this->shoreWaveDamping->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShoreFoamIntensity())
        {
            this->shoreFoamIntensity->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShoreFoamWidth())
        {
            this->shoreFoamWidth->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShallowTint())
        {
            this->shallowTint->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    bool PlanetOceanComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetOceanComponent] Init component for game object: " + this->gameObjectPtr->getName());

        if (true == this->activated->getBool())
        {
            this->createOcean();
        }

        this->postInitDone = true;
        return true;
    }

    bool PlanetOceanComponent::connect(void)
    {
        GameObjectComponent::connect();
        return true;
    }

    bool PlanetOceanComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();
        return true;
    }

    void PlanetOceanComponent::onRemoveComponent(void)
    {
        this->destroyOcean();
        GameObjectComponent::onRemoveComponent();
    }

    void PlanetOceanComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (false == notSimulating && true == this->activated->getBool())
        {
            NOWA::GraphicsModule::getInstance()->updateTrackedClosure(
                this->oceanUpdateClosureId,
                [this](Ogre::Real renderDt)
                {
                    this->ocean->update(static_cast<float>(renderDt));
                },
                false);
        }
    }

    void PlanetOceanComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (PlanetOceanComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (PlanetOceanComponent::AttrRadius() == attribute->getName())
        {
            this->setRadius(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrSegmentsH() == attribute->getName())
        {
            this->segmentsH->setValue(attribute->getUInt());
            if (true == this->postInitDone)
            {
                this->destroyOcean();
                this->createOcean();
            }
        }
        else if (PlanetOceanComponent::AttrSegmentsV() == attribute->getName())
        {
            this->segmentsV->setValue(attribute->getUInt());
            if (true == this->postInitDone)
            {
                this->destroyOcean();
                this->createOcean();
            }
        }
        else if (PlanetOceanComponent::AttrDatablock() == attribute->getName())
        {
            this->datablock->setValue(attribute->getString());
            if (true == this->postInitDone)
            {
                this->destroyOcean();
                this->createOcean();
            }
        }
        else if (PlanetOceanComponent::AttrDeepColour() == attribute->getName())
        {
            this->setDeepColour(attribute->getVector3());
        }
        else if (PlanetOceanComponent::AttrShallowColour() == attribute->getName())
        {
            this->setShallowColour(attribute->getVector3());
        }
        else if (PlanetOceanComponent::AttrRoughness() == attribute->getName())
        {
            this->setRoughness(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrTransparency() == attribute->getName())
        {
            this->setTransparency(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrReflectionMap() == attribute->getName())
        {
            this->setReflectionMap(attribute->getString());
        }
        else if (PlanetOceanComponent::AttrWaveAmplitudeScale() == attribute->getName())
        {
            this->setWaveAmplitudeScale(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave0Amplitude() == attribute->getName())
        {
            this->setWave0Amplitude(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave0Frequency() == attribute->getName())
        {
            this->setWave0Frequency(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave0Speed() == attribute->getName())
        {
            this->setWave0Speed(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave0Direction() == attribute->getName())
        {
            this->setWave0Direction(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave1Amplitude() == attribute->getName())
        {
            this->setWave1Amplitude(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave1Frequency() == attribute->getName())
        {
            this->setWave1Frequency(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave1Speed() == attribute->getName())
        {
            this->setWave1Speed(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave1Direction() == attribute->getName())
        {
            this->setWave1Direction(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave2Amplitude() == attribute->getName())
        {
            this->setWave2Amplitude(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave2Frequency() == attribute->getName())
        {
            this->setWave2Frequency(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave2Speed() == attribute->getName())
        {
            this->setWave2Speed(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave2Direction() == attribute->getName())
        {
            this->setWave2Direction(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave3Amplitude() == attribute->getName())
        {
            this->setWave3Amplitude(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave3Frequency() == attribute->getName())
        {
            this->setWave3Frequency(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave3Speed() == attribute->getName())
        {
            this->setWave3Speed(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWave3Direction() == attribute->getName())
        {
            this->setWave3Direction(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrShoreWall() == attribute->getName())
        {
            // Read by PlanetTerraComponent when it builds its collision tiles
            this->shoreWall->setValue(attribute->getBool());
        }
        else if (PlanetOceanComponent::AttrShoreWallWadingDepth() == attribute->getName())
        {
            this->shoreWallWadingDepth->setValue(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrShoreWallHeight() == attribute->getName())
        {
            this->shoreWallHeight->setValue(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrBrdf() == attribute->getName())
        {
            this->setBrdf(attribute->getListSelectedValue());
        }
        else if (PlanetOceanComponent::AttrShaderWavesScale() == attribute->getName())
        {
            this->setShaderWavesScale(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWavesIntensity() == attribute->getName())
        {
            this->setWavesIntensity(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrOceanWavesScale() == attribute->getName())
        {
            this->setOceanWavesScale(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWaveTimeScale() == attribute->getName())
        {
            this->setWaveTimeScale(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWaveFrequencyScale() == attribute->getName())
        {
            this->setWaveFrequencyScale(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrReflectionStrength() == attribute->getName())
        {
            this->setReflectionStrength(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrFoamRoughness() == attribute->getName())
        {
            this->setFoamRoughness(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrAmbientReduction() == attribute->getName())
        {
            this->setAmbientReduction(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrDiffuseScale() == attribute->getName())
        {
            this->setDiffuseScale(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrFoamIntensity() == attribute->getName())
        {
            this->setFoamIntensity(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrDetailFadeDistance() == attribute->getName())
        {
            this->setDetailFadeDistance(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrNearWaves() == attribute->getName())
        {
            this->setNearWaves(attribute->getBool());
        }
        else if (PlanetOceanComponent::AttrNearQuadSize() == attribute->getName())
        {
            this->setNearQuadSize(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrWaveFadeDistance() == attribute->getName())
        {
            this->setWaveFadeDistance(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrShoreWaves() == attribute->getName())
        {
            this->setShoreWaves(attribute->getBool());
        }
        else if (PlanetOceanComponent::AttrShoreMapResolution() == attribute->getName())
        {
            this->setShoreMapResolution(attribute->getUInt());
        }
        else if (PlanetOceanComponent::AttrShoreMaxDepth() == attribute->getName())
        {
            this->setShoreMaxDepth(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrShoreMaxDistance() == attribute->getName())
        {
            this->setShoreMaxDistance(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrSurfWaveLength() == attribute->getName())
        {
            this->setSurfWaveLength(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrSurfSpeed() == attribute->getName())
        {
            this->setSurfSpeed(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrSurfHeight() == attribute->getName())
        {
            this->setSurfHeight(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrShoreWaveDamping() == attribute->getName())
        {
            this->setShoreWaveDamping(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrShoreFoamIntensity() == attribute->getName())
        {
            this->setShoreFoamIntensity(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrShoreFoamWidth() == attribute->getName())
        {
            this->setShoreFoamWidth(attribute->getReal());
        }
        else if (PlanetOceanComponent::AttrShallowTint() == attribute->getName())
        {
            this->setShallowTint(attribute->getReal());
        }
    }

    void PlanetOceanComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2=uint, 6=real, 7=string, 9=vector3, 12=bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        auto writeAttr = [&](const char* type, const char* attrName, const Ogre::String& data)
        {
            xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", type));
            propertyXML->append_attribute(doc.allocate_attribute("name", attrName));
            propertyXML->append_attribute(doc.allocate_attribute("data", doc.allocate_string(data.c_str())));
            propertiesXML->append_node(propertyXML);
        };

        writeAttr("12", "Activated", XMLConverter::ConvertString(doc, this->activated->getBool()));
        writeAttr("6", "Radius", XMLConverter::ConvertString(doc, this->radius->getReal()));
        writeAttr("2", "SegmentsH", XMLConverter::ConvertString(doc, this->segmentsH->getUInt()));
        writeAttr("2", "SegmentsV", XMLConverter::ConvertString(doc, this->segmentsV->getUInt()));
        writeAttr("7", "Datablock", XMLConverter::ConvertString(doc, this->datablock->getString()));
        writeAttr("9", "Deep Colour", XMLConverter::ConvertString(doc, this->deepColour->getVector3()));
        writeAttr("9", "Shallow Colour", XMLConverter::ConvertString(doc, this->shallowColour->getVector3()));
        writeAttr("6", "Roughness", XMLConverter::ConvertString(doc, this->roughness->getReal()));
        writeAttr("6", "Transparency", XMLConverter::ConvertString(doc, this->transparency->getReal()));
        writeAttr("7", "Reflection Map", XMLConverter::ConvertString(doc, this->reflectionMap->getString()));
        writeAttr("6", "Wave Amplitude Scale", XMLConverter::ConvertString(doc, this->waveAmplitudeScale->getReal()));
        writeAttr("6", "Wave0 Amplitude", XMLConverter::ConvertString(doc, this->wave0Amplitude->getReal()));
        writeAttr("6", "Wave0 Frequency", XMLConverter::ConvertString(doc, this->wave0Frequency->getReal()));
        writeAttr("6", "Wave0 Speed", XMLConverter::ConvertString(doc, this->wave0Speed->getReal()));
        writeAttr("6", "Wave0 Direction", XMLConverter::ConvertString(doc, this->wave0Direction->getReal()));
        writeAttr("6", "Wave1 Amplitude", XMLConverter::ConvertString(doc, this->wave1Amplitude->getReal()));
        writeAttr("6", "Wave1 Frequency", XMLConverter::ConvertString(doc, this->wave1Frequency->getReal()));
        writeAttr("6", "Wave1 Speed", XMLConverter::ConvertString(doc, this->wave1Speed->getReal()));
        writeAttr("6", "Wave1 Direction", XMLConverter::ConvertString(doc, this->wave1Direction->getReal()));
        writeAttr("6", "Wave2 Amplitude", XMLConverter::ConvertString(doc, this->wave2Amplitude->getReal()));
        writeAttr("6", "Wave2 Frequency", XMLConverter::ConvertString(doc, this->wave2Frequency->getReal()));
        writeAttr("6", "Wave2 Speed", XMLConverter::ConvertString(doc, this->wave2Speed->getReal()));
        writeAttr("6", "Wave2 Direction", XMLConverter::ConvertString(doc, this->wave2Direction->getReal()));
        writeAttr("6", "Wave3 Amplitude", XMLConverter::ConvertString(doc, this->wave3Amplitude->getReal()));
        writeAttr("6", "Wave3 Frequency", XMLConverter::ConvertString(doc, this->wave3Frequency->getReal()));
        writeAttr("6", "Wave3 Speed", XMLConverter::ConvertString(doc, this->wave3Speed->getReal()));
        writeAttr("6", "Wave3 Direction", XMLConverter::ConvertString(doc, this->wave3Direction->getReal()));
        writeAttr("12", "Shore Wall", XMLConverter::ConvertString(doc, this->shoreWall->getBool()));
        writeAttr("6", "Shore Wall Wading Depth", XMLConverter::ConvertString(doc, this->shoreWallWadingDepth->getReal()));
        writeAttr("6", "Shore Wall Height", XMLConverter::ConvertString(doc, this->shoreWallHeight->getReal()));
        writeAttr("7", "BRDF", XMLConverter::ConvertString(doc, this->brdf->getListSelectedValue()));
        writeAttr("6", "Shader Waves Scale", XMLConverter::ConvertString(doc, this->shaderWavesScale->getReal()));
        writeAttr("6", "Waves Intensity", XMLConverter::ConvertString(doc, this->wavesIntensity->getReal()));
        writeAttr("6", "Ocean Waves Scale", XMLConverter::ConvertString(doc, this->oceanWavesScale->getReal()));
        writeAttr("6", "Wave Time Scale", XMLConverter::ConvertString(doc, this->waveTimeScale->getReal()));
        writeAttr("6", "Wave Frequency Scale", XMLConverter::ConvertString(doc, this->waveFrequencyScale->getReal()));
        writeAttr("6", "Reflection Strength", XMLConverter::ConvertString(doc, this->reflectionStrength->getReal()));
        writeAttr("6", "Foam Roughness", XMLConverter::ConvertString(doc, this->foamRoughness->getReal()));
        writeAttr("6", "Ambient Reduction", XMLConverter::ConvertString(doc, this->ambientReduction->getReal()));
        writeAttr("6", "Diffuse Scale", XMLConverter::ConvertString(doc, this->diffuseScale->getReal()));
        writeAttr("6", "Foam Intensity", XMLConverter::ConvertString(doc, this->foamIntensity->getReal()));
        writeAttr("6", "Detail Fade Distance", XMLConverter::ConvertString(doc, this->detailFadeDistance->getReal()));
        writeAttr("12", "Near Waves", XMLConverter::ConvertString(doc, this->nearWaves->getBool()));
        writeAttr("6", "Near Quad Size", XMLConverter::ConvertString(doc, this->nearQuadSize->getReal()));
        writeAttr("6", "Wave Fade Distance", XMLConverter::ConvertString(doc, this->waveFadeDistance->getReal()));
        writeAttr("12", "Shore Waves", XMLConverter::ConvertString(doc, this->shoreWaves->getBool()));
        writeAttr("2", "Shore Map Resolution", XMLConverter::ConvertString(doc, this->shoreMapResolution->getUInt()));
        writeAttr("6", "Shore Max Depth", XMLConverter::ConvertString(doc, this->shoreMaxDepth->getReal()));
        writeAttr("6", "Shore Max Distance", XMLConverter::ConvertString(doc, this->shoreMaxDistance->getReal()));
        writeAttr("6", "Surf Wave Length", XMLConverter::ConvertString(doc, this->surfWaveLength->getReal()));
        writeAttr("6", "Surf Speed", XMLConverter::ConvertString(doc, this->surfSpeed->getReal()));
        writeAttr("6", "Surf Height", XMLConverter::ConvertString(doc, this->surfHeight->getReal()));
        writeAttr("6", "Shore Wave Damping", XMLConverter::ConvertString(doc, this->shoreWaveDamping->getReal()));
        writeAttr("6", "Shore Foam Intensity", XMLConverter::ConvertString(doc, this->shoreFoamIntensity->getReal()));
        writeAttr("6", "Shore Foam Width", XMLConverter::ConvertString(doc, this->shoreFoamWidth->getReal()));
        writeAttr("6", "Shallow Tint", XMLConverter::ConvertString(doc, this->shallowTint->getReal()));
    }

    Ogre::String PlanetOceanComponent::getClassName(void) const
    {
        return "PlanetOceanComponent";
    }

    Ogre::String PlanetOceanComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    GameObjectCompPtr PlanetOceanComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PlanetOceanComponentPtr clonedCompPtr(boost::make_shared<PlanetOceanComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->radius->setValue(this->radius->getReal());
        clonedCompPtr->segmentsH->setValue(this->segmentsH->getUInt());
        clonedCompPtr->segmentsV->setValue(this->segmentsV->getUInt());
        clonedCompPtr->datablock->setValue(this->datablock->getString());
        clonedCompPtr->deepColour->setValue(this->deepColour->getVector3());
        clonedCompPtr->shallowColour->setValue(this->shallowColour->getVector3());
        clonedCompPtr->roughness->setValue(this->roughness->getReal());
        clonedCompPtr->transparency->setValue(this->transparency->getReal());
        clonedCompPtr->reflectionMap->setValue(this->reflectionMap->getString());
        clonedCompPtr->waveAmplitudeScale->setValue(this->waveAmplitudeScale->getReal());
        clonedCompPtr->wave0Amplitude->setValue(this->wave0Amplitude->getReal());
        clonedCompPtr->wave0Frequency->setValue(this->wave0Frequency->getReal());
        clonedCompPtr->wave0Speed->setValue(this->wave0Speed->getReal());
        clonedCompPtr->wave0Direction->setValue(this->wave0Direction->getReal());
        clonedCompPtr->wave1Amplitude->setValue(this->wave1Amplitude->getReal());
        clonedCompPtr->wave1Frequency->setValue(this->wave1Frequency->getReal());
        clonedCompPtr->wave1Speed->setValue(this->wave1Speed->getReal());
        clonedCompPtr->wave1Direction->setValue(this->wave1Direction->getReal());
        clonedCompPtr->wave2Amplitude->setValue(this->wave2Amplitude->getReal());
        clonedCompPtr->wave2Frequency->setValue(this->wave2Frequency->getReal());
        clonedCompPtr->wave2Speed->setValue(this->wave2Speed->getReal());
        clonedCompPtr->wave2Direction->setValue(this->wave2Direction->getReal());
        clonedCompPtr->wave3Amplitude->setValue(this->wave3Amplitude->getReal());
        clonedCompPtr->wave3Frequency->setValue(this->wave3Frequency->getReal());
        clonedCompPtr->wave3Speed->setValue(this->wave3Speed->getReal());
        clonedCompPtr->wave3Direction->setValue(this->wave3Direction->getReal());
        clonedCompPtr->shoreWall->setValue(this->shoreWall->getBool());
        clonedCompPtr->shoreWallWadingDepth->setValue(this->shoreWallWadingDepth->getReal());
        clonedCompPtr->shoreWallHeight->setValue(this->shoreWallHeight->getReal());
        clonedCompPtr->brdf->setListSelectedValue(this->brdf->getListSelectedValue());
        clonedCompPtr->shaderWavesScale->setValue(this->shaderWavesScale->getReal());
        clonedCompPtr->wavesIntensity->setValue(this->wavesIntensity->getReal());
        clonedCompPtr->oceanWavesScale->setValue(this->oceanWavesScale->getReal());
        clonedCompPtr->waveTimeScale->setValue(this->waveTimeScale->getReal());
        clonedCompPtr->waveFrequencyScale->setValue(this->waveFrequencyScale->getReal());
        clonedCompPtr->reflectionStrength->setValue(this->reflectionStrength->getReal());
        clonedCompPtr->foamRoughness->setValue(this->foamRoughness->getReal());
        clonedCompPtr->ambientReduction->setValue(this->ambientReduction->getReal());
        clonedCompPtr->diffuseScale->setValue(this->diffuseScale->getReal());
        clonedCompPtr->foamIntensity->setValue(this->foamIntensity->getReal());
        clonedCompPtr->detailFadeDistance->setValue(this->detailFadeDistance->getReal());
        clonedCompPtr->nearWaves->setValue(this->nearWaves->getBool());
        clonedCompPtr->nearQuadSize->setValue(this->nearQuadSize->getReal());
        clonedCompPtr->waveFadeDistance->setValue(this->waveFadeDistance->getReal());
        clonedCompPtr->shoreWaves->setValue(this->shoreWaves->getBool());
        clonedCompPtr->shoreMapResolution->setValue(this->shoreMapResolution->getUInt());
        clonedCompPtr->shoreMaxDepth->setValue(this->shoreMaxDepth->getReal());
        clonedCompPtr->shoreMaxDistance->setValue(this->shoreMaxDistance->getReal());
        clonedCompPtr->surfWaveLength->setValue(this->surfWaveLength->getReal());
        clonedCompPtr->surfSpeed->setValue(this->surfSpeed->getReal());
        clonedCompPtr->surfHeight->setValue(this->surfHeight->getReal());
        clonedCompPtr->shoreWaveDamping->setValue(this->shoreWaveDamping->getReal());
        clonedCompPtr->shoreFoamIntensity->setValue(this->shoreFoamIntensity->getReal());
        clonedCompPtr->shoreFoamWidth->setValue(this->shoreFoamWidth->getReal());
        clonedCompPtr->shallowTint->setValue(this->shallowTint->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    // =========================================================================
    //  Setters / Getters
    // =========================================================================

    void PlanetOceanComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        if (true == activated && nullptr == this->ocean && true == this->postInitDone)
        {
            this->createOcean();
        }
        else if (false == activated && nullptr != this->ocean)
        {
            this->destroyOcean();
        }
    }

    bool PlanetOceanComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void PlanetOceanComponent::setRadius(Ogre::Real radius)
    {
        this->radius->setValue(radius);
        if (true == this->postInitDone)
        {
            this->destroyOcean();
            this->createOcean();
        }
    }

    Ogre::Real PlanetOceanComponent::getRadius(void) const
    {
        return this->radius->getReal();
    }

    void PlanetOceanComponent::setDeepColour(const Ogre::Vector3& colour)
    {
        this->deepColour->setValue(colour);
        if (nullptr != this->ocean)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this, colour]()
            {
                this->ocean->setDeepColour(colour);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetOceanComponent::setDeepColour");
        }
    }

    Ogre::Vector3 PlanetOceanComponent::getDeepColour(void) const
    {
        return this->deepColour->getVector3();
    }

    void PlanetOceanComponent::setShallowColour(const Ogre::Vector3& colour)
    {
        this->shallowColour->setValue(colour);
        if (nullptr != this->ocean)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this, colour]()
            {
                this->ocean->setShallowColour(colour);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetOceanComponent::setShallowColour");
        }
    }

    Ogre::Vector3 PlanetOceanComponent::getShallowColour(void) const
    {
        return this->shallowColour->getVector3();
    }

    void PlanetOceanComponent::setRoughness(Ogre::Real roughness)
    {
        this->roughness->setValue(roughness);
        if (nullptr != this->ocean)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this, roughness]()
            {
                this->ocean->setRoughness(roughness);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetOceanComponent::setRoughness");
        }
    }

    Ogre::Real PlanetOceanComponent::getRoughness(void) const
    {
        return this->roughness->getReal();
    }

    void PlanetOceanComponent::setTransparency(Ogre::Real transparency)
    {
        this->transparency->setValue(transparency);
        if (nullptr != this->ocean)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this, transparency]()
            {
                this->ocean->setTransparency(transparency);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetOceanComponent::setTransparency");
        }
    }

    Ogre::Real PlanetOceanComponent::getTransparency(void) const
    {
        return this->transparency->getReal();
    }

    void PlanetOceanComponent::setReflectionMap(const Ogre::String& cubemapName)
    {
        this->reflectionMap->setValue(cubemapName);
        if (nullptr != this->ocean)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this, cubemapName]()
            {
                this->ocean->setReflectionTextureName(cubemapName);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetOceanComponent::setReflectionMap");
        }
    }

    Ogre::String PlanetOceanComponent::getReflectionMap(void) const
    {
        return this->reflectionMap->getString();
    }

    void PlanetOceanComponent::setWaveAmplitudeScale(Ogre::Real scale)
    {
        this->waveAmplitudeScale->setValue(scale);
        if (nullptr != this->ocean)
        {
            this->ocean->setWaveAmplitudeScale(scale);
        }
    }

    Ogre::Real PlanetOceanComponent::getWaveAmplitudeScale(void) const
    {
        return this->waveAmplitudeScale->getReal();
    }

    void PlanetOceanComponent::setWave0Amplitude(Ogre::Real v)
    {
        this->wave0Amplitude->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(0);
            p.amplitude = v;
            this->ocean->setWave(0, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave0Amplitude(void) const
    {
        return this->wave0Amplitude->getReal();
    }

    void PlanetOceanComponent::setWave0Frequency(Ogre::Real v)
    {
        this->wave0Frequency->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(0);
            p.frequency = v;
            this->ocean->setWave(0, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave0Frequency(void) const
    {
        return this->wave0Frequency->getReal();
    }

    void PlanetOceanComponent::setWave0Speed(Ogre::Real v)
    {
        this->wave0Speed->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(0);
            p.speed = v;
            this->ocean->setWave(0, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave0Speed(void) const
    {
        return this->wave0Speed->getReal();
    }

    void PlanetOceanComponent::setWave0Direction(Ogre::Real v)
    {
        this->wave0Direction->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(0);
            p.directionAngle = v;
            this->ocean->setWave(0, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave0Direction(void) const
    {
        return this->wave0Direction->getReal();
    }

    void PlanetOceanComponent::setWave1Amplitude(Ogre::Real v)
    {
        this->wave1Amplitude->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(1);
            p.amplitude = v;
            this->ocean->setWave(1, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave1Amplitude(void) const
    {
        return this->wave1Amplitude->getReal();
    }

    void PlanetOceanComponent::setWave1Frequency(Ogre::Real v)
    {
        this->wave1Frequency->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(1);
            p.frequency = v;
            this->ocean->setWave(1, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave1Frequency(void) const
    {
        return this->wave1Frequency->getReal();
    }

    void PlanetOceanComponent::setWave1Speed(Ogre::Real v)
    {
        this->wave1Speed->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(1);
            p.speed = v;
            this->ocean->setWave(1, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave1Speed(void) const
    {
        return this->wave1Speed->getReal();
    }

    void PlanetOceanComponent::setWave1Direction(Ogre::Real v)
    {
        this->wave1Direction->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(1);
            p.directionAngle = v;
            this->ocean->setWave(1, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave1Direction(void) const
    {
        return this->wave1Direction->getReal();
    }

    void PlanetOceanComponent::setWave2Amplitude(Ogre::Real v)
    {
        this->wave2Amplitude->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(2);
            p.amplitude = v;
            this->ocean->setWave(2, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave2Amplitude(void) const
    {
        return this->wave2Amplitude->getReal();
    }

    void PlanetOceanComponent::setWave2Frequency(Ogre::Real v)
    {
        this->wave2Frequency->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(2);
            p.frequency = v;
            this->ocean->setWave(2, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave2Frequency(void) const
    {
        return this->wave2Frequency->getReal();
    }

    void PlanetOceanComponent::setWave2Speed(Ogre::Real v)
    {
        this->wave2Speed->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(2);
            p.speed = v;
            this->ocean->setWave(2, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave2Speed(void) const
    {
        return this->wave2Speed->getReal();
    }

    void PlanetOceanComponent::setWave2Direction(Ogre::Real v)
    {
        this->wave2Direction->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(2);
            p.directionAngle = v;
            this->ocean->setWave(2, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave2Direction(void) const
    {
        return this->wave2Direction->getReal();
    }

    void PlanetOceanComponent::setWave3Amplitude(Ogre::Real v)
    {
        this->wave3Amplitude->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(3);
            p.amplitude = v;
            this->ocean->setWave(3, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave3Amplitude(void) const
    {
        return this->wave3Amplitude->getReal();
    }

    void PlanetOceanComponent::setWave3Frequency(Ogre::Real v)
    {
        this->wave3Frequency->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(3);
            p.frequency = v;
            this->ocean->setWave(3, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave3Frequency(void) const
    {
        return this->wave3Frequency->getReal();
    }

    void PlanetOceanComponent::setWave3Speed(Ogre::Real v)
    {
        this->wave3Speed->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(3);
            p.speed = v;
            this->ocean->setWave(3, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave3Speed(void) const
    {
        return this->wave3Speed->getReal();
    }

    void PlanetOceanComponent::setWave3Direction(Ogre::Real v)
    {
        this->wave3Direction->setValue(v);
        if (nullptr != this->ocean)
        {
            PlanetOcean::WaveParams p = this->ocean->getWave(3);
            p.directionAngle = v;
            this->ocean->setWave(3, p);
        }
    }
    Ogre::Real PlanetOceanComponent::getWave3Direction(void) const
    {
        return this->wave3Direction->getReal();
    }

    // =========================================================================
    //  HlmsOcean look (OceanEffectComponent drives these attributes)
    // =========================================================================

    void PlanetOceanComponent::enqueueOceanCommand(std::function<void()>&& command, const char* commandName)
    {
        if (nullptr == this->ocean)
        {
            return;
        }
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(command), commandName);
    }

    void PlanetOceanComponent::setBrdf(const Ogre::String& brdf)
    {
        this->brdf->setListSelectedValue(brdf);
        const Ogre::OceanBrdf::OceanBrdf brdfFlags = mapStringToPlanetOceanBrdf(brdf);
        this->enqueueOceanCommand(
            [this, brdfFlags]()
            {
                this->ocean->setOceanBrdf(static_cast<Ogre::uint32>(brdfFlags));
            },
            "PlanetOceanComponent::setBrdf");
    }

    Ogre::String PlanetOceanComponent::getBrdf(void) const
    {
        return this->brdf->getListSelectedValue();
    }

    void PlanetOceanComponent::setShaderWavesScale(Ogre::Real wavesScale)
    {
        this->shaderWavesScale->setValue(wavesScale);
        this->enqueueOceanCommand(
            [this, wavesScale]()
            {
                this->ocean->setOceanWavesScale(wavesScale);
            },
            "PlanetOceanComponent::setShaderWavesScale");
    }

    Ogre::Real PlanetOceanComponent::getShaderWavesScale(void) const
    {
        return this->shaderWavesScale->getReal();
    }

    void PlanetOceanComponent::setWavesIntensity(Ogre::Real intensity)
    {
        this->wavesIntensity->setValue(intensity);
        this->enqueueOceanCommand(
            [this, intensity]()
            {
                this->ocean->setWavesIntensity(intensity);
            },
            "PlanetOceanComponent::setWavesIntensity");
    }

    Ogre::Real PlanetOceanComponent::getWavesIntensity(void) const
    {
        return this->wavesIntensity->getReal();
    }

    void PlanetOceanComponent::setOceanWavesScale(Ogre::Real wavesScale)
    {
        this->oceanWavesScale->setValue(wavesScale);
        this->enqueueOceanCommand(
            [this, wavesScale]()
            {
                this->ocean->setWavesScale(wavesScale);
            },
            "PlanetOceanComponent::setOceanWavesScale");
    }

    Ogre::Real PlanetOceanComponent::getOceanWavesScale(void) const
    {
        return this->oceanWavesScale->getReal();
    }

    void PlanetOceanComponent::setWaveTimeScale(Ogre::Real timeScale)
    {
        this->waveTimeScale->setValue(timeScale);
        this->enqueueOceanCommand(
            [this, timeScale]()
            {
                this->ocean->setWaveTimeScale(timeScale);
            },
            "PlanetOceanComponent::setWaveTimeScale");
    }

    Ogre::Real PlanetOceanComponent::getWaveTimeScale(void) const
    {
        return this->waveTimeScale->getReal();
    }

    void PlanetOceanComponent::setWaveFrequencyScale(Ogre::Real frequencyScale)
    {
        this->waveFrequencyScale->setValue(frequencyScale);
        this->enqueueOceanCommand(
            [this, frequencyScale]()
            {
                this->ocean->setWaveFrequencyScale(frequencyScale);
            },
            "PlanetOceanComponent::setWaveFrequencyScale");
    }

    Ogre::Real PlanetOceanComponent::getWaveFrequencyScale(void) const
    {
        return this->waveFrequencyScale->getReal();
    }

    void PlanetOceanComponent::setReflectionStrength(Ogre::Real strength)
    {
        this->reflectionStrength->setValue(strength);
        this->enqueueOceanCommand(
            [this, strength]()
            {
                this->ocean->setOceanReflectionStrength(strength);
            },
            "PlanetOceanComponent::setReflectionStrength");
    }

    Ogre::Real PlanetOceanComponent::getReflectionStrength(void) const
    {
        return this->reflectionStrength->getReal();
    }

    void PlanetOceanComponent::setFoamRoughness(Ogre::Real roughness)
    {
        this->foamRoughness->setValue(roughness);
        this->enqueueOceanCommand(
            [this, roughness]()
            {
                this->ocean->setOceanFoamRoughness(roughness);
            },
            "PlanetOceanComponent::setFoamRoughness");
    }

    Ogre::Real PlanetOceanComponent::getFoamRoughness(void) const
    {
        return this->foamRoughness->getReal();
    }

    void PlanetOceanComponent::setAmbientReduction(Ogre::Real reduction)
    {
        this->ambientReduction->setValue(reduction);
        this->enqueueOceanCommand(
            [this, reduction]()
            {
                this->ocean->setOceanAmbientReduction(reduction);
            },
            "PlanetOceanComponent::setAmbientReduction");
    }

    Ogre::Real PlanetOceanComponent::getAmbientReduction(void) const
    {
        return this->ambientReduction->getReal();
    }

    void PlanetOceanComponent::setDiffuseScale(Ogre::Real scale)
    {
        this->diffuseScale->setValue(scale);
        this->enqueueOceanCommand(
            [this, scale]()
            {
                this->ocean->setOceanDiffuseScale(scale);
            },
            "PlanetOceanComponent::setDiffuseScale");
    }

    Ogre::Real PlanetOceanComponent::getDiffuseScale(void) const
    {
        return this->diffuseScale->getReal();
    }

    void PlanetOceanComponent::setFoamIntensity(Ogre::Real intensity)
    {
        this->foamIntensity->setValue(intensity);
        this->enqueueOceanCommand(
            [this, intensity]()
            {
                this->ocean->setOceanFoamIntensity(intensity);
            },
            "PlanetOceanComponent::setFoamIntensity");
    }

    Ogre::Real PlanetOceanComponent::getFoamIntensity(void) const
    {
        return this->foamIntensity->getReal();
    }

    void PlanetOceanComponent::setDetailFadeDistance(Ogre::Real distance)
    {
        this->detailFadeDistance->setValue(distance);
        this->enqueueOceanCommand(
            [this, distance]()
            {
                this->ocean->setDetailFadeDistance(distance);
            },
            "PlanetOceanComponent::setDetailFadeDistance");
    }

    Ogre::Real PlanetOceanComponent::getDetailFadeDistance(void) const
    {
        return this->detailFadeDistance->getReal();
    }

    void PlanetOceanComponent::setNearWaves(bool nearWaves)
    {
        this->nearWaves->setValue(nearWaves);
        this->enqueueOceanCommand(
            [this, nearWaves]()
            {
                this->ocean->setNearWavesEnabled(nearWaves);
            },
            "PlanetOceanComponent::setNearWaves");
    }

    bool PlanetOceanComponent::getNearWaves(void) const
    {
        return this->nearWaves->getBool();
    }

    void PlanetOceanComponent::setNearQuadSize(Ogre::Real quadSize)
    {
        this->nearQuadSize->setValue(quadSize);
        this->enqueueOceanCommand(
            [this, quadSize]()
            {
                this->ocean->setNearQuadSize(quadSize);
            },
            "PlanetOceanComponent::setNearQuadSize");
    }

    Ogre::Real PlanetOceanComponent::getNearQuadSize(void) const
    {
        return this->nearQuadSize->getReal();
    }

    void PlanetOceanComponent::setWaveFadeDistance(Ogre::Real distance)
    {
        this->waveFadeDistance->setValue(distance);
        this->enqueueOceanCommand(
            [this, distance]()
            {
                this->ocean->setWaveFadeDistance(distance);
            },
            "PlanetOceanComponent::setWaveFadeDistance");
    }

    Ogre::Real PlanetOceanComponent::getWaveFadeDistance(void) const
    {
        return this->waveFadeDistance->getReal();
    }

    void PlanetOceanComponent::setShoreWaves(bool value)
    {
        this->shoreWaves->setValue(value);
        this->pushShoreSettings();
    }

    bool PlanetOceanComponent::getShoreWaves(void) const
    {
        return this->shoreWaves->getBool();
    }

    void PlanetOceanComponent::setShoreMapResolution(unsigned int value)
    {
        this->shoreMapResolution->setValue(value);
        this->pushShoreSettings();
    }

    unsigned int PlanetOceanComponent::getShoreMapResolution(void) const
    {
        return this->shoreMapResolution->getUInt();
    }

    void PlanetOceanComponent::setShoreMaxDepth(Ogre::Real value)
    {
        this->shoreMaxDepth->setValue(value);
        this->pushShoreSettings();
    }

    Ogre::Real PlanetOceanComponent::getShoreMaxDepth(void) const
    {
        return this->shoreMaxDepth->getReal();
    }

    void PlanetOceanComponent::setShoreMaxDistance(Ogre::Real value)
    {
        this->shoreMaxDistance->setValue(value);
        this->pushShoreSettings();
    }

    Ogre::Real PlanetOceanComponent::getShoreMaxDistance(void) const
    {
        return this->shoreMaxDistance->getReal();
    }

    void PlanetOceanComponent::setSurfWaveLength(Ogre::Real value)
    {
        this->surfWaveLength->setValue(value);
        this->pushShoreSettings();
    }

    Ogre::Real PlanetOceanComponent::getSurfWaveLength(void) const
    {
        return this->surfWaveLength->getReal();
    }

    void PlanetOceanComponent::setSurfSpeed(Ogre::Real value)
    {
        this->surfSpeed->setValue(value);
        this->pushShoreSettings();
    }

    Ogre::Real PlanetOceanComponent::getSurfSpeed(void) const
    {
        return this->surfSpeed->getReal();
    }

    void PlanetOceanComponent::setSurfHeight(Ogre::Real value)
    {
        this->surfHeight->setValue(value);
        this->pushShoreSettings();
    }

    Ogre::Real PlanetOceanComponent::getSurfHeight(void) const
    {
        return this->surfHeight->getReal();
    }

    void PlanetOceanComponent::setShoreWaveDamping(Ogre::Real value)
    {
        this->shoreWaveDamping->setValue(value);
        this->pushShoreSettings();
    }

    Ogre::Real PlanetOceanComponent::getShoreWaveDamping(void) const
    {
        return this->shoreWaveDamping->getReal();
    }

    void PlanetOceanComponent::setShoreFoamIntensity(Ogre::Real value)
    {
        this->shoreFoamIntensity->setValue(value);
        this->pushShoreSettings();
    }

    Ogre::Real PlanetOceanComponent::getShoreFoamIntensity(void) const
    {
        return this->shoreFoamIntensity->getReal();
    }

    void PlanetOceanComponent::setShoreFoamWidth(Ogre::Real value)
    {
        this->shoreFoamWidth->setValue(value);
        this->pushShoreSettings();
    }

    Ogre::Real PlanetOceanComponent::getShoreFoamWidth(void) const
    {
        return this->shoreFoamWidth->getReal();
    }

    void PlanetOceanComponent::setShallowTint(Ogre::Real value)
    {
        this->shallowTint->setValue(value);
        this->pushShoreSettings();
    }

    Ogre::Real PlanetOceanComponent::getShallowTint(void) const
    {
        return this->shallowTint->getReal();
    }

    bool PlanetOceanComponent::sampleWater(const Ogre::Vector3& worldPosition, Ogre::Vector3& outSurfaceWorld, Ogre::Vector3& outNormalWorld, Ogre::Real& outDepth) const
    {
        outSurfaceWorld = worldPosition;
        outNormalWorld = Ogre::Vector3::UNIT_Y;
        outDepth = -std::numeric_limits<Ogre::Real>::max();

        if (nullptr == this->ocean || nullptr == this->gameObjectPtr)
        {
            return false;
        }

        // Planet-local (the ocean hangs at the planet node)
        const Ogre::Vector3 planetPosition = this->gameObjectPtr->getPosition();
        const Ogre::Quaternion planetOrientation = this->gameObjectPtr->getOrientation();
        const Ogre::Vector3 planetScale = this->gameObjectPtr->getScale();

        const Ogre::Vector3 local = (planetOrientation.Inverse() * (worldPosition - planetPosition)) / planetScale;
        const Ogre::Real localLength = local.length();
        if (localLength < 1e-6f)
        {
            return false;
        }
        const Ogre::Vector3 direction = local / localLength;
        outNormalWorld = (planetOrientation * direction).normalisedCopy();

        Ogre::Vector3 normalLocal = direction;
        const Ogre::Real waveHeight = this->ocean->getWaveHeightLocal(direction, &normalLocal);
        const Ogre::Vector3 surfaceLocal = direction * (this->ocean->getRadius() + waveHeight);

        outSurfaceWorld = planetPosition + planetOrientation * (surfaceLocal * planetScale);
        // Normals transform with the inverse scale
        Ogre::Vector3 normalWorld = planetOrientation * (normalLocal / planetScale);
        if (normalWorld.squaredLength() > 1e-12f)
        {
            outNormalWorld = normalWorld.normalisedCopy();
        }

        // Depth along the planet up direction (positive = below the surface)
        const Ogre::Vector3 upWorld = (planetOrientation * (direction / planetScale)).normalisedCopy();
        outDepth = (outSurfaceWorld - worldPosition).dotProduct(upWorld);
        return true;
    }

    Ogre::Vector3 PlanetOceanComponent::getWaterSurfacePoint(const Ogre::Vector3& worldPosition) const
    {
        Ogre::Vector3 surface, normal;
        Ogre::Real depth = 0.0f;
        this->sampleWater(worldPosition, surface, normal, depth);
        return surface;
    }

    Ogre::Real PlanetOceanComponent::getWaterDepthAt(const Ogre::Vector3& worldPosition) const
    {
        Ogre::Vector3 surface, normal;
        Ogre::Real depth = 0.0f;
        this->sampleWater(worldPosition, surface, normal, depth);
        return depth;
    }

    bool PlanetOceanComponent::isUnderWater(const Ogre::Vector3& worldPosition) const
    {
        Ogre::Vector3 surface, normal;
        Ogre::Real depth = 0.0f;
        return true == this->sampleWater(worldPosition, surface, normal, depth) && depth > 0.0f;
    }

    Ogre::Vector3 PlanetOceanComponent::getWaterNormalAt(const Ogre::Vector3& worldPosition) const
    {
        Ogre::Vector3 surface, normal;
        Ogre::Real depth = 0.0f;
        this->sampleWater(worldPosition, surface, normal, depth);
        return normal;
    }

    PlanetOcean::ShoreSettings PlanetOceanComponent::buildShoreSettings(void) const
    {
        PlanetOcean::ShoreSettings settings;
        // Resolution 0 = no shore effects at all
        settings.shoreWaves = this->shoreWaves->getBool() && this->shoreMapResolution->getUInt() > 0;
        settings.maxDepth = this->shoreMaxDepth->getReal();
        settings.maxDistance = this->shoreMaxDistance->getReal();
        settings.surfWaveLength = this->surfWaveLength->getReal();
        settings.surfSpeed = this->surfSpeed->getReal();
        settings.surfHeight = this->surfHeight->getReal();
        settings.waveDamping = this->shoreWaveDamping->getReal();
        settings.foamIntensity = this->shoreFoamIntensity->getReal();
        settings.foamWidth = this->shoreFoamWidth->getReal();
        settings.shallowTint = this->shallowTint->getReal();
        return settings;
    }

    void PlanetOceanComponent::pushShoreSettings(void)
    {
        const PlanetOcean::ShoreSettings settings = this->buildShoreSettings();
        this->enqueueOceanCommand(
            [this, settings]()
            {
                this->ocean->setShoreSettings(settings);
            },
            "PlanetOceanComponent::pushShoreSettings");
    }

    void PlanetOceanComponent::applyOceanLook(void)
    {
        // Render thread, called right after PlanetOcean::create
        if (nullptr == this->ocean)
        {
            return;
        }

        this->ocean->setWavesIntensity(this->wavesIntensity->getReal());
        this->ocean->setWavesScale(this->oceanWavesScale->getReal());
        this->ocean->setWaveTimeScale(this->waveTimeScale->getReal());
        this->ocean->setWaveFrequencyScale(this->waveFrequencyScale->getReal());
        this->ocean->setDetailFadeDistance(this->detailFadeDistance->getReal());
        this->ocean->setNearWavesEnabled(this->nearWaves->getBool());
        this->ocean->setNearQuadSize(this->nearQuadSize->getReal());
        this->ocean->setWaveFadeDistance(this->waveFadeDistance->getReal());
        this->ocean->setShoreSettings(this->buildShoreSettings());

        this->ocean->setOceanBrdf(static_cast<Ogre::uint32>(mapStringToPlanetOceanBrdf(this->brdf->getListSelectedValue())));
        this->ocean->setOceanWavesScale(this->shaderWavesScale->getReal());
        this->ocean->setOceanReflectionStrength(this->reflectionStrength->getReal());
        this->ocean->setOceanFoamRoughness(this->foamRoughness->getReal());
        this->ocean->setOceanAmbientReduction(this->ambientReduction->getReal());
        this->ocean->setOceanDiffuseScale(this->diffuseScale->getReal());
        this->ocean->setOceanFoamIntensity(this->foamIntensity->getReal());
    }

    PlanetOcean* PlanetOceanComponent::getOcean(void) const
    {
        return this->ocean;
    }

    void PlanetOceanComponent::setDynamic(bool dynamic)
    {
        if (nullptr != this->ocean)
        {
            this->ocean->setDynamic(dynamic);
        }
    }

    // =========================================================================
    //  Private helpers
    // =========================================================================

    void PlanetOceanComponent::createOcean(void)
    {
        if (nullptr != this->ocean)
        {
            return;
        }

        this->ocean = new PlanetOcean(this->gameObjectPtr->getName(), this->gameObjectPtr->getSceneManager());

        for (int w = 0; w < 4; ++w)
        {
            this->applyWaveParam(w);
        }
        this->ocean->setWaveAmplitudeScale(this->waveAmplitudeScale->getReal());

        const float r = this->radius->getReal();
        const int segH = static_cast<int>(this->segmentsH->getUInt());
        const int segV = static_cast<int>(this->segmentsV->getUInt());
        const Ogre::String db = this->datablock->getString();
        const Ogre::Vector3 dc = this->deepColour->getVector3();
        const Ogre::Vector3 sc = this->shallowColour->getVector3();
        const float rou = this->roughness->getReal();
        const float tra = this->transparency->getReal();
        const Ogre::String ref = this->reflectionMap->getString();

        NOWA::GraphicsModule::RenderCommand renderCmd = [this, r, segH, segV, db, dc, sc, rou, tra, ref]()
        {
            if (false == this->ocean->create(r, segH, segV, this->gameObjectPtr->getSceneNode(), db))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetOceanComponent] Failed to create ocean for '" + this->gameObjectPtr->getName() + "'.");
                return;
            }
            this->ocean->setDeepColour(dc);
            this->ocean->setShallowColour(sc);
            this->ocean->setRoughness(rou);
            this->ocean->setTransparency(tra);
            if (false == ref.empty())
            {
                this->ocean->setReflectionTextureName(ref);
            }
            // Ocean look (Waves Intensity, Reflection Strength, Foam ...), also set by OceanEffectComponent
            this->applyOceanLook();

            // Must not be done: PlanetOcean is no own mesh, its belongs to PlanetTerraComponent, so the lines below, would overwrite the item for PlanetTerra and wrong collision hull would be created.
            //// Register ocean item with game object so movableObject is valid.
            //// doNotDestroyMovableObject=true so init() won't destroy the planet item.
            //// It only updates movableObject pointer + flags.
            // this->gameObjectPtr->setDoNotDestroyMovableObject(true);
            // this->gameObjectPtr->init(this->ocean->getItem());
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCmd), "PlanetOceanComponent::createOcean");

        // NOTE: setDoNotDestroyMovableObject moved inside render command above.

        this->oceanUpdateClosureId = this->gameObjectPtr->getName() + PlanetOceanComponent::getStaticClassName() + "::waveUpdate";
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(
            this->oceanUpdateClosureId,
            [this](Ogre::Real renderDt)
            {
                if (nullptr != this->ocean && true == this->activated->getBool())
                {
                    this->ocean->update(static_cast<float>(renderDt));
                }
            },
            false);
    }

    void PlanetOceanComponent::destroyOcean(void)
    {
        if (nullptr == this->ocean)
        {
            return;
        }

        if (false == this->oceanUpdateClosureId.empty())
        {
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->oceanUpdateClosureId);
            this->oceanUpdateClosureId.clear();
        }

        NOWA::GraphicsModule::RenderCommand renderCmd = [this]()
        {
            this->ocean->destroy();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCmd), "PlanetOceanComponent::destroyOcean");

        delete this->ocean;
        this->ocean = nullptr;
    }

    void PlanetOceanComponent::applyWaveParam(int waveIndex)
    {
        if (nullptr == this->ocean)
        {
            return;
        }

        PlanetOcean::WaveParams p = this->ocean->getWave(waveIndex);

        if (waveIndex == 0)
        {
            p.amplitude = this->wave0Amplitude->getReal();
            p.frequency = this->wave0Frequency->getReal();
            p.speed = this->wave0Speed->getReal();
            p.directionAngle = this->wave0Direction->getReal();
        }
        else if (waveIndex == 1)
        {
            p.amplitude = this->wave1Amplitude->getReal();
            p.frequency = this->wave1Frequency->getReal();
            p.speed = this->wave1Speed->getReal();
            p.directionAngle = this->wave1Direction->getReal();
        }
        else if (waveIndex == 2)
        {
            p.amplitude = this->wave2Amplitude->getReal();
            p.frequency = this->wave2Frequency->getReal();
            p.speed = this->wave2Speed->getReal();
            p.directionAngle = this->wave2Direction->getReal();
        }
        else if (waveIndex == 3)
        {
            p.amplitude = this->wave3Amplitude->getReal();
            p.frequency = this->wave3Frequency->getReal();
            p.speed = this->wave3Speed->getReal();
            p.directionAngle = this->wave3Direction->getReal();
        }

        this->ocean->setWave(waveIndex, p);
    }

    // =========================================================================
    //  Lua API
    // =========================================================================

    PlanetOceanComponent* getPlanetOceanComponentFromIndex(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<PlanetOceanComponent>(gameObject->getComponentWithOccurrence<PlanetOceanComponent>(occurrenceIndex)).get();
    }

    PlanetOceanComponent* getPlanetOceanComponent(GameObject* gameObject)
    {
        return makeStrongPtr<PlanetOceanComponent>(gameObject->getComponent<PlanetOceanComponent>()).get();
    }

    PlanetOceanComponent* getPlanetOceanComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<PlanetOceanComponent>(gameObject->getComponentFromName<PlanetOceanComponent>(name)).get();
    }

    void PlanetOceanComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<PlanetOceanComponent, GameObjectComponent>("PlanetOceanComponent")
                .def("setActivated", &PlanetOceanComponent::setActivated)
                .def("isActivated", &PlanetOceanComponent::isActivated)
                .def("setRadius", &PlanetOceanComponent::setRadius)
                .def("getRadius", &PlanetOceanComponent::getRadius)
                .def("setDeepColour", &PlanetOceanComponent::setDeepColour)
                .def("getDeepColour", &PlanetOceanComponent::getDeepColour)
                .def("setShallowColour", &PlanetOceanComponent::setShallowColour)
                .def("getShallowColour", &PlanetOceanComponent::getShallowColour)
                .def("setRoughness", &PlanetOceanComponent::setRoughness)
                .def("getRoughness", &PlanetOceanComponent::getRoughness)
                .def("setTransparency", &PlanetOceanComponent::setTransparency)
                .def("getTransparency", &PlanetOceanComponent::getTransparency)
                .def("setReflectionMap", &PlanetOceanComponent::setReflectionMap)
                .def("getReflectionMap", &PlanetOceanComponent::getReflectionMap)
                .def("setWaveAmplitudeScale", &PlanetOceanComponent::setWaveAmplitudeScale)
                .def("getWaveAmplitudeScale", &PlanetOceanComponent::getWaveAmplitudeScale)
                .def("setWave0Amplitude", &PlanetOceanComponent::setWave0Amplitude)
                .def("getWave0Amplitude", &PlanetOceanComponent::getWave0Amplitude)
                .def("setWave0Frequency", &PlanetOceanComponent::setWave0Frequency)
                .def("getWave0Frequency", &PlanetOceanComponent::getWave0Frequency)
                .def("setWave0Speed", &PlanetOceanComponent::setWave0Speed)
                .def("getWave0Speed", &PlanetOceanComponent::getWave0Speed)
                .def("setWave0Direction", &PlanetOceanComponent::setWave0Direction)
                .def("getWave0Direction", &PlanetOceanComponent::getWave0Direction)
                .def("setWave1Amplitude", &PlanetOceanComponent::setWave1Amplitude)
                .def("getWave1Amplitude", &PlanetOceanComponent::getWave1Amplitude)
                .def("setWave1Frequency", &PlanetOceanComponent::setWave1Frequency)
                .def("getWave1Frequency", &PlanetOceanComponent::getWave1Frequency)
                .def("setWave1Speed", &PlanetOceanComponent::setWave1Speed)
                .def("getWave1Speed", &PlanetOceanComponent::getWave1Speed)
                .def("setWave1Direction", &PlanetOceanComponent::setWave1Direction)
                .def("getWave1Direction", &PlanetOceanComponent::getWave1Direction)
                .def("setWave2Amplitude", &PlanetOceanComponent::setWave2Amplitude)
                .def("getWave2Amplitude", &PlanetOceanComponent::getWave2Amplitude)
                .def("setWave2Frequency", &PlanetOceanComponent::setWave2Frequency)
                .def("getWave2Frequency", &PlanetOceanComponent::getWave2Frequency)
                .def("setWave2Speed", &PlanetOceanComponent::setWave2Speed)
                .def("getWave2Speed", &PlanetOceanComponent::getWave2Speed)
                .def("setWave2Direction", &PlanetOceanComponent::setWave2Direction)
                .def("getWave2Direction", &PlanetOceanComponent::getWave2Direction)
                .def("setWave3Amplitude", &PlanetOceanComponent::setWave3Amplitude)
                .def("getWave3Amplitude", &PlanetOceanComponent::getWave3Amplitude)
                .def("setWave3Frequency", &PlanetOceanComponent::setWave3Frequency)
                .def("getWave3Frequency", &PlanetOceanComponent::getWave3Frequency)
                .def("setWave3Speed", &PlanetOceanComponent::setWave3Speed)
                .def("getWave3Speed", &PlanetOceanComponent::getWave3Speed)
                .def("setWave3Direction", &PlanetOceanComponent::setWave3Direction)
                .def("getWave3Direction", &PlanetOceanComponent::getWave3Direction)
                .def("setBrdf", &PlanetOceanComponent::setBrdf)
                .def("getBrdf", &PlanetOceanComponent::getBrdf)
                .def("setShaderWavesScale", &PlanetOceanComponent::setShaderWavesScale)
                .def("getShaderWavesScale", &PlanetOceanComponent::getShaderWavesScale)
                .def("setWavesIntensity", &PlanetOceanComponent::setWavesIntensity)
                .def("getWavesIntensity", &PlanetOceanComponent::getWavesIntensity)
                .def("setOceanWavesScale", &PlanetOceanComponent::setOceanWavesScale)
                .def("getOceanWavesScale", &PlanetOceanComponent::getOceanWavesScale)
                .def("setWaveTimeScale", &PlanetOceanComponent::setWaveTimeScale)
                .def("getWaveTimeScale", &PlanetOceanComponent::getWaveTimeScale)
                .def("setWaveFrequencyScale", &PlanetOceanComponent::setWaveFrequencyScale)
                .def("getWaveFrequencyScale", &PlanetOceanComponent::getWaveFrequencyScale)
                .def("setReflectionStrength", &PlanetOceanComponent::setReflectionStrength)
                .def("getReflectionStrength", &PlanetOceanComponent::getReflectionStrength)
                .def("setFoamRoughness", &PlanetOceanComponent::setFoamRoughness)
                .def("getFoamRoughness", &PlanetOceanComponent::getFoamRoughness)
                .def("setAmbientReduction", &PlanetOceanComponent::setAmbientReduction)
                .def("getAmbientReduction", &PlanetOceanComponent::getAmbientReduction)
                .def("setDiffuseScale", &PlanetOceanComponent::setDiffuseScale)
                .def("getDiffuseScale", &PlanetOceanComponent::getDiffuseScale)
                .def("setFoamIntensity", &PlanetOceanComponent::setFoamIntensity)
                .def("getFoamIntensity", &PlanetOceanComponent::getFoamIntensity)
                .def("setDetailFadeDistance", &PlanetOceanComponent::setDetailFadeDistance)
                .def("getDetailFadeDistance", &PlanetOceanComponent::getDetailFadeDistance)
                .def("setNearWaves", &PlanetOceanComponent::setNearWaves)
                .def("getNearWaves", &PlanetOceanComponent::getNearWaves)
                .def("setNearQuadSize", &PlanetOceanComponent::setNearQuadSize)
                .def("getNearQuadSize", &PlanetOceanComponent::getNearQuadSize)
                .def("setWaveFadeDistance", &PlanetOceanComponent::setWaveFadeDistance)
                .def("getWaveFadeDistance", &PlanetOceanComponent::getWaveFadeDistance)
                .def("setShoreWaves", &PlanetOceanComponent::setShoreWaves)
                .def("getShoreWaves", &PlanetOceanComponent::getShoreWaves)
                .def("setShoreMapResolution", &PlanetOceanComponent::setShoreMapResolution)
                .def("getShoreMapResolution", &PlanetOceanComponent::getShoreMapResolution)
                .def("setShoreMaxDepth", &PlanetOceanComponent::setShoreMaxDepth)
                .def("getShoreMaxDepth", &PlanetOceanComponent::getShoreMaxDepth)
                .def("setShoreMaxDistance", &PlanetOceanComponent::setShoreMaxDistance)
                .def("getShoreMaxDistance", &PlanetOceanComponent::getShoreMaxDistance)
                .def("setSurfWaveLength", &PlanetOceanComponent::setSurfWaveLength)
                .def("getSurfWaveLength", &PlanetOceanComponent::getSurfWaveLength)
                .def("setSurfSpeed", &PlanetOceanComponent::setSurfSpeed)
                .def("getSurfSpeed", &PlanetOceanComponent::getSurfSpeed)
                .def("setSurfHeight", &PlanetOceanComponent::setSurfHeight)
                .def("getSurfHeight", &PlanetOceanComponent::getSurfHeight)
                .def("setShoreWaveDamping", &PlanetOceanComponent::setShoreWaveDamping)
                .def("getShoreWaveDamping", &PlanetOceanComponent::getShoreWaveDamping)
                .def("setShoreFoamIntensity", &PlanetOceanComponent::setShoreFoamIntensity)
                .def("getShoreFoamIntensity", &PlanetOceanComponent::getShoreFoamIntensity)
                .def("setShoreFoamWidth", &PlanetOceanComponent::setShoreFoamWidth)
                .def("getShoreFoamWidth", &PlanetOceanComponent::getShoreFoamWidth)
                .def("setShallowTint", &PlanetOceanComponent::setShallowTint)
                .def("getShallowTint", &PlanetOceanComponent::getShallowTint)
                .def("getWaterSurfacePoint", &PlanetOceanComponent::getWaterSurfacePoint)
                .def("getWaterDepthAt", &PlanetOceanComponent::getWaterDepthAt)
                .def("isUnderWater", &PlanetOceanComponent::isUnderWater)
                .def("getWaterNormalAt", &PlanetOceanComponent::getWaterNormalAt)];

        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "class inherits GameObjectComponent", PlanetOceanComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setActivated(bool activated)", "Enables or disables the ocean animation.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "bool isActivated()", "Gets whether the ocean is active.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setRadius(float radius)", "Sets the ocean sphere radius. Triggers mesh rebuild.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getRadius()", "Gets the ocean sphere radius.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setDeepColour(Vector3 colour)", "Sets the deep ocean diffuse colour.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "Vector3 getDeepColour()", "Gets the deep ocean colour.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setShallowColour(Vector3 colour)", "Sets the shallow water emissive tint.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "Vector3 getShallowColour()", "Gets the shallow water colour.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setRoughness(float roughness)", "Sets PBS roughness. Uses specular_fresnel workflow. 0.06 = calm ocean.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getRoughness()", "Gets PBS roughness.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setTransparency(float transparency)", "Sets water transparency [0=opaque, 1=fully transparent].");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getTransparency()", "Gets water transparency.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setReflectionMap(String cubemapName)", "Sets optional cubemap for reflections. Empty to skip.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "String getReflectionMap()", "Gets reflection cubemap name.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWaveAmplitudeScale(float scale)", "Global amplitude multiplier. 0 = flat ocean.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWaveAmplitudeScale()", "Gets global wave amplitude scale.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave0Amplitude(float v)", "Wave 0 crest height in metres (calibrated for 50m planet, scales with radius).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave0Amplitude()", "Gets wave 0 amplitude.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave0Frequency(float v)", "Wave 0: waves per 40 m (wave length = 40 m / frequency).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave0Frequency()", "Gets wave 0 frequency.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave0Speed(float v)", "Wave 0: speed as multiplier of the natural deep water wave speed (1 = physical).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave0Speed()", "Gets wave 0 speed.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave0Direction(float v)", "Wave 0 propagation direction in radians (0 = +X axis).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave0Direction()", "Gets wave 0 direction.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave1Amplitude(float v)", "Wave 1 crest height in metres.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave1Amplitude()", "Gets wave 1 amplitude.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave1Frequency(float v)", "Wave 1: waves per 40 m (wave length = 40 m / frequency).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave1Frequency()", "Gets wave 1 frequency.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave1Speed(float v)", "Wave 1: speed as multiplier of the natural deep water wave speed.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave1Speed()", "Gets wave 1 speed.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave1Direction(float v)", "Wave 1 propagation direction in radians.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave1Direction()", "Gets wave 1 direction.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave2Amplitude(float v)", "Wave 2 crest height in metres.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave2Amplitude()", "Gets wave 2 amplitude.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave2Frequency(float v)", "Wave 2: waves per 40 m (wave length = 40 m / frequency).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave2Frequency()", "Gets wave 2 frequency.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave2Speed(float v)", "Wave 2: speed as multiplier of the natural deep water wave speed.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave2Speed()", "Gets wave 2 speed.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave2Direction(float v)", "Wave 2 propagation direction in radians.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave2Direction()", "Gets wave 2 direction.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave3Amplitude(float v)", "Wave 3 crest height in metres.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave3Amplitude()", "Gets wave 3 amplitude.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave3Frequency(float v)", "Wave 3: waves per 40 m (wave length = 40 m / frequency).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave3Frequency()", "Gets wave 3 frequency.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave3Speed(float v)", "Wave 3: speed as multiplier of the natural deep water wave speed.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave3Speed()", "Gets wave 3 speed.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWave3Direction(float v)", "Wave 3 propagation direction in radians.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWave3Direction()", "Gets wave 3 direction.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setBrdf(string brdf)",
            "BRDF of the ocean datablock (Default, CookTorrance, BlinnPhong, DefaultUncorrelated, DefaultSeparateDiffuseFresnel, CookTorranceSeparateDiffuseFresnel, BlinnPhongSeparateDiffuseFresnel).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "string getBrdf()", "Gets the value of setBrdf.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setShaderWavesScale(float wavesScale)", "Shader-side wave detail scale (datablock waves scale).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getShaderWavesScale()", "Gets the value of setShaderWavesScale.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWavesIntensity(float intensity)", "Wave strength of the normals and foam. The sea level never moves.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWavesIntensity()", "Gets the value of setWavesIntensity.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setOceanWavesScale(float wavesScale)", "Size of the wave texture in metres. Larger = bigger waves.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getOceanWavesScale()", "Gets the value of setOceanWavesScale.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWaveTimeScale(float timeScale)", "Speed of the wave animation.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWaveTimeScale()", "Gets the value of setWaveTimeScale.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWaveFrequencyScale(float frequencyScale)", "Frequency of the wave texture.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWaveFrequencyScale()", "Gets the value of setWaveFrequencyScale.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setReflectionStrength(float strength)", "Strength of the reflection.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getReflectionStrength()", "Gets the value of setReflectionStrength.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setFoamRoughness(float roughness)", "Roughness of the foam.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getFoamRoughness()", "Gets the value of setFoamRoughness.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setAmbientReduction(float reduction)", "Reduces the ambient light on the water.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getAmbientReduction()", "Gets the value of setAmbientReduction.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setDiffuseScale(float scale)", "Multiplies deep and shallow colour (1 = neutral for planet colours).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getDiffuseScale()", "Gets the value of setDiffuseScale.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setFoamIntensity(float intensity)", "Strength of the foam on the wave crests.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getFoamIntensity()", "Gets the value of setFoamIntensity.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setDetailFadeDistance(float distance)", "Distance in metres at which the small wave detail is faded out.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getDetailFadeDistance()", "Gets the value of setDetailFadeDistance.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setNearWaves(bool nearWaves)", "Near ocean on/off: finer patches around the camera with real waves (Wave0..3).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "bool getNearWaves()", "Gets whether the near ocean is on.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setNearQuadSize(float quadSize)", "Smallest quad size in metres near the camera.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getNearQuadSize()", "Gets the smallest quad size in metres.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setWaveFadeDistance(float distance)", "Distance in metres at which the waves are faded out completely.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWaveFadeDistance()", "Gets the wave fade distance.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setShoreWaves(bool value)",
            "Surf waves that run toward the coast (with overhanging lip) and foam at the beach. Needs a PlanetTerraComponent on the same game object (bakes the shore map).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "bool getShoreWaves()", "Gets the value of setShoreWaves.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setShoreMapResolution(number value)",
            "Texels per cube face edge of the shore map that the PlanetTerraComponent bakes (terrain height around the coast). 0 = no shore effects. Higher = sharper coast line, more memory (3N x 2N half floats: 2048 = 48 MB, 4096 = 192 MB). Max "
            "4096. Freed when the camera is more than 8 km above the sea.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "number getShoreMapResolution()", "Gets the value of setShoreMapResolution.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setShoreMaxDepth(float value)", "Water depth in metres at which the shallow water effects (tint, surf, foam) end.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getShoreMaxDepth()", "Gets the value of setShoreMaxDepth.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setShoreMaxDistance(float value)", "Distance from the coast line in metres over which the surf builds up.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getShoreMaxDistance()", "Gets the value of setShoreMaxDistance.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setSurfWaveLength(float value)", "Distance between two surf waves in metres.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getSurfWaveLength()", "Gets the value of setSurfWaveLength.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setSurfSpeed(float value)", "Speed of the surf waves toward the coast in metres per second.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getSurfSpeed()", "Gets the value of setSurfSpeed.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setSurfHeight(float value)", "Height of the surf waves in metres. 0 = no surf geometry (foam and tint stay).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getSurfHeight()", "Gets the value of setSurfHeight.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setShoreWaveDamping(float value)", "How much the open sea waves calm down in the shallow water (0 = not at all, 1 = flat at the beach).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getShoreWaveDamping()", "Gets the value of setShoreWaveDamping.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setShoreFoamIntensity(float value)", "Strength of the beach foam and the foam on the breaking surf.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getShoreFoamIntensity()", "Gets the value of setShoreFoamIntensity.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setShoreFoamWidth(float value)", "Width of the foam band at the coast line in metres.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getShoreFoamWidth()", "Gets the value of setShoreFoamWidth.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "void setShallowTint(float value)", "How strongly shallow water takes the Shallow Colour (0 = off).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getShallowTint()", "Gets the value of setShallowTint.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "Vector3 getWaterSurfacePoint(Vector3 worldPosition)",
            "World position of the water surface straight above/below the given world position, with the near waves (not the surf at the coast).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "float getWaterDepthAt(Vector3 worldPosition)", "Metres the position lies below the water surface (negative = above the water).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "bool isUnderWater(Vector3 worldPosition)", "Whether the position lies below the water surface.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetOceanComponent", "Vector3 getWaterNormalAt(Vector3 worldPosition)", "World normal of the water surface above/below the given position.");

        gameObjectClass.def("getPlanetOceanComponentFromName", &getPlanetOceanComponentFromName);
        gameObjectClass.def("getPlanetOceanComponent", (PlanetOceanComponent * (*)(GameObject*)) & getPlanetOceanComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PlanetOceanComponent getPlanetOceanComponent()", "Gets the PlanetOceanComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PlanetOceanComponent getPlanetOceanComponentFromName(String name)", "Gets the PlanetOceanComponent by name.");

        gameObjectControllerClass.def("castPlanetOceanComponent", &GameObjectController::cast<PlanetOceanComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "PlanetOceanComponent castPlanetOceanComponent(PlanetOceanComponent other)", "Casts type for Lua auto completion.");
    }

    bool PlanetOceanComponent::canStaticAddComponent(GameObject* gameObject)
    {
        auto thisCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PlanetOceanComponent>());
        if (nullptr == thisCompPtr)
        {
            return true;
        }
        return false;
    }

} // namespace NOWA
