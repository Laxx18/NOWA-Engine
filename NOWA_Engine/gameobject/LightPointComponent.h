#ifndef LIGHT_POINT_COMPONENT_H
#define LIGHT_POINT_COMPONENT_H

#include "GameObjectComponent.h"

namespace NOWA
{
    class EXPORTED LightPointComponent : public GameObjectComponent
    {
    public:
        typedef boost::shared_ptr<NOWA::LightPointComponent> LightPointCompPtr;

    public:
        LightPointComponent();

        virtual ~LightPointComponent();

        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        virtual bool postInit(void) override;

        /**
         * @see		GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see		GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        virtual Ogre::String getClassName(void) const override;

        virtual Ogre::String getParentClassName(void) const override;

        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("LightPointComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "LightPointComponent";
        }

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
        {
        }

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Creates a point light. 'Flicker Strength' > 0 lets the light flicker like a torch or a fire (only while simulating).";
        }

        static std::optional<NOWA::GameObjectTypeDescriptor> getStaticTypeDescriptor()
        {
            NOWA::GameObjectTypeDescriptor desc;
            desc.type = NOWA::CUSTOM;
            desc.displayName = "Light (Point)";
            desc.meshToDisplay = "LightPoint.mesh";
            desc.needsMeshItem = true;
            desc.autoComponents = {LightPointComponent::getStaticClassName()};
            return desc;
        }

        /**
         * @see		GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        virtual void setActivated(bool activated) override;

        virtual bool isActivated(void) const override;

        void setDiffuseColor(const Ogre::Vector3& diffuseColor);

        Ogre::Vector3 getDiffuseColor(void) const;

        void setSpecularColor(const Ogre::Vector3& specularColor);

        Ogre::Vector3 getSpecularColor(void) const;

        void setPowerScale(Ogre::Real powerScale);

        Ogre::Real getPowerScale(void) const;

        /**
         * @brief	Gets the power scale the light has in this frame: 'Power Scale' including the flicker.
         *			E.g. used by the light glow of CompositorEffectFogComponent, so the halo flickers with the light.
         * @return	The current power scale.
         */
        Ogre::Real getCurrentPowerScale(void) const;

        /**
         * @brief	Sets how strong the light flickers like a torch or a fire. 0 = no flicker, 0.3 = torch, 1 = wild fire.
         *			The flicker only runs while simulating, in the editor the light keeps its 'Power Scale'.
         * @param[in] flickerStrength	The flicker strength (0..1).
         */
        void setFlickerStrength(Ogre::Real flickerStrength);

        Ogre::Real getFlickerStrength(void) const;

        /**
         * @brief	Sets how fast the light flickers. E.g. 6 calm candle, 10 torch, 16 nervous fire.
         * @param[in] flickerSpeed	The flicker speed.
         */
        void setFlickerSpeed(Ogre::Real flickerSpeed);

        Ogre::Real getFlickerSpeed(void) const;

        void setAttenuationMode(const Ogre::String& attenuationMode);

        Ogre::String getAttenuationMode(void) const;

        void setAttenuationRange(Ogre::Real attenuationRange);

        Ogre::Real getAttenuationRange(void) const;

        void setAttenuationConstant(Ogre::Real attenuationConstant);

        Ogre::Real getAttenuationConstant(void) const;

        void setAttenuationLinear(Ogre::Real attenuationLinear);

        Ogre::Real getAttenuationLinear(void) const;

        void setAttenuationQuadratic(Ogre::Real attenuationQuadratic);

        Ogre::Real getAttenuationQuadratic(void) const;

        void setCastShadows(bool castShadows);

        bool getCastShadows(void) const;

        void setShowDummyEntity(bool showDummyEntity);

        bool getShowDummyEntity(void) const;

        void setAttenuationRadius(Ogre::Real attenuationRadius);

        Ogre::Real getAttenuationRadius(void) const;

        void setAttenuationLumThreshold(Ogre::Real attenuationLumThreshold);

        Ogre::Real getAttenuationLumThreshold(void) const;

        Ogre::Light* getOgreLight(void) const;

    public:
        static const Ogre::String AttrDiffuseColor(void)
        {
            return "Diffuse Color";
        }
        static const Ogre::String AttrSpecularColor(void)
        {
            return "Specular Color";
        }
        static const Ogre::String AttrPowerScale(void)
        {
            return "Power Scale";
        }
        static const Ogre::String AttrAttenuationMode(void)
        {
            return "Attenuation Mode";
        }
        static const Ogre::String AttrAttenuationRange(void)
        {
            return "Att-range";
        }
        static const Ogre::String AttrAttenuationConstant(void)
        {
            return "Att-Constant";
        }
        static const Ogre::String AttrAttenuationLinear(void)
        {
            return "Att-Linear";
        }
        static const Ogre::String AttrAttenuationQuadratic(void)
        {
            return "Att-Quadratic";
        }
        static const Ogre::String AttrAttenuationRadius(void)
        {
            return "Att-Radius";
        }
        static const Ogre::String AttrAttenuationLumThreshold(void)
        {
            return "Att-LumThreshold";
        }
        static const Ogre::String AttrCastShadows(void)
        {
            return "Cast Shadows";
        }
        static const Ogre::String AttrShowDummyItem(void)
        {
            return "Show Dummy Item";
        }
        static const Ogre::String AttrFlickerStrength(void)
        {
            return "Flicker Strength";
        }
        static const Ogre::String AttrFlickerSpeed(void)
        {
            return "Flicker Speed";
        }

    private:
        void createLight(void);

        /**
         * @brief	Stops the flicker: removes the render closure and gives the light its 'Power Scale' back.
         */
        void stopFlicker(void);

        Ogre::String getFlickerClosureId(void) const;

    private:
        Ogre::Light* light;
        Ogre::Item* dummyItem;
        // Variant* lightType;
        Variant* diffuseColor;
        Variant* specularColor;
        Variant* powerScale;

        Variant* attenuationMode;
        Variant* attenuationRange;
        Variant* attenuationConstant;
        Variant* attenuationLinear;
        Variant* attenuationQuadratic;
        Variant* attenuationRadius;
        Variant* attenuationLumThreshold;
        Variant* castShadows;
        // ShowDummyEntity will neither be loaded nor saved
        Variant* showDummyEntity;
        Variant* flickerStrength;
        Variant* flickerSpeed;

        Ogre::Real flickerTime;
        Ogre::Real flickerPhase;
        Ogre::Real currentPowerScale;
        bool flickerRunning;
    };

}; // namespace end

#endif