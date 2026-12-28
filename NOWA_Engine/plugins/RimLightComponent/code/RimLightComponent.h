/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef RIM_LIGHT_COMPONENT_H
#define RIM_LIGHT_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "gameobject/GameObjectController.h"

namespace Ogre
{
    class HlmsPbsDatablock;
}

namespace NOWA
{
    class HlmsRim;

    /**
     * @class RimLightComponent
     * @brief Gives the item of the owner GameObject a rim light: a bright edge along its silhouette, so that it stands out against a background of similar colour.
     *        For every sub item a copy of its current PBS datablock is made in HlmsRim (media/Hlms/Rim). The copy has the same textures and settings,
     *        the rim is added in the pixel shader from normal and view direction. Works with skinned meshes, needs no extra pass.
     *
     *        Attention: Changes of the original datablock after the copy (e.g. by a DatablockPbsComponent at runtime) are not seen by the copy.
     *        The copy is made again when the component is activated, when the simulation starts and when a sub item got another datablock.
     *
     * Lua example:
     * @code
     *   local rim = go:getRimLightComponent()
     *   rim:setIntensity(1.5)
     *   rim:pulse(Vector3(1, 0.2, 0.1), 4, 0.4)   -- red flash when hit, fades back to the normal rim within 0.4 s
     * @endcode
     */
    class EXPORTED RimLightComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<RimLightComponent> RimLightCompPtr;

    public:
        RimLightComponent();

        virtual ~RimLightComponent();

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

        virtual unsigned int getClassId(void) const override
        {
            return RimLightComponent::getStaticClassId();
        }

        virtual Ogre::String getClassName(void) const override
        {
            return RimLightComponent::getStaticClassName();
        }

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("RimLightComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "RimLightComponent";
        }

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Gives the item of this game object a rim light, a bright edge along the silhouette, so that it stands out against a background of similar colour. "
                   "Rim Color and Intensity set the colour and strength, Power the width (higher = thinner edge), Shadow Side how much more rim the side away from the sun gets. "
                   "Lua: pulse(color, intensity, duration) flashes the rim, e.g. when hit. Requires an item (mesh) and HlmsRim (media/Hlms/Rim).";
        }

        /**
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        virtual bool postInit(void) override;

        virtual void onRemoveComponent(void) override;

        virtual bool connect(void) override;

        virtual bool disconnect(void) override;

        virtual void update(Ogre::Real dt, bool notSimulating) override;

        virtual void actualizeValue(Variant* attribute) override;

        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObject, luabind::class_<GameObjectController>& gameObjectController);

        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @brief Switches the rim light on or off. Off gives the sub items their original datablocks back.
         */
        virtual void setActivated(bool activated) override;

        virtual bool isActivated(void) const override;

        /**
         * @brief Sets the rim colour (linear RGB, values above 1 are allowed for HDR).
         */
        void setRimColor(const Ogre::Vector3& rimColor);

        Ogre::Vector3 getRimColor(void) const;

        /**
         * @brief Sets the strength of the rim (0 - 10). 0 shows no rim.
         */
        void setIntensity(Ogre::Real intensity);

        Ogre::Real getIntensity(void) const;

        /**
         * @brief Sets the width of the rim as power (0.5 - 16). Higher values give a thinner edge.
         */
        void setPower(Ogre::Real power);

        Ogre::Real getPower(void) const;

        /**
         * @brief Sets how much more rim the side away from the sun gets (0 - 1). 0 = same rim everywhere, 1 = rim only on the side away from the sun.
         */
        void setShadowSide(Ogre::Real shadowSide);

        Ogre::Real getShadowSide(void) const;

        /**
         * @brief Flashes the rim: it jumps to the given colour and intensity and fades back to the normal rim within the duration (seconds). Only while the simulation runs.
         */
        void pulse(const Ogre::Vector3& color, Ogre::Real intensity, Ogre::Real duration);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrRimColor(void)
        {
            return "Rim Color";
        }
        static const Ogre::String AttrIntensity(void)
        {
            return "Intensity";
        }
        static const Ogre::String AttrPower(void)
        {
            return "Power";
        }
        static const Ogre::String AttrShadowSide(void)
        {
            return "Shadow Side";
        }

    private:
        /**
         * @brief Gives every sub item a rim copy of its datablock (render thread, waits).
         */
        void applyRim(void);

        /**
         * @brief Gives every sub item its original datablock back and destroys the rim copies (render thread, waits).
         */
        void removeRim(void);

        /**
         * @brief Sends the given rim values to the rim copies (render thread, does not wait).
         */
        void pushRimValues(const Ogre::Vector3& color, Ogre::Real intensity);

        void applyRimOnRenderThread(const Ogre::Vector3& color, Ogre::Real currentIntensity, Ogre::Real currentPower, Ogre::Real currentShadowSide);

        void removeRimOnRenderThread(void);

        HlmsRim* getHlmsRim(void) const;

    private:
        Ogre::String name;

        Variant* activated;
        Variant* rimColor;
        Variant* intensity;
        Variant* power;
        Variant* shadowSide;

        // Written only in render commands, that the logic thread waits for (applyRim, removeRim), so the logic thread may read them
        std::vector<Ogre::HlmsPbsDatablock*> originalDatablocks;
        std::vector<Ogre::String> rimDatablockNames;
        std::vector<Ogre::HlmsDatablock*> seenDatablocks;
        unsigned int rimCopyCounter;

        // Only used on the logic thread
        bool pulseActive;
        Ogre::Vector3 pulseColor;
        Ogre::Real pulseIntensity;
        Ogre::Real pulseDuration;
        Ogre::Real pulseTime;
        Ogre::Real checkTimer;
    };

} // namespace NOWA

#endif
