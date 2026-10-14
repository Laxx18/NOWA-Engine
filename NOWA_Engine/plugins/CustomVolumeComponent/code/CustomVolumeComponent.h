/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef CUSTOMVOLUMECOMPONENT_H
#define CUSTOMVOLUMECOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

namespace NOWA
{
    /**
     * @brief		Turns the game object's mesh (typically a scaled sphere) into a custom effect region: everything inside it or seen through it
     *				gets tinted, distorted by waves and the region gets a glowing rim. Built for few values, which are driven at runtime, e.g. by the
     *				spectrum analysis of a SimpleSoundComponent via lua, so that a bubble swings with the bass beats of the music.
     *				Works exactly like the WaterVolumeComponent: the item is moved into its own render queue
     *				(WorkspaceBaseComponent::CUSTOM_VOLUME_RENDER_QUEUE), which is rendered only into a separate render target (rt_customVolume),
     *				and a fullscreen pass (CustomVolume/Quad) applies the effect only where that target is set.
     *
     *				What the item writes into rt_customVolume (Unlit, no blending, depth check on, depth write off, no culling):
     *				- R: 0 = no volume, otherwise 0.2 + 0.8 * this volume's 'Pulse'
     *				- G: this volume's 'Intensity'
     *				- B: this volume's 'Ripple' (lets the border swing and brightens the rim)
     *
     *				Look attributes (colour, tint, distortion, waves, rim, pulse scale) are uniforms of the one shared fullscreen pass,
     *				so they are GLOBAL for all custom volumes - the last changed/created volume wins. 'Intensity', 'Pulse' and 'Ripple' are per volume.
     */
    class EXPORTED CustomVolumeComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<CustomVolumeComponent> CustomVolumeComponentPtr;

    public:
        CustomVolumeComponent();

        virtual ~CustomVolumeComponent();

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

        /**
         * @brief Sets the pulse of this volume (0 - 1). Amplifies distortion, rim and glow by 'Pulse Scale'.
         *        With a 'Pulse Release' > 0 the pulse falls back to 0 on its own, so just feed the peaks (e.g. the bass intensity on a beat).
         */
        void setPulse(Ogre::Real pulse);

        Ogre::Real getPulse(void) const;

        /**
         * @brief Raises the pulse to the given value, but never lowers it. Meant for beats: kick(intensity) on every beat,
         *        'Pulse Release' lets it fall back smoothly in between.
         */
        void kick(Ogre::Real pulse);

        void setPulseRelease(Ogre::Real pulseRelease);

        Ogre::Real getPulseRelease(void) const;

        /**
         * @brief Sets the ripple of this volume (0 - 1). Lets the border of the volume swing with the waves (by 'Rim Wobble') and brightens the rim.
         *        Falls back to 0 with 'Pulse Release' as well. Meant for a second part of the spectrum, e.g. the midrange or the snare.
         */
        void setRipple(Ogre::Real ripple);

        Ogre::Real getRipple(void) const;

        /**
         * @brief Raises the ripple to the given value, but never lowers it. Like kick(), but for the border of the volume.
         */
        void kickRipple(Ogre::Real ripple);

        void setColour(const Ogre::Vector3& colour);

        Ogre::Vector3 getColour(void) const;

        void setTintStrength(Ogre::Real tintStrength);

        Ogre::Real getTintStrength(void) const;

        void setDistortion(Ogre::Real distortion);

        Ogre::Real getDistortion(void) const;

        void setWaveFrequency(Ogre::Real waveFrequency);

        Ogre::Real getWaveFrequency(void) const;

        void setWaveSpeed(Ogre::Real waveSpeed);

        Ogre::Real getWaveSpeed(void) const;

        void setRimGlow(Ogre::Real rimGlow);

        Ogre::Real getRimGlow(void) const;

        void setRimWidth(Ogre::Real rimWidth);

        Ogre::Real getRimWidth(void) const;

        void setRimWobble(Ogre::Real rimWobble);

        Ogre::Real getRimWobble(void) const;

        void setPulseScale(Ogre::Real pulseScale);

        Ogre::Real getPulseScale(void) const;

    public:
        /**
         * @see		GameObjectComponent::getStaticClassId
         */
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("CustomVolumeComponent");
        }

        /**
         * @see		GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "CustomVolumeComponent";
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
            return "Usage: Turns this game object's mesh (typically a scaled sphere) into a custom effect region. Everything inside it or seen through it "
                   "gets tinted and distorted by waves, the region gets a glowing rim. 'Pulse' amplifies distortion, rim and glow and is meant to be "
                   "driven at runtime, e.g. by the spectrum analysis of a SimpleSoundComponent via lua: kick(bassIntensity) on every beat, "
                   "kickRipple(midrangeIntensity) lets the border of the volume swing, "
                   "'Pulse Release' lets it fall back in between. Works like the WaterVolumeComponent: the mesh itself becomes invisible while active "
                   "and only acts as the region. Only the main camera is supported. "
                   "Note: Colour, tint, distortion, waves, rim and pulse scale are shared by ALL custom volumes (one fullscreen pass) - the last changed "
                   "or created volume wins. 'Intensity', 'Pulse' and 'Ripple' are per volume. "
                   "Requirements: The game object must be an item (mesh). Do not combine it with a WaterVolumeComponent or DistortionComponent on the "
                   "same game object, they all take over the item's datablock and render queue. The main camera's workspace gets 'Use Custom Volume' "
                   "activated automatically.";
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
        static const Ogre::String AttrPulse(void)
        {
            return "Pulse";
        }
        static const Ogre::String AttrPulseRelease(void)
        {
            return "Pulse Release";
        }
        static const Ogre::String AttrRipple(void)
        {
            return "Ripple";
        }
        static const Ogre::String AttrColour(void)
        {
            return "Colour";
        }
        static const Ogre::String AttrTintStrength(void)
        {
            return "Tint Strength";
        }
        static const Ogre::String AttrDistortion(void)
        {
            return "Distortion";
        }
        static const Ogre::String AttrWaveFrequency(void)
        {
            return "Wave Frequency";
        }
        static const Ogre::String AttrWaveSpeed(void)
        {
            return "Wave Speed";
        }
        static const Ogre::String AttrRimGlow(void)
        {
            return "Rim Glow";
        }
        static const Ogre::String AttrRimWidth(void)
        {
            return "Rim Width";
        }
        static const Ogre::String AttrRimWobble(void)
        {
            return "Rim Wobble";
        }
        static const Ogre::String AttrPulseScale(void)
        {
            return "Pulse Scale";
        }

    private:
        struct LookParameters
        {
            Ogre::Vector3 colour;
            Ogre::Real tintStrength;
            Ogre::Real distortion;
            Ogre::Real waveFrequency;
            Ogre::Real waveSpeed;
            Ogre::Real rimGlow;
            Ogre::Real rimWidth;
            Ogre::Real rimWobble;
            Ogre::Real pulseScale;
        };

        void createCustomVolume(void);

        void destroyCustomVolume(void);

        /**
         * @brief Snapshot of the shared look attributes, taken on the logic thread.
         */
        LookParameters getLookParameters(void) const;

        /**
         * @brief RENDER-THREAD ONLY. Pushes the shared look attributes into the CustomVolume/Quad fragment program parameters.
         */
        static void applyLookParametersInternal(const LookParameters& lookParameters);

        /**
         * @brief Logic-thread entry point for applyLookParametersInternal(), used by all look attribute setters. Fire and forget, so that
         *        lua may change the look every frame (e.g. driven by music) without blocking the logic thread.
         */
        void applyLookParameters(void);

        Ogre::String getUpdateClosureId(void) const;

    private:
        Ogre::String name;
        Ogre::String oldDatablockName;
        unsigned int oldRenderQueueIndex;
        bool oldCastShadows;
        /// True while the item's original render queue / cast shadows are stored, i.e. while the volume is created
        bool hasOldRenderQueueIndex;
        Ogre::HlmsUnlitDatablock* customVolumeDatablock;

        Variant* activated;
        Variant* intensity;
        Variant* pulse;
        Variant* pulseRelease;
        Variant* ripple;
        Variant* colour;
        Variant* tintStrength;
        Variant* distortion;
        Variant* waveFrequency;
        Variant* waveSpeed;
        Variant* rimGlow;
        Variant* rimWidth;
        Variant* rimWobble;
        Variant* pulseScale;
    };

}; // namespace end

#endif
