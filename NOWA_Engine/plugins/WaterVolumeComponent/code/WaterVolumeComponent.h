/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef WATERVOLUMECOMPONENT_H
#define WATERVOLUMECOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

#include <map>
#include <vector>

namespace Ogre
{
    class HlmsPbsDatablock;
}

namespace NOWA
{
    class WorkspaceBaseComponent;

    /**
     * @brief		Turns the game object's mesh (typically a scaled box) into a water region: everything inside it or seen through it
     *				gets distorted, fogged, tinted and lit by caustics like being under water, with an animated waterline on top.
     *				Works exactly like the DistortionComponent: the item is moved into its own render queue
     *				(WorkspaceBaseComponent::WATER_VOLUME_RENDER_QUEUE), which is rendered only into a separate render target
     *				(rt_waterVolume), and a fullscreen pass (WaterVolume/Quad) applies the effect only where that target is set.
     *				Completely independent from the ocean underwater effect (camera-below-ocean fullscreen effect for 3D).
     *
     *				What the item writes into rt_waterVolume (Unlit, no blending, depth check on, depth write off, no culling):
     *				- R: 1 = pixel is covered by a still water volume. A flowing volume (waterfall, 'Flow Speed' > 0) writes
     *				     1 - 0.4 * flowSpeed / MAX_FLOW_SPEED instead, so R > 0.5 always means water and the shader decodes the flow speed.
     *				- G: view depth of the volume's FRONT, divided by the camera far clip distance
     *				- B: view depth of the volume's BACK, divided by the camera far clip distance
     *				- A: this volume's 'Intensity'
     *				Front/back are computed every frame from the item's world AABB and the camera. The shader then knows how much
     *				water lies between the viewer and every pixel (thickness = min(scene depth, back) - front), which is what makes
     *				the fog work for a camera OUTSIDE the water (2.5D side view) instead of fogging by full camera distance.
     *
     *				Look attributes (tints, fog, distortion, caustics, waterline) are uniforms of the one shared fullscreen pass,
     *				so they are GLOBAL for all water volumes - the last changed/created volume wins. 'Intensity' and 'Flow Speed' are per volume.
     *
     *				Wetness (optional): bodies of the categories with a PhysicsActiveComponent inside the volume get wet, their
     *				DatablockPbsComponents are mixed towards a glossy wet look and dry again outside, dripping while they are still wet.
     *				The wet look is written directly into the cloned datablocks of the DatablockPbsComponents (not via their attributes),
     *				so it also works for a DatablockPbsComponent, which has just been added and never been changed, and never ends up in the scene file.
     *				Skipped if the game object also has a WaterSurface2DComponent, which then does the wetness (together with droplets),
     *				so both never fight over the datablocks.
     */
    class EXPORTED WaterVolumeComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<WaterVolumeComponent> WaterVolumeComponentPtr;

    public:
        WaterVolumeComponent();

        virtual ~WaterVolumeComponent();

        /**
         * @see		Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see		Ogre::Plugin::initialise
         */
        virtual void initialise() override;

        /**
         * @see		Ogre::Plugin::shutdown
         */
        virtual void shutdown() override;

        /**
         * @see		Ogre::Plugin::uninstall
         */
        virtual void uninstall() override;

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
         * @see		GameObjectComponent::onCloned
         */
        virtual bool onCloned(void) override;

        /**
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void);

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
         * @see		GameObjectComponent::update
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

        /**
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        /**
         * @see		GameObjectComponent::isActivated
         */
        virtual bool isActivated(void) const override;

        void setIntensity(Ogre::Real intensity);

        Ogre::Real getIntensity(void) const;

        void setWaterTint(const Ogre::Vector3& waterTint);

        Ogre::Vector3 getWaterTint(void) const;

        void setDeepWaterTint(const Ogre::Vector3& deepWaterTint);

        Ogre::Vector3 getDeepWaterTint(void) const;

        void setFogDensity(Ogre::Real fogDensity);

        Ogre::Real getFogDensity(void) const;

        void setDeepThickness(Ogre::Real deepThickness);

        Ogre::Real getDeepThickness(void) const;

        void setAbsorption(Ogre::Real absorption);

        Ogre::Real getAbsorption(void) const;

        void setDistortion(Ogre::Real distortion);

        Ogre::Real getDistortion(void) const;

        void setCausticStrength(Ogre::Real causticStrength);

        Ogre::Real getCausticStrength(void) const;

        void setSurfaceLineStrength(Ogre::Real surfaceLineStrength);

        Ogre::Real getSurfaceLineStrength(void) const;

        /**
         * @brief	Per volume: sets the speed in m/s, with which the water falls down (0 = still water, up to 20). A flowing volume is drawn as a
         *			waterfall: bright streaks scroll down and the left and right rim gets foamy.
         */
        void setFlowSpeed(Ogre::Real flowSpeed);

        Ogre::Real getFlowSpeed(void) const;

        void setWetness(bool wetness);

        bool getWetness(void) const;

        void setCategories(const Ogre::String& categories);

        Ogre::String getCategories(void) const;

        void setWetRoughness(Ogre::Real wetRoughness);

        Ogre::Real getWetRoughness(void) const;

        void setWetClearCoat(Ogre::Real wetClearCoat);

        Ogre::Real getWetClearCoat(void) const;

        void setWetDarkening(Ogre::Real wetDarkening);

        Ogre::Real getWetDarkening(void) const;

        void setDryTime(Ogre::Real dryTime);

        Ogre::Real getDryTime(void) const;

        /**
         * @brief	Gets whether the given game object is inside this water volume right now (position of its center, about half a meter above its feet).
         */
        bool isGameObjectInside(GameObject* gameObject) const;

    public:
        /**
         * @see		GameObjectComponent::getStaticClassId
         */
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("WaterVolumeComponent");
        }

        /**
         * @see		GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "WaterVolumeComponent";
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
            return "Usage: Turns this game object's mesh (typically a scaled box) into a water region. Everything inside it or seen through it "
                   "gets distorted, fogged, tinted and lit by caustics like being under water, with an animated waterline on top - e.g. a pool in "
                   "a 2.5D Jump'n'Run the player can dive into. Works like the DistortionComponent: the mesh itself becomes invisible while active "
                   "and only acts as the region. Only the main camera is supported. "
                   "Note: Tints, fog, distortion, caustics and waterline are shared by ALL water volumes (one fullscreen pass) - the last changed "
                   "or created volume wins. 'Intensity' is per volume. "
                   "Requirements: The game object must be an item (mesh). The main camera's workspace gets 'Use Water Volume' activated automatically.";
        }

        /**
         * @see	GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrIntensity(void)
        {
            return "Intensity";
        }
        static const Ogre::String AttrWaterTint(void)
        {
            return "Water Tint";
        }
        static const Ogre::String AttrDeepWaterTint(void)
        {
            return "Deep Water Tint";
        }
        static const Ogre::String AttrFogDensity(void)
        {
            return "Fog Density";
        }
        static const Ogre::String AttrDeepThickness(void)
        {
            return "Deep Thickness";
        }
        static const Ogre::String AttrAbsorption(void)
        {
            return "Absorption";
        }
        static const Ogre::String AttrDistortion(void)
        {
            return "Distortion";
        }
        static const Ogre::String AttrCausticStrength(void)
        {
            return "Caustic Strength";
        }
        static const Ogre::String AttrSurfaceLineStrength(void)
        {
            return "Surface Line Strength";
        }
        static const Ogre::String AttrFlowSpeed(void)
        {
            return "Flow Speed";
        }
        static const Ogre::String AttrWetness(void)
        {
            return "Wetness";
        }
        static const Ogre::String AttrCategories(void)
        {
            return "Categories";
        }
        static const Ogre::String AttrWetRoughness(void)
        {
            return "Wet Roughness";
        }
        static const Ogre::String AttrWetClearCoat(void)
        {
            return "Wet Clear Coat";
        }
        static const Ogre::String AttrWetDarkening(void)
        {
            return "Wet Darkening";
        }
        static const Ogre::String AttrDryTime(void)
        {
            return "Dry Time";
        }

    private:
        /// Original values of the datablock of one DatablockPbsComponent of a wet game object
        struct WetMaterial
        {
            /// The cloned datablock of the DatablockPbsComponent. Only written, while the component still uses exactly this one.
            Ogre::HlmsPbsDatablock* datablock;
            Ogre::Real roughness;
            Ogre::Vector3 diffuseColor;
            Ogre::Real clearCoat;
            Ogre::Real clearCoatRoughness;
            /// Clear coat only works with the default BRDF
            bool hasClearCoat;
        };

        struct WetEntry
        {
            Ogre::Real wetness;
            /// The wetness, which has been written into the datablocks last time. Datablocks are only written if it changed noticeably.
            Ogre::Real appliedWetness;
            bool inWater;
            Ogre::Real dripTimer;
            std::vector<WetMaterial> originals;
        };

        struct Droplet
        {
            Ogre::Vector3 position;
            Ogre::Vector3 velocity;
            Ogre::Real life;
            Ogre::Real maxLife;
            Ogre::Real size;
        };

        struct DropletVertex
        {
            Ogre::Vector3 position;
            Ogre::ColourValue colour;
        };

        /**
         * @brief The look attributes (shared by all water volumes), read on the logic thread and handed to the render thread.
         */
        struct LookValues
        {
            Ogre::Vector3 waterTint;
            Ogre::Vector3 deepWaterTint;
            Ogre::Real fogDensity;
            Ogre::Real deepThickness;
            Ogre::Real absorption;
            Ogre::Real distortion;
            Ogre::Real causticStrength;
            Ogre::Real surfaceLineStrength;
        };

    private:
        void createWaterVolume(void);

        void destroyWaterVolume(void);

        /**
         * @brief RENDER-THREAD ONLY. Recomputes the front/back view depth of the item's world AABB for the given camera and writes
         *        mask/front/back/intensity into the datablock colour (see class comment for the channel layout).
         */
        void updateVolumeDepthsInternal(Ogre::Camera* camera, Ogre::Real intensity, Ogre::Real flowSpeed);

        /**
         * @brief RENDER-THREAD ONLY. Pushes the shared look attributes into the WaterVolume/Quad fragment program parameters.
         */
        void applyLookParametersInternal(void);

        /**
         * @brief LOGIC THREAD. Reads the look attributes for the render thread.
         */
        LookValues getLookValues(void) const;

        /**
         * @brief RENDER-THREAD ONLY. Writes the given look values into the WaterVolume/Quad fragment program parameters.
         *        Called every frame from the update closure: the values written once on connect got lost the first time a level with water
         *        was entered (the water showed the defaults of WaterVolume.material, e.g. fog density 0.15 instead of 0.5, too bright and
         *        clear), entering the level again showed it right.
         */
        void applyLookValuesInternal(const LookValues& lookValues);

        /**
         * @brief Logic-thread entry point for applyLookParametersInternal(), used by all look attribute setters.
         */
        void applyLookParameters(void);

        Ogre::String getUpdateClosureId(void) const;

        /**
         * @brief	Reads the world AABB of the item, which is the water region for the wetness.
         */
        void readBounds(void);

        void refreshCandidates(void);

        void trackBodies(void);

        void updateWetness(Ogre::Real dt);

        /**
         * @brief	Writes the wet look of the given wetness into all DatablockPbsComponents of the game object. 0 restores the originals exactly.
         */
        void applyWetness(GameObject* gameObject, WetEntry& wetEntry, Ogre::Real wetness);

        void makeWet(GameObject* gameObject);

        void restoreAllWetness(void);

        /**
         * @brief	Whether a WaterSurface2DComponent on this game object does the wetness (and the drips) instead of this component.
         *			Only if it has its own 'Wetness' switched on, else this component does it.
         */
        bool isWetnessDoneByWaterSurface2D(void) const;

        /**
         * @brief	Creates the ManualObject (constant vertex count) for the drips of wet bodies.
         */
        void createDrips(void);

        void destroyDrips(void);

        void spawnDrip(const Ogre::Vector3& position);

        void updateDroplets(Ogre::Real dt);

        void buildDropletVertices(std::vector<DropletVertex>& vertices) const;

        /**
         * @brief RENDER-THREAD ONLY. Uploads the drip vertices into the ManualObject.
         */
        void uploadDropletVerticesInternal(const std::vector<DropletVertex>& vertices);

        Ogre::String getDripClosureId(void) const;

    private:
        Ogre::String name;
        Ogre::String oldDatablockName;
        unsigned int oldRenderQueueIndex;
        bool oldCastShadows;
        /// True while the item's original render queue / cast shadows are stored, i.e. while the volume is created
        bool hasOldRenderQueueIndex;
        Ogre::HlmsUnlitDatablock* waterVolumeDatablock;
        // RENDER-THREAD ONLY: WaterVolume/Quad, fetched once for the per frame look values.
        Ogre::MaterialPtr waterVolumeQuadMaterial;
        // Diagnostics: front/back view depth of the last frame and the timer of the look log (render thread), see the update closure
        Ogre::Real lastFrontDepth;
        Ogre::Real lastBackDepth;
        Ogre::Real lookLogTimer;

        Variant* activated;
        Variant* intensity;
        Variant* waterTint;
        Variant* deepWaterTint;
        Variant* fogDensity;
        Variant* deepThickness;
        Variant* absorption;
        Variant* distortion;
        Variant* causticStrength;
        Variant* surfaceLineStrength;
        Variant* flowSpeed;
        Variant* wetnessEnabled;
        Variant* categories;
        Variant* wetRoughness;
        Variant* wetClearCoat;
        Variant* wetDarkening;
        Variant* dryTime;

        unsigned int categoryId;
        bool boundsValid;
        Ogre::Vector3 boundsMinimum;
        Ogre::Vector3 boundsMaximum;
        std::vector<unsigned long> candidateIds;
        Ogre::Real candidateRefreshTimer;
        std::map<unsigned long, WetEntry> wetEntries;
        std::vector<Droplet> droplets;
        Ogre::SceneNode* dripNode;
        Ogre::ManualObject* dripManualObject;
        bool dripManualObjectBegun;
        Ogre::String dripDatablockName;
    };

}; // namespace end

#endif
