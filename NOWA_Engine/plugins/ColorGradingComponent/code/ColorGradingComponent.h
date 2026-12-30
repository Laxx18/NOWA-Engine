/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef COLOR_GRADING_COMPONENT_H
#define COLOR_GRADING_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/CompositorEffectComponents.h"

namespace NOWA
{
    /**
     * @class ColorGradingComponent
     * @brief Colour grading post process effect: gives a scene its own look (warm desert, lush jungle, cold ice ...).
     *        Runs as compositor node "ColorGrading" (media/NOWA/Scripts/ColorGradingCompositorNode.compositor) with the material
     *        Postprocess/ColorGrading (media/NOWA/Scripts/Postprocessing/ColorGrading.material) and its own shaders.
     *
     *        Order in the shader: exposure, white balance (temperature, tint), contrast around mid grey, saturation,
     *        split toning (shadow tint, highlight tint), look up table (LUT), vignette.
     *
     *        The effect runs before the HDR tone mapping, so the colours may be brighter than 1. The LUT is therefore sampled with the
     *        compressed colour c / (1 + c) and the result is expanded again, a neutral LUT changes nothing.
     *        LUT format: a strip of size * size x size pixels (e.g. 1024 x 32), blue picks the tile from left to right,
     *        red goes to the right inside a tile, green goes down. 8 or 16 bit PNG, loaded linear (no sRGB), without mipmaps.
     *        One LUT per area (ColorGradingLut_*.png in media/NOWA/Scripts/Postprocessing), so all scenes of an area change together.
     *
     *        Requirements: Must be placed on the game object with the CameraComponent and the workspace.
     *
     * Lua example:
     * @code
     *   local grading = GameCamera:getColorGradingComponent()
     *   grading:setLutTexture("ColorGradingLut_Boss.png")
     *   grading:setExposure(-0.5)
     * @endcode
     */
    class EXPORTED ColorGradingComponent : public CompositorEffectBaseComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<ColorGradingComponent> ColorGradingCompPtr;

    public:
        ColorGradingComponent();

        virtual ~ColorGradingComponent();

        /**
         * @see Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see Ogre::Plugin::initialise
         * @note Does nothing, it is called far too early, nothing of NOWA-Engine exists yet.
         */
        virtual void initialise() override {};

        /**
         * @see Ogre::Plugin::shutdown
         * @note Does nothing, it is called far too late, nothing of NOWA-Engine exists anymore.
         */
        virtual void shutdown() override {};

        /**
         * @see Ogre::Plugin::uninstall
         * @note Does nothing, it is called far too late, nothing of NOWA-Engine exists anymore.
         */
        virtual void uninstall() override {};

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
         * @see GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see CompositorEffectBaseComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void) override;

        /**
         * @brief Sets the look up table texture (file name, e.g. "ColorGradingLut_Desert.png"). Empty or a missing / wrong sized file switches the LUT off.
         */
        void setLutTexture(const Ogre::String& lutTexture);

        Ogre::String getLutTexture(void) const;

        /**
         * @brief Sets how strong the LUT is applied (0 = not at all, 1 = fully).
         */
        void setLutStrength(Ogre::Real lutStrength);

        Ogre::Real getLutStrength(void) const;

        /**
         * @brief Sets the exposure in stops (EV). +1 doubles the brightness, -1 halves it.
         */
        void setExposure(Ogre::Real exposure);

        Ogre::Real getExposure(void) const;

        /**
         * @brief Sets the white balance temperature (-1 = cold blue, 0 = neutral, 1 = warm orange).
         */
        void setTemperature(Ogre::Real temperature);

        Ogre::Real getTemperature(void) const;

        /**
         * @brief Sets the white balance tint (-1 = green, 0 = neutral, 1 = magenta).
         */
        void setTint(Ogre::Real tint);

        Ogre::Real getTint(void) const;

        /**
         * @brief Sets the contrast around mid grey (1 = unchanged, higher = harder, lower = flatter).
         */
        void setContrast(Ogre::Real contrast);

        Ogre::Real getContrast(void) const;

        /**
         * @brief Sets the saturation (0 = black and white, 1 = unchanged, higher = more colourful).
         */
        void setSaturation(Ogre::Real saturation);

        Ogre::Real getSaturation(void) const;

        /**
         * @brief Sets the colour the dark parts are multiplied with (1 1 1 = unchanged).
         */
        void setShadowTint(const Ogre::Vector3& shadowTint);

        Ogre::Vector3 getShadowTint(void) const;

        /**
         * @brief Sets the colour the bright parts are multiplied with (1 1 1 = unchanged).
         */
        void setHighlightTint(const Ogre::Vector3& highlightTint);

        Ogre::Vector3 getHighlightTint(void) const;

        /**
         * @brief Sets how much the corners are darkened (0 = no vignette, 1 = black corners).
         */
        void setVignette(Ogre::Real vignette);

        Ogre::Real getVignette(void) const;

        /**
         * @brief Sets how far the vignette reaches into the image (0 = only the very corners, 1 = from the centre on).
         */
        void setVignetteSoftness(Ogre::Real vignetteSoftness);

        Ogre::Real getVignetteSoftness(void) const;

    public:
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("ColorGradingComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "ColorGradingComponent";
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
            return "Usage: Colour grading of the whole image: exposure, white balance, contrast, saturation, shadow and highlight tint, "
                   "a look up table (LUT strip, e.g. 1024 x 32) and a vignette. Give every area its own LUT, so all its scenes share the look. "
                   "Requirements: Must be placed on the game object with the CameraComponent and the workspace.";
        }

        /**
         * @see GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    public:
        static const Ogre::String AttrLutTexture(void)
        {
            return "Lut Texture";
        }
        static const Ogre::String AttrLutStrength(void)
        {
            return "Lut Strength";
        }
        static const Ogre::String AttrExposure(void)
        {
            return "Exposure";
        }
        static const Ogre::String AttrTemperature(void)
        {
            return "Temperature";
        }
        static const Ogre::String AttrTint(void)
        {
            return "Tint";
        }
        static const Ogre::String AttrContrast(void)
        {
            return "Contrast";
        }
        static const Ogre::String AttrSaturation(void)
        {
            return "Saturation";
        }
        static const Ogre::String AttrShadowTint(void)
        {
            return "Shadow Tint";
        }
        static const Ogre::String AttrHighlightTint(void)
        {
            return "Highlight Tint";
        }
        static const Ogre::String AttrVignette(void)
        {
            return "Vignette";
        }
        static const Ogre::String AttrVignetteSoftness(void)
        {
            return "Vignette Softness";
        }

    private:
        /**
         * @brief Called whenever the workspace has been (re)created (EventDataHdrActivated is sent by every createWorkspace, e.g. when the game
         *        switches HDR on or off after the scene has been loaded). A new workspace adds all postprocess nodes switched off,
         *        so during the simulation the effect is switched on again.
         */
        void handleWorkspaceRecreated(NOWA::EventDataPtr eventData);

        /**
         * @brief Sends all shader values to the material (render thread, not waiting). Called by every setter.
         */
        void pushParameters(void);

    private:
        Ogre::String name;
        Ogre::MaterialPtr material;
        Ogre::Pass* pass;
        bool lutValid;
        Ogre::Real lutSize;
        bool simulating;

        Variant* lutTexture;
        Variant* lutStrength;
        Variant* exposure;
        Variant* temperature;
        Variant* tint;
        Variant* contrast;
        Variant* saturation;
        Variant* shadowTint;
        Variant* highlightTint;
        Variant* vignette;
        Variant* vignetteSoftness;
    };

}; // namespace end

#endif
