/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef CONTACT_SHADOW_COMPONENT_H
#define CONTACT_SHADOW_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "gameobject/GameObjectController.h"

namespace Ogre
{
    class HlmsUnlitDatablock;
}

namespace NOWA
{
    class PhysicsActiveComponent;

    /**
     * @class ContactShadowComponent
     * @brief Soft dark spot on the ground under a character (blob shadow), so that it stands on the ground and does not seem to float.
     *        The real shadow of the sun often falls behind the character in 2.5D or is cut by the shadow distance, the spot is always right below it.
     *
     *        Every frame one ray goes down from the physics body (along the gravity, the own body and the 'Ground Categories' that are excluded
     *        are ignored). The spot lies on the hit surface, turned to its normal. When the character jumps, the spot gets smaller and fainter,
     *        above 'Max Height' it is gone. Its size comes from the bounding box of the game object times 'Size Factor'.
     *
     *        The spot is an own unlit, alpha blended plane (texture ContactShadow.png in media/NOWA/Scripts/Postprocessing), it casts no shadow
     *        and is not selectable. It exists only while the simulation runs.
     *
     *        Requirements: A PhysicsActiveComponent or a derived component (e.g. PhysicsRagDollComponentV2, PhysicsPlayerControllerComponent).
     *
     * Lua example:
     * @code
     *   local contactShadow = Lax:getContactShadowComponent()
     *   contactShadow:setDarkness(0.3)
     * @endcode
     */
    class EXPORTED ContactShadowComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<ContactShadowComponent> ContactShadowComponentPtr;

    public:
        ContactShadowComponent();

        virtual ~ContactShadowComponent();

        /**
         * @see		Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see		Ogre::Plugin::initialise
         * @note	Does nothing, it is called far too early, nothing of NOWA-Engine exists yet.
         */
        virtual void initialise() override;

        /**
         * @see		Ogre::Plugin::shutdown
         * @note	Does nothing, it is called far too late, nothing of NOWA-Engine exists anymore.
         */
        virtual void shutdown() override;

        /**
         * @see		Ogre::Plugin::uninstall
         * @note	Does nothing, it is called far too late, nothing of NOWA-Engine exists anymore.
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

        virtual unsigned int getClassId(void) const override
        {
            return ContactShadowComponent::getStaticClassId();
        }

        virtual Ogre::String getClassName(void) const override
        {
            return ContactShadowComponent::getStaticClassName();
        }

        virtual Ogre::String getParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("ContactShadowComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "ContactShadowComponent";
        }

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Soft dark spot on the ground under a character, so that it does not seem to float. Gets smaller and fainter when the character jumps. "
                   "Requirements: A PhysicsActiveComponent or a derived component (e.g. PhysicsRagDollComponentV2).";
        }

        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        virtual bool postInit(void) override;

        virtual void onRemoveComponent(void) override;

        virtual bool connect(void) override;

        virtual bool disconnect(void) override;

        virtual void update(Ogre::Real dt, bool notSimulating) override;

        virtual void actualizeValue(Variant* attribute) override;

        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        /**
         * @see		GameObjectComponent::isActivated
         */
        virtual bool isActivated(void) const override;

        /**
         * @brief Sets the size of the spot relative to the bounding box of the game object (1 = as wide and deep as the bounding box).
         */
        void setSizeFactor(Ogre::Real sizeFactor);

        Ogre::Real getSizeFactor(void) const;

        /**
         * @brief Sets how dark the spot is in its middle while the character stands on the ground (0 = invisible, 1 = black).
         */
        void setDarkness(Ogre::Real darkness);

        Ogre::Real getDarkness(void) const;

        /**
         * @brief Sets the height in metres above the ground at which the spot is gone (it fades and shrinks up to this height).
         */
        void setMaxHeight(Ogre::Real maxHeight);

        Ogre::Real getMaxHeight(void) const;

        /**
         * @brief Sets the categories the ray hits as ground, e.g. "All-Player-Enemy-Weapon-Item-Projectile". Used from the next start of the simulation on.
         */
        void setGroundCategories(const Ogre::String& groundCategories);

        Ogre::String getGroundCategories(void) const;

        /**
         * @brief Sets how deep the spot is along the world z axis (towards the camera) in metres. 0 = from the bounding box.
         * @note  The 2.5D camera looks almost flat over the ground, so a spot is seen very foreshortened. A deep spot (e.g. 3 m on a 4 m deep platform)
         *        still shows as a soft dark patch around the feet. Keep it smaller than the depth of the platforms, else it hangs over their front edge.
         */
        void setShadowDepth(Ogre::Real shadowDepth);

        Ogre::Real getShadowDepth(void) const;

        /**
         * @brief Gets the height of the character above the ground, as measured in the last frame (0 = stands on the ground, -1 = no ground found).
         */
        Ogre::Real getHeightAboveGround(void) const;

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        static bool canStaticAddComponent(GameObject* gameObject);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrSizeFactor(void)
        {
            return "Size Factor";
        }
        static const Ogre::String AttrDarkness(void)
        {
            return "Darkness";
        }
        static const Ogre::String AttrMaxHeight(void)
        {
            return "Max Height";
        }
        static const Ogre::String AttrGroundCategories(void)
        {
            return "Ground Categories";
        }
        static const Ogre::String AttrShadowDepth(void)
        {
            return "Shadow Depth";
        }

    private:
        void createShadow(void);

        void destroyShadow(void);

        void setShadowVisible(bool visible);

        void setShadowAlpha(Ogre::Real alpha);

        void updateShadowSize(void);

    private:
        Ogre::String name;

        Variant* activated;
        Variant* sizeFactor;
        Variant* darkness;
        Variant* maxHeight;
        Variant* groundCategories;
        Variant* shadowDepth;

        PhysicsActiveComponent* physicsActiveComponent;
        Ogre::SceneNode* shadowNode;
        Ogre::Item* shadowItem;
        Ogre::HlmsUnlitDatablock* shadowDatablock;
        unsigned int groundCategoryId;
        // Logic thread only
        Ogre::Vector2 shadowSize;
        Ogre::Real restDistance;
        Ogre::Real heightAboveGround;
        Ogre::Real currentAlpha;
        bool shadowVisible;
        bool firstPlacement;
        bool shownLogged;
    };

} // namespace NOWA

#endif
