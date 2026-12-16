/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef CLOUDSCOMPONENT_H
#define CLOUDSCOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/CompositorEffectComponents.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

#include <memory>

namespace NOWA
{
    /**
     * @brief   Procedural volumetric clouds as a post-process compositor effect.
     *
     * The view ray of every pixel is intersected with the cloud layer between "Bottom Height" and "Top Height" (world Y) and
     * marched through it up to the scene depth (clouds behind mountains are hidden, clouds in front of them are drawn).
     *
     * Density per sample:
     *   Weather / coverage  - large 2D blobs (Perlin-Worley texture sampled in XZ, size "Weather Size"), cut by "Coverage".
     *   Shape               - 3D Perlin-Worley noise (64^3, tiles every "Shape Size" world units), shaped by the height
     *                         gradient of "Cloud Type" (0 = flat stratus, 0.5 = stratocumulus, 1 = tall cumulus).
     *   Detail              - 3D Worley noise (32^3, "Detail Size") erodes the edges, "Billow" sets how much.
     *   Wind / evolution    - the clouds drift with "Wind Direction" * "Wind Speed" and slowly change their shape ("Evolution Speed").
     *
     * Light: a few steps toward the sun ("Light Steps", Beer-Lambert with a multi-scattering approximation), Henyey-Greenstein
     * phase ("Silver Lining" = bright edges when looking toward the sun) and ambient light from the scene manager (upper hemisphere),
     * so an AtmosphereComponent that drives the sun and the ambient light also colours the clouds (sunset = orange clouds).
     *
     * Modes:
     *   Volumetric  - full ray march (3D clouds, you can fly through them).
     *   Sky Plane   - one sample on the cloud bottom plane plus one light sample, very cheap (2.5D games, Steam Deck).
     *
     * MSAA: with an MSAA workspace the node "CloudsMsaa" (material Postprocess/CloudsMsaa) is used instead of "Clouds".
     *
     * The two noise textures are generated once on the CPU (shared by all instances) and stay alive until the application ends.
     * Everything is pushed to the shader every frame via a tracked closure, also in the editor, so the clouds can be tuned live.
     *
     * Requirements: "Workspace GameObject Id" must be the game object whose CameraComponent and workspace render the scene.
     */
    class EXPORTED CloudsComponent : public CompositorEffectBaseComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<CloudsComponent> CloudsComponentPtr;

    public:
        CloudsComponent();

        virtual ~CloudsComponent();

        /**
         * @see		Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see		Ogre::Plugin::initialise
         * @note	Do nothing here, because its called far to early and nothing is there of NOWA-Engine yet!
         */
        virtual void initialise() override {};

        /**
         * @see		Ogre::Plugin::shutdown
         * @note	Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
         */
        virtual void shutdown() override {};

        /**
         * @see		Ogre::Plugin::uninstall
         * @note	Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
         */
        virtual void uninstall() override {};

        /**
         * @see		Ogre::Plugin::getName
         */
        virtual const Ogre::String& getName() const override;

        /**
         * @see		Ogre::Plugin::getAbiCookie
         */
        virtual void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;

        /**
         * @see		GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see		GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see		GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see		GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void) override;

        /**
         * @brief   Picks the node that fits the workspace (Clouds or CloudsMsaa), switches the other one off and enables / disables
         *          the chosen one.
         */
        virtual void enableEffect(const Ogre::String& effectName, bool enabled) override;

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        /**
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        /**
         * @brief   Per-frame update: advances wind, evolution and a running coverage fade and pushes all values plus the camera
         *          and the sun to the shader. Runs while simulating and in the editor.
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        // -----------------------------------------------------------------------
        // Layer
        // -----------------------------------------------------------------------
        /** "Volumetric" (full ray march) or "Sky Plane" (cheap, one sample on the bottom plane). Default "Volumetric". */
        void setMode(const Ogre::String& mode);
        Ogre::String getMode(void) const;

        /** World space Y where the cloud layer starts. Default 300. */
        void setBottomHeight(Ogre::Real bottomHeight);
        Ogre::Real getBottomHeight(void) const;

        /** World space Y where the cloud layer ends. Default 700. */
        void setTopHeight(Ogre::Real topHeight);
        Ogre::Real getTopHeight(void) const;

        // -----------------------------------------------------------------------
        // Shape
        // -----------------------------------------------------------------------
        /** How much of the sky is covered. 0 = clear sky, 1 = overcast. Default 0.45. Also stops a running fadeCoverage. */
        void setCoverage(Ogre::Real coverage);
        Ogre::Real getCoverage(void) const;

        /** Fades the coverage to the target value within the given seconds (only while simulating). The attribute keeps its value. */
        void fadeCoverage(Ogre::Real targetCoverage, Ogre::Real durationSeconds);

        /** 0 = flat stratus, 0.5 = stratocumulus, 1 = tall cumulus. Default 0.7. */
        void setCloudType(Ogre::Real cloudType);
        Ogre::Real getCloudType(void) const;

        /** Extinction per world unit at full cloud density. Higher = thicker, darker cores. Default 0.06. */
        void setDensity(Ogre::Real density);
        Ogre::Real getDensity(void) const;

        /** How strongly the detail noise erodes the edges. 0 = smooth blobs, 1 = strong billows. Default 0.6. */
        void setBillow(Ogre::Real billow);
        Ogre::Real getBillow(void) const;

        /** World units after which the 3D shape noise repeats. Bigger = bigger clouds. Default 1200. */
        void setShapeSize(Ogre::Real shapeSize);
        Ogre::Real getShapeSize(void) const;

        /** World units after which the 3D detail noise repeats. Default 250. */
        void setDetailSize(Ogre::Real detailSize);
        Ogre::Real getDetailSize(void) const;

        /** World units of the coverage (weather) map. Bigger = larger cloud fields and larger gaps. Default 6000. */
        void setWeatherSize(Ogre::Real weatherSize);
        Ogre::Real getWeatherSize(void) const;

        // -----------------------------------------------------------------------
        // Motion
        // -----------------------------------------------------------------------
        /** Direction of the wind in world XZ (x = X, y = Z), normalised internally. Default (1, 0.3). */
        void setWindDirection(const Ogre::Vector2& windDirection);
        Ogre::Vector2 getWindDirection(void) const;

        /** World units per second the clouds drift. Default 8. */
        void setWindSpeed(Ogre::Real windSpeed);
        Ogre::Real getWindSpeed(void) const;

        /** Sets wind direction and speed at once. */
        void setWind(const Ogre::Vector2& windDirection, Ogre::Real windSpeed);

        /** How fast the clouds change their shape (world units per second through the noise). Default 3. */
        void setEvolutionSpeed(Ogre::Real evolutionSpeed);
        Ogre::Real getEvolutionSpeed(void) const;

        // -----------------------------------------------------------------------
        // Light
        // -----------------------------------------------------------------------
        /** Game object id of the sun (LightDirectionalComponent). 0 = main light. Default 0. */
        void setLightGameObjectId(unsigned long lightGameObjectId);
        unsigned long getLightGameObjectId(void) const;

        /** Bright cloud edges when looking toward the sun (forward scattering). 0 = none, 1 = strong. Default 0.6. */
        void setSilverLining(Ogre::Real silverLining);
        Ogre::Real getSilverLining(void) const;

        /** How much ambient (sky) light the clouds get. Default 1. */
        void setAmbientStrength(Ogre::Real ambientStrength);
        Ogre::Real getAmbientStrength(void) const;

        /** Overall brightness multiplier of the cloud light. Default 1. */
        void setBrightness(Ogre::Real brightness);
        Ogre::Real getBrightness(void) const;

        /** Colour (albedo) of the clouds. Default white. */
        void setCloudColor(const Ogre::Vector3& cloudColor);
        Ogre::Vector3 getCloudColor(void) const;

        // -----------------------------------------------------------------------
        // Quality
        // -----------------------------------------------------------------------
        /** Ray march steps through the layer (Volumetric only). Default 32 (e.g. 24 on the Steam Deck, 48 on a desktop). */
        void setMarchSteps(int marchSteps);
        int getMarchSteps(void) const;

        /** Steps toward the sun per cloud sample (0 = no self shadowing). Default 4. */
        void setLightSteps(int lightSteps);
        int getLightSteps(void) const;

        /** Camera distance up to which clouds are drawn. Default 12000. */
        void setMaxDistance(Ogre::Real maxDistance);
        Ogre::Real getMaxDistance(void) const;

        /** Fraction of "Max Distance" over which the clouds fade out toward the horizon. Default 0.35. */
        void setHorizonFade(Ogre::Real horizonFade);
        Ogre::Real getHorizonFade(void) const;

        /** Share of the last frames in the half-resolution clouds (temporal accumulation). 0 = only the current frame,
         *  0.9 = smooth (default), max 0.97. Higher values hide the jitter of few march steps but smear fast changes a little. */
        void setTemporalBlend(Ogre::Real temporalBlend);
        Ogre::Real getTemporalBlend(void) const;

        /** Only clouds on a planet shell (written by the UniversumComponent for the nearest planet with clouds), never the flat
         *  world-Y layer. For universe scenes: no layer in space or in the editor. Default false. */
        void setPlanetOnly(bool planetOnly);
        bool getPlanetOnly(void) const;

    public:
        /**
         * @see		GameObjectComponent::getStaticClassId
         */
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("CloudsComponent");
        }

        /**
         * @see		GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "CloudsComponent";
        }

        /**
         * @see		GameObjectComponent::canStaticAddComponent
         */
        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Requirements: A camera component and a workspace component on the game object of 'Workspace GameObject Id'.\n"
                   "Procedural volumetric clouds: the view ray of every pixel is marched through the cloud layer between 'Bottom Height' and 'Top Height'.\n"
                   "\n"
                   "Coverage: 0 = clear sky, 1 = overcast. Cloud Type: 0 = flat stratus, 1 = tall cumulus.\n"
                   "Density: how thick the clouds are. Billow: how strongly the edges are eroded.\n"
                   "Shape Size / Detail Size / Weather Size: world sizes of the noises, bigger = bigger clouds.\n"
                   "Wind Direction / Wind Speed / Evolution Speed: drifting and changing clouds.\n"
                   "The sun is the LightDirectionalComponent of 'Light GameObject Id' (0 = main light), the ambient light comes from the scene,\n"
                   "so an AtmosphereComponent (time of day) colours the clouds too.\n"
                   "Mode 'Sky Plane' is a cheap flat variant for 2.5D games and the Steam Deck.\n"
                   "The clouds are marched at half resolution with a different start every frame; 'Temporal Blend' averages the frames\n"
                   "(reprojected with the camera motion), so fewer 'March Steps' still look smooth.\n"
                   "\n"
                   "Works with and without MSAA. Changes are visible in the editor right away.";
        }

        /**
         * @see	GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    public:
        static const Ogre::String AttrMode(void)
        {
            return "Mode";
        }
        static const Ogre::String AttrBottomHeight(void)
        {
            return "Bottom Height";
        }
        static const Ogre::String AttrTopHeight(void)
        {
            return "Top Height";
        }
        static const Ogre::String AttrCoverage(void)
        {
            return "Coverage";
        }
        static const Ogre::String AttrCloudType(void)
        {
            return "Cloud Type";
        }
        static const Ogre::String AttrDensity(void)
        {
            return "Density";
        }
        static const Ogre::String AttrBillow(void)
        {
            return "Billow";
        }
        static const Ogre::String AttrShapeSize(void)
        {
            return "Shape Size";
        }
        static const Ogre::String AttrDetailSize(void)
        {
            return "Detail Size";
        }
        static const Ogre::String AttrWeatherSize(void)
        {
            return "Weather Size";
        }
        static const Ogre::String AttrWindDirection(void)
        {
            return "Wind Direction";
        }
        static const Ogre::String AttrWindSpeed(void)
        {
            return "Wind Speed";
        }
        static const Ogre::String AttrEvolutionSpeed(void)
        {
            return "Evolution Speed";
        }
        static const Ogre::String AttrLightGameObjectId(void)
        {
            return "Light GameObject Id";
        }
        static const Ogre::String AttrSilverLining(void)
        {
            return "Silver Lining";
        }
        static const Ogre::String AttrAmbientStrength(void)
        {
            return "Ambient Strength";
        }
        static const Ogre::String AttrBrightness(void)
        {
            return "Brightness";
        }
        static const Ogre::String AttrCloudColor(void)
        {
            return "Cloud Color";
        }
        static const Ogre::String AttrMarchSteps(void)
        {
            return "March Steps";
        }
        static const Ogre::String AttrLightSteps(void)
        {
            return "Light Steps";
        }
        static const Ogre::String AttrMaxDistance(void)
        {
            return "Max Distance";
        }
        static const Ogre::String AttrHorizonFade(void)
        {
            return "Horizon Fade";
        }
        static const Ogre::String AttrTemporalBlend(void)
        {
            return "Temporal Blend";
        }
        static const Ogre::String AttrPlanetOnly(void)
        {
            return "Planet Only";
        }

    private:
        bool isWorkspaceMsaa(void) const;
        void resolvePass(bool msaa);
        Ogre::Camera* resolveCamera(void) const;
        Ogre::Light* resolveSunLight(void) const;

        /**
         * @brief   Creates the shared 3D noise textures (once per application) and binds them to texture units 2 and 3 of both
         *          cloud materials. Runs on the render thread.
         */
        void createNoiseTextures(void);

    private:
        /**
         * @brief   Camera of the last rendered frame for the temporal reprojection. Only used on the render thread (in the update
         *          closure); the logic thread only increments historyResetCount, the closure compares it with seenResetCount.
         */
        struct TemporalState
        {
            Ogre::Matrix4 previousProjection = Ogre::Matrix4::IDENTITY;
            Ogre::Matrix4 previousViewRotation = Ogre::Matrix4::IDENTITY;
            Ogre::Vector3 previousCameraPosition = Ogre::Vector3::ZERO;
            Ogre::Pass* previousMarchPass = nullptr;
            unsigned int frameIndex = 0;
            unsigned int seenResetCount = 0;
            bool hasPrevious = false;
        };

    private:
        Ogre::String name;
        Ogre::MaterialPtr cloudsMaterial;
        Ogre::Pass* cloudsPass;
        Ogre::Pass* temporalPass;
        Ogre::Pass* compositePass;
        std::shared_ptr<TemporalState> temporalState;
        unsigned int historyResetCount;
        bool cameraWarningLogged;

        // Runtime state (main thread)
        Ogre::Real runtimeCoverage;
        Ogre::Real fadeTargetCoverage;
        Ogre::Real fadeCoverageSpeed;
        double windOffsetX;
        double windOffsetZ;
        double evolutionOffset;

        Variant* mode;
        Variant* bottomHeight;
        Variant* topHeight;
        Variant* coverage;
        Variant* cloudType;
        Variant* density;
        Variant* billow;
        Variant* shapeSize;
        Variant* detailSize;
        Variant* weatherSize;
        Variant* windDirection;
        Variant* windSpeed;
        Variant* evolutionSpeed;
        Variant* lightGameObjectId;
        Variant* silverLining;
        Variant* ambientStrength;
        Variant* brightness;
        Variant* cloudColor;
        Variant* marchSteps;
        Variant* lightSteps;
        Variant* maxDistance;
        Variant* horizonFade;
        Variant* temporalBlend;
        Variant* planetOnly;
    };

}; // namespace end

#endif
