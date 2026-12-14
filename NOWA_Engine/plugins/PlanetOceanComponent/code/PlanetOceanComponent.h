/*
Copyright (c) 2025 Lukas Kalinowski

GPL v3
*/

#ifndef PLANET_OCEAN_COMPONENT_H
#define PLANET_OCEAN_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "planetocean/PlanetOcean.h"

#include <functional>

namespace NOWA
{
    /**
     * @brief Spherical ocean component (static sea level shell with animated detail normals).
     *        Drop onto any GameObject. The ocean sphere is created automatically
     *        during postInit. Radius = sea level, planet-local.
     *        Shore Wall: a PlanetTerraComponent on the same GameObject builds an invisible collision fence
     *        along the coast line into its LOD collision tiles, so characters stop at the water.
     */
    class EXPORTED PlanetOceanComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<PlanetOceanComponent> PlanetOceanComponentPtr;

    public:
        PlanetOceanComponent();

        virtual ~PlanetOceanComponent();

        /**
         * @see Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see Ogre::Plugin::initialise
         */
        virtual void initialise() override;

        /**
         * @see Ogre::Plugin::shutdown
         */
        virtual void shutdown() override;

        /**
         * @see Ogre::Plugin::uninstall
         */
        virtual void uninstall() override;

        /**
         * @see Ogre::Plugin::getName
         */
        virtual const Ogre::String& getName() const override;

        /**
         * @see Ogre::Plugin::getAbiCookie
         */
        virtual void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;

        /**
         * @see GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void) override;

        /**
         * @see GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        /**
         * @see GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        /**
         * @see GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see GameObjectComponent::isProcedural
         */
        virtual bool isProcedural(void) const override
        {
            return true;
        }

        /**
         * @brief Sets whether the component is activated.
         * @param[in] activated Whether to activate the component
         */
        void setActivated(bool activated);

        /**
         * @brief Gets whether the component is activated.
         * @return True if activated
         */
        bool isActivated(void) const;

        /**
         * @brief Sets the ocean sphere radius. Should be slightly larger than the terrain sphere.
         * @param[in] radius Radius in world units
         */
        void setRadius(Ogre::Real radius);

        /**
         * @brief Gets the ocean sphere radius.
         */
        Ogre::Real getRadius(void) const;

        void setDeepColour(const Ogre::Vector3& colour);
        Ogre::Vector3 getDeepColour(void) const;

        void setShallowColour(const Ogre::Vector3& colour);
        Ogre::Vector3 getShallowColour(void) const;

        /** @brief PBS roughness [0.001, 1]. Uses specular_fresnel workflow. 0.06 = calm ocean. */
        void setRoughness(Ogre::Real roughness);
        Ogre::Real getRoughness(void) const;

        /** @brief Water transparency [0=opaque, 1=fully transparent]. */
        void setTransparency(Ogre::Real transparency);
        Ogre::Real getTransparency(void) const;

        /** @brief Optional cubemap name for reflections, empty to skip. */
        void setReflectionMap(const Ogre::String& cubemapName);
        Ogre::String getReflectionMap(void) const;

        /** @brief Global amplitude multiplier for all waves. 0 = flat ocean. */
        void setWaveAmplitudeScale(Ogre::Real scale);
        Ogre::Real getWaveAmplitudeScale(void) const;

        /** @brief Wave crest height in metres (absolute, near ocean). */
        void setWave0Amplitude(Ogre::Real v);
        Ogre::Real getWave0Amplitude(void) const;
        /** @brief Waves per 40 m (wave length = 40 m / frequency). */
        void setWave0Frequency(Ogre::Real v);
        Ogre::Real getWave0Frequency(void) const;
        /** @brief Speed as multiplier of the natural deep water wave speed (1 = physical). */
        void setWave0Speed(Ogre::Real v);
        Ogre::Real getWave0Speed(void) const;
        /** @brief Propagation direction in radians (0 = +X axis). */
        void setWave0Direction(Ogre::Real v);
        Ogre::Real getWave0Direction(void) const;

        void setWave1Amplitude(Ogre::Real v);
        Ogre::Real getWave1Amplitude(void) const;
        void setWave1Frequency(Ogre::Real v);
        Ogre::Real getWave1Frequency(void) const;
        void setWave1Speed(Ogre::Real v);
        Ogre::Real getWave1Speed(void) const;
        void setWave1Direction(Ogre::Real v);
        Ogre::Real getWave1Direction(void) const;

        void setWave2Amplitude(Ogre::Real v);
        Ogre::Real getWave2Amplitude(void) const;
        void setWave2Frequency(Ogre::Real v);
        Ogre::Real getWave2Frequency(void) const;
        void setWave2Speed(Ogre::Real v);
        Ogre::Real getWave2Speed(void) const;
        void setWave2Direction(Ogre::Real v);
        Ogre::Real getWave2Direction(void) const;

        void setWave3Amplitude(Ogre::Real v);
        Ogre::Real getWave3Amplitude(void) const;
        void setWave3Frequency(Ogre::Real v);
        Ogre::Real getWave3Frequency(void) const;
        void setWave3Speed(Ogre::Real v);
        Ogre::Real getWave3Speed(void) const;
        void setWave3Direction(Ogre::Real v);
        Ogre::Real getWave3Direction(void) const;

        // ---- HlmsOcean look (same meaning as OceanComponent, driven by OceanEffectComponent) ----

        /** @brief BRDF of the ocean datablock: Default, CookTorrance, BlinnPhong, DefaultUncorrelated, DefaultSeparateDiffuseFresnel, CookTorranceSeparateDiffuseFresnel, BlinnPhongSeparateDiffuseFresnel. */
        void setBrdf(const Ogre::String& brdf);
        Ogre::String getBrdf(void) const;

        /** @brief Shader-side wave detail scale (HlmsOceanDatablock::setWavesScale). */
        void setShaderWavesScale(Ogre::Real wavesScale);
        Ogre::Real getShaderWavesScale(void) const;

        /** @brief Wave strength of the normals and foam (like OceanComponent Waves Intensity). */
        void setWavesIntensity(Ogre::Real intensity);
        Ogre::Real getWavesIntensity(void) const;

        /** @brief Size of the wave texture in metres (like OceanComponent Ocean Waves Scale, larger = bigger waves). */
        void setOceanWavesScale(Ogre::Real wavesScale);
        Ogre::Real getOceanWavesScale(void) const;

        /** @brief Speed of the wave animation. */
        void setWaveTimeScale(Ogre::Real timeScale);
        Ogre::Real getWaveTimeScale(void) const;

        /** @brief Frequency of the wave texture (multiplies the uv scale). */
        void setWaveFrequencyScale(Ogre::Real frequencyScale);
        Ogre::Real getWaveFrequencyScale(void) const;

        void setReflectionStrength(Ogre::Real strength);
        Ogre::Real getReflectionStrength(void) const;

        void setFoamRoughness(Ogre::Real roughness);
        Ogre::Real getFoamRoughness(void) const;

        void setAmbientReduction(Ogre::Real reduction);
        Ogre::Real getAmbientReduction(void) const;

        /** @brief Multiplies deep/shallow colour. The planet colours are albedo values, so 1 is neutral (OceanComponent uses 0.01 with boosted colours). */
        void setDiffuseScale(Ogre::Real scale);
        Ogre::Real getDiffuseScale(void) const;

        void setFoamIntensity(Ogre::Real intensity);
        Ogre::Real getFoamIntensity(void) const;

        /** @brief Distance in metres at which the small wave detail is completely faded out (rougher, calm look from far away / orbit). */
        void setDetailFadeDistance(Ogre::Real distance);
        Ogre::Real getDetailFadeDistance(void) const;

        // ---- Near ocean (quadtree patches with Gerstner waves around the camera) ----

        /** @brief Near ocean on/off: finer patches around the camera with real waves (Wave0..3). Off = static sea level shell only. */
        void setNearWaves(bool nearWaves);
        bool getNearWaves(void) const;

        /** @brief Smallest quad size in metres near the camera. Smaller = rounder waves, more vertices. */
        void setNearQuadSize(Ogre::Real quadSize);
        Ogre::Real getNearQuadSize(void) const;

        /** @brief Distance in metres at which the waves are faded out completely (short waves fade out earlier). */
        void setWaveFadeDistance(Ogre::Real distance);
        Ogre::Real getWaveFadeDistance(void) const;

        // ---- Shore (surf, foam, shallow tint). The shore map is baked by the PlanetTerraComponent on the same game object ----

        /** @brief Surf waves that run toward the coast (with overhanging lip) and foam at the beach. Needs a PlanetTerraComponent on the same game object (bakes the shore map). */
        void setShoreWaves(bool value);
        bool getShoreWaves(void) const;

        /** @brief Texels per cube face edge of the shore map that the PlanetTerraComponent bakes (terrain height around the coast). 0 = no shore effects. Higher = sharper coast line, more memory (3N x 2N half floats: 2048 = 48 MB, 4096 = 192 MB).
         * Max 4096. Freed when the camera is more than 8 km above the sea. */
        void setShoreMapResolution(unsigned int value);
        unsigned int getShoreMapResolution(void) const;

        /** @brief Water depth in metres at which the shallow water effects (tint, surf, foam) end. */
        void setShoreMaxDepth(Ogre::Real value);
        Ogre::Real getShoreMaxDepth(void) const;

        /** @brief Distance from the coast line in metres over which the surf builds up. */
        void setShoreMaxDistance(Ogre::Real value);
        Ogre::Real getShoreMaxDistance(void) const;

        /** @brief Distance between two surf waves in metres. */
        void setSurfWaveLength(Ogre::Real value);
        Ogre::Real getSurfWaveLength(void) const;

        /** @brief Speed of the surf waves toward the coast in metres per second. */
        void setSurfSpeed(Ogre::Real value);
        Ogre::Real getSurfSpeed(void) const;

        /** @brief Height of the surf waves in metres. 0 = no surf geometry (foam and tint stay). */
        void setSurfHeight(Ogre::Real value);
        Ogre::Real getSurfHeight(void) const;

        /** @brief How much the open sea waves calm down in the shallow water (0 = not at all, 1 = flat at the beach). */
        void setShoreWaveDamping(Ogre::Real value);
        Ogre::Real getShoreWaveDamping(void) const;

        /** @brief Strength of the beach foam and the foam on the breaking surf. */
        void setShoreFoamIntensity(Ogre::Real value);
        Ogre::Real getShoreFoamIntensity(void) const;

        /** @brief Width of the foam band at the coast line in metres. */
        void setShoreFoamWidth(Ogre::Real value);
        Ogre::Real getShoreFoamWidth(void) const;

        /** @brief How strongly shallow water takes the Shallow Colour (0 = off). */
        void setShallowTint(Ogre::Real value);
        Ogre::Real getShallowTint(void) const;

        // ---- Gameplay: water surface (logic thread). Water = scenery, no swimming: e.g. for landing checks, effects, AI ----

        /** @brief World position of the water surface straight above/below the given world position (towards the planet centre),
                   with the near ocean waves (not the surf at the coast). Returns the position itself if there is no ocean. */
        Ogre::Vector3 getWaterSurfacePoint(const Ogre::Vector3& worldPosition) const;

        /** @brief Metres the given world position lies below the water surface (negative = above the water). Very negative without ocean. */
        Ogre::Real getWaterDepthAt(const Ogre::Vector3& worldPosition) const;

        /** @brief Whether the given world position lies below the water surface. */
        bool isUnderWater(const Ogre::Vector3& worldPosition) const;

        /** @brief World normal of the water surface above/below the given world position (planet up without ocean). */
        Ogre::Vector3 getWaterNormalAt(const Ogre::Vector3& worldPosition) const;

        PlanetOcean* getOcean(void) const;

        void setDynamic(bool dynamic);

    public:
        /**
         * @see GameObjectComponent::getStaticClassId
         */
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("PlanetOceanComponent");
        }

        /**
         * @see GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "PlanetOceanComponent";
        }

        /**
         * @see GameObjectComponent::canStaticAddComponent
         */
        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @see GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Creates a spherical ocean around the parent GameObject. "
                   "Radius is the sea level. The sea level never moves; the surface detail is animated in the material. "
                   "Near the camera the ocean is refined (quadtree like the PlanetTerra LOD) and gets real waves (Wave0..3, in metres). "
                   "Shore Wall: together with a PlanetTerraComponent on the same GameObject, characters stop at the coast line. "
                   "Transparency and reflection cubemap are also configurable. "
                   "The water look (Waves Intensity, Reflection Strength, Foam ...) has the same meaning as with OceanComponent and can be driven "
                   "by an OceanEffectComponent (presets) on the same game object.";
        }

        /**
         * @see GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrRadius(void)
        {
            return "Radius";
        }
        static const Ogre::String AttrSegmentsH(void)
        {
            return "SegmentsH";
        }
        static const Ogre::String AttrSegmentsV(void)
        {
            return "SegmentsV";
        }
        static const Ogre::String AttrDatablock(void)
        {
            return "Datablock";
        }
        static const Ogre::String AttrDeepColour(void)
        {
            return "Deep Colour";
        }
        static const Ogre::String AttrShallowColour(void)
        {
            return "Shallow Colour";
        }
        static const Ogre::String AttrRoughness(void)
        {
            return "Roughness";
        }
        static const Ogre::String AttrTransparency(void)
        {
            return "Transparency";
        }
        static const Ogre::String AttrReflectionMap(void)
        {
            return "Reflection Map";
        }
        static const Ogre::String AttrWaveAmplitudeScale(void)
        {
            return "Wave Amplitude Scale";
        }
        static const Ogre::String AttrWave0Amplitude(void)
        {
            return "Wave0 Amplitude";
        }
        static const Ogre::String AttrWave0Frequency(void)
        {
            return "Wave0 Frequency";
        }
        static const Ogre::String AttrWave0Speed(void)
        {
            return "Wave0 Speed";
        }
        static const Ogre::String AttrWave0Direction(void)
        {
            return "Wave0 Direction";
        }
        static const Ogre::String AttrWave1Amplitude(void)
        {
            return "Wave1 Amplitude";
        }
        static const Ogre::String AttrWave1Frequency(void)
        {
            return "Wave1 Frequency";
        }
        static const Ogre::String AttrWave1Speed(void)
        {
            return "Wave1 Speed";
        }
        static const Ogre::String AttrWave1Direction(void)
        {
            return "Wave1 Direction";
        }
        static const Ogre::String AttrWave2Amplitude(void)
        {
            return "Wave2 Amplitude";
        }
        static const Ogre::String AttrWave2Frequency(void)
        {
            return "Wave2 Frequency";
        }
        static const Ogre::String AttrWave2Speed(void)
        {
            return "Wave2 Speed";
        }
        static const Ogre::String AttrWave2Direction(void)
        {
            return "Wave2 Direction";
        }
        static const Ogre::String AttrWave3Amplitude(void)
        {
            return "Wave3 Amplitude";
        }
        static const Ogre::String AttrWave3Frequency(void)
        {
            return "Wave3 Frequency";
        }
        static const Ogre::String AttrWave3Speed(void)
        {
            return "Wave3 Speed";
        }
        static const Ogre::String AttrWave3Direction(void)
        {
            return "Wave3 Direction";
        }
        static const Ogre::String AttrShoreWall(void)
        {
            return "Shore Wall";
        }
        static const Ogre::String AttrShoreWallWadingDepth(void)
        {
            return "Shore Wall Wading Depth";
        }
        static const Ogre::String AttrShoreWallHeight(void)
        {
            return "Shore Wall Height";
        }
        static const Ogre::String AttrBrdf(void)
        {
            return "BRDF";
        }
        static const Ogre::String AttrShaderWavesScale(void)
        {
            return "Shader Waves Scale";
        }
        static const Ogre::String AttrWavesIntensity(void)
        {
            return "Waves Intensity";
        }
        static const Ogre::String AttrOceanWavesScale(void)
        {
            return "Ocean Waves Scale";
        }
        static const Ogre::String AttrWaveTimeScale(void)
        {
            return "Wave Time Scale";
        }
        static const Ogre::String AttrWaveFrequencyScale(void)
        {
            return "Wave Frequency Scale";
        }
        static const Ogre::String AttrReflectionStrength(void)
        {
            return "Reflection Strength";
        }
        static const Ogre::String AttrFoamRoughness(void)
        {
            return "Foam Roughness";
        }
        static const Ogre::String AttrAmbientReduction(void)
        {
            return "Ambient Reduction";
        }
        static const Ogre::String AttrDiffuseScale(void)
        {
            return "Diffuse Scale";
        }
        static const Ogre::String AttrFoamIntensity(void)
        {
            return "Foam Intensity";
        }
        static const Ogre::String AttrDetailFadeDistance(void)
        {
            return "Detail Fade Distance";
        }
        static const Ogre::String AttrNearWaves(void)
        {
            return "Near Waves";
        }
        static const Ogre::String AttrNearQuadSize(void)
        {
            return "Near Quad Size";
        }
        static const Ogre::String AttrWaveFadeDistance(void)
        {
            return "Wave Fade Distance";
        }
        static const Ogre::String AttrShoreWaves(void)
        {
            return "Shore Waves";
        }
        static const Ogre::String AttrShoreMapResolution(void)
        {
            return "Shore Map Resolution";
        }
        static const Ogre::String AttrShoreMaxDepth(void)
        {
            return "Shore Max Depth";
        }
        static const Ogre::String AttrShoreMaxDistance(void)
        {
            return "Shore Max Distance";
        }
        static const Ogre::String AttrSurfWaveLength(void)
        {
            return "Surf Wave Length";
        }
        static const Ogre::String AttrSurfSpeed(void)
        {
            return "Surf Speed";
        }
        static const Ogre::String AttrSurfHeight(void)
        {
            return "Surf Height";
        }
        static const Ogre::String AttrShoreWaveDamping(void)
        {
            return "Shore Wave Damping";
        }
        static const Ogre::String AttrShoreFoamIntensity(void)
        {
            return "Shore Foam Intensity";
        }
        static const Ogre::String AttrShoreFoamWidth(void)
        {
            return "Shore Foam Width";
        }
        static const Ogre::String AttrShallowTint(void)
        {
            return "Shallow Tint";
        }
        static Ogre::String DefaultMaterialName(void)
        {
            return "PlanetOceanDefaultMaterial";
        }

    private:
        void createOcean(void);
        void destroyOcean(void);
        void applyWaveParam(int waveIndex);
        /** Applies all HlmsOcean look attributes to the ocean and its datablock. Render thread only. */
        void applyOceanLook(void);
        /** Water surface sample for a world position (logic thread). False if there is no ocean. */
        bool sampleWater(const Ogre::Vector3& worldPosition, Ogre::Vector3& outSurfaceWorld, Ogre::Vector3& outNormalWorld, Ogre::Real& outDepth) const;
        /** Builds the PlanetOcean::ShoreSettings from the attributes. */
        PlanetOcean::ShoreSettings buildShoreSettings(void) const;
        /** Pushes the shore settings to the ocean (render thread, waits). */
        void pushShoreSettings(void);
        /** Runs the command on the render thread (waits), only if the ocean exists. */
        void enqueueOceanCommand(std::function<void()>&& command, const char* commandName);

    private:
        Ogre::String name;

        PlanetOcean* ocean;

        Variant* activated;
        Variant* radius;
        Variant* segmentsH;
        Variant* segmentsV;
        Variant* datablock;
        Variant* deepColour;
        Variant* shallowColour;
        Variant* roughness;
        Variant* transparency;
        Variant* reflectionMap;
        Variant* waveAmplitudeScale;
        Variant* wave0Amplitude;
        Variant* wave0Frequency;
        Variant* wave0Speed;
        Variant* wave0Direction;
        Variant* wave1Amplitude;
        Variant* wave1Frequency;
        Variant* wave1Speed;
        Variant* wave1Direction;
        Variant* wave2Amplitude;
        Variant* wave2Frequency;
        Variant* wave2Speed;
        Variant* wave2Direction;
        Variant* wave3Amplitude;
        Variant* wave3Frequency;
        Variant* wave3Speed;
        Variant* wave3Direction;
        Variant* shoreWall;
        Variant* shoreWallWadingDepth;
        Variant* shoreWallHeight;
        Variant* brdf;
        Variant* shaderWavesScale;
        Variant* wavesIntensity;
        Variant* oceanWavesScale;
        Variant* waveTimeScale;
        Variant* waveFrequencyScale;
        Variant* reflectionStrength;
        Variant* foamRoughness;
        Variant* ambientReduction;
        Variant* diffuseScale;
        Variant* foamIntensity;
        Variant* detailFadeDistance;
        Variant* nearWaves;
        Variant* nearQuadSize;
        Variant* waveFadeDistance;
        Variant* shoreWaves;
        Variant* shoreMapResolution;
        Variant* shoreMaxDepth;
        Variant* shoreMaxDistance;
        Variant* surfWaveLength;
        Variant* surfSpeed;
        Variant* surfHeight;
        Variant* shoreWaveDamping;
        Variant* shoreFoamIntensity;
        Variant* shoreFoamWidth;
        Variant* shallowTint;

        bool postInitDone;
        Ogre::String oceanUpdateClosureId;
    };

} // namespace NOWA

#endif // PLANET_OCEAN_COMPONENT_H
