/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef BACKGROUND_BLUR_COMPONENT_H
#define BACKGROUND_BLUR_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/CompositorEffectComponents.h"

namespace NOWA
{
    /**
     * @class BackgroundBlurComponent
     * @brief Depth blur for the background: blurs everything behind the level (parallax background layers of the
     *        WorkspaceBackgroundComponent and the sky), the level itself (platforms, characters, items) stays sharp.
     *        Gives a 2.5D scene the look of a camera with a small depth of field, the playfield stands out from the background.
     *
     *        Background = pixels whose depth is the far plane (nothing of the level was drawn there). The blur only collects
     *        background pixels (premultiplied with the background share), so no character or platform bleeds into the blurred background
     *        and the edges of the level get no halo.
     *
     *        Runs as compositor node "BackgroundBlur" or, in a workspace with MSAA, "BackgroundBlurMsaa"
     *        (media/NOWA/Scripts/BackgroundBlurCompositorNode.compositor) with the materials of
     *        media/NOWA/Scripts/Postprocessing/BackgroundBlur.material and their own shaders. Blur at half resolution, 2 x separable 9 tap gaussian.
     *
     *        Requirements: Must be placed on the game object with the CameraComponent and the workspace.
     *
     * Lua example:
     * @code
     *   local backgroundBlur = GameCamera:getBackgroundBlurComponent()
     *   backgroundBlur:setStrength(0.5)
     * @endcode
     */
    class EXPORTED BackgroundBlurComponent : public CompositorEffectBaseComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<BackgroundBlurComponent> BackgroundBlurCompPtr;

    public:
        BackgroundBlurComponent();

        virtual ~BackgroundBlurComponent();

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
         * @brief Sets how strong the background is blurred (0 = sharp, 1 = fully blurred).
         */
        void setStrength(Ogre::Real strength);

        Ogre::Real getStrength(void) const;

        /**
         * @brief Sets the blur radius: distance between two blur taps in screen height units (0.004 = 0.4 % of the screen height).
         *        The visible blur is about 3 times this value.
         */
        void setBlurRadius(Ogre::Real blurRadius);

        Ogre::Real getBlurRadius(void) const;

        /**
         * @see CompositorEffectBaseComponent::enableEffect
         * @note Picks the node that fits the workspace (BackgroundBlur or BackgroundBlurMsaa: an MSAA workspace has a multisampled
         *       depth texture, which needs its own shaders), switches the other one off and enables / disables the chosen one.
         */
        virtual void enableEffect(const Ogre::String& effectName, bool enabled) override;

    public:
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("BackgroundBlurComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "BackgroundBlurComponent";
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
            return "Usage: Blurs everything behind the level (parallax background layers and sky), the level itself stays sharp. "
                   "Requirements: Must be placed on the game object with the CameraComponent and the workspace.";
        }

        /**
         * @see GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    public:
        static const Ogre::String AttrStrength(void)
        {
            return "Strength";
        }
        static const Ogre::String AttrBlurRadius(void)
        {
            return "Blur Radius";
        }

    private:
        /**
         * @brief Called whenever the workspace has been (re)created (EventDataHdrActivated is sent by every createWorkspace, e.g. when the game
         *        switches HDR on or off after the scene has been loaded). A new workspace adds all postprocess nodes switched off,
         *        so during the simulation the effect is switched on again.
         */
        void handleWorkspaceRecreated(NOWA::EventDataPtr eventData);

        /**
         * @brief Gets whether the workspace renders with MSAA (its depth texture is multisampled then).
         */
        bool isWorkspaceMsaa(void) const;

        /**
         * @brief Sends strength and blur radius to the materials (render thread, not waiting). Called by every setter.
         */
        void pushParameters(void);

    private:
        Ogre::String name;
        Ogre::Pass* blurPassH;
        Ogre::Pass* blurPassV;
        Ogre::Pass* compositePass;
        Ogre::Pass* compositePassMsaa;
        bool simulating;

        Variant* strength;
        Variant* blurRadius;
    };

}; // namespace end

#endif
