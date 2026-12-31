/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef HIT_FLASH_COMPONENT_H
#define HIT_FLASH_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "gameobject/GameObjectController.h"

namespace Ogre
{
    class HlmsDatablock;
    class HlmsPbsDatablock;
    class Item;
}

namespace NOWA
{
    /**
     * @class HitFlashComponent
     * @brief Lets any game object flash up for a moment (hit feedback): its Pbs datablocks are cloned for the flash, get an emissive colour that fades out,
     *        and are given back afterwards. Other objects with the same datablock stay as they are.
     *
     * Attach once to a game object that lives during the whole game (e.g. the player). Lua calls flash(target) on every hit.
     *
     * Lua example:
     * @code
     *   local hitFlash = player:getHitFlashComponent();
     *   hitFlash:flash(enemyGameObject);
     *   hitFlash:flashWithColour(enemyGameObject, Vector3(1, 1, 1), 0.5, 0.08);
     * @endcode
     */
    class EXPORTED HitFlashComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<HitFlashComponent> HitFlashCompPtr;

    public:
        HitFlashComponent();

        virtual ~HitFlashComponent();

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

        virtual unsigned int getClassId(void) const override
        {
            return HitFlashComponent::getStaticClassId();
        }

        virtual Ogre::String getClassName(void) const override
        {
            return HitFlashComponent::getStaticClassName();
        }

        virtual Ogre::String getParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("HitFlashComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "HitFlashComponent";
        }

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Attach once to a game object that lives during the whole game (e.g. the player). In Lua call flash(gameObject) when something is hit: "
                   "its Pbs datablocks get a short emissive flash (own clones, other objects with the same datablock stay as they are).";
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

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        static bool canStaticAddComponent(GameObject* gameObject);

        virtual void setActivated(bool activated) override;

        virtual bool isActivated(void) const override;

        void setFlashColour(const Ogre::Vector3& flashColour);
        Ogre::Vector3 getFlashColour(void) const;

        void setFlashIntensity(Ogre::Real flashIntensity);
        Ogre::Real getFlashIntensity(void) const;

        void setFlashDuration(Ogre::Real flashDuration);
        Ogre::Real getFlashDuration(void) const;

        /**
         * @brief Lets the game object flash with 'Flash Colour', 'Flash Intensity' and 'Flash Duration'. A new flash on a flashing object starts it again.
         *        Only while simulating, only for objects with an Item.
         */
        void flash(GameObject* targetGameObject);

        /**
         * @brief Like flash, with an own colour, intensity (emissive strength at the start) and duration in seconds.
         */
        void flashWithColour(GameObject* targetGameObject, const Ogre::Vector3& colour, Ogre::Real intensity, Ogre::Real duration);

        /**
         * @brief True while the game object flashes.
         */
        bool isFlashing(GameObject* targetGameObject) const;

    public:
        static Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static Ogre::String AttrFlashColour(void)
        {
            return "Flash Colour";
        }
        static Ogre::String AttrFlashIntensity(void)
        {
            return "Flash Intensity";
        }
        static Ogre::String AttrFlashDuration(void)
        {
            return "Flash Duration";
        }

    private:
        /**
         * @brief Datablocks of one sub item during a flash (render thread only).
         */
        struct FlashSubItem
        {
            size_t subIndex = 0;
            Ogre::HlmsDatablock* original = nullptr;
            // To check before the restore that the original still exists (its owner may have destroyed it during the flash)
            Ogre::String originalName;
            Ogre::HlmsPbsDatablock* clone = nullptr;
            Ogre::Vector3 baseEmissive = Ogre::Vector3::ZERO;
        };

        /**
         * @brief The cloned datablocks of a flashing object (render thread only).
         */
        struct FlashRender
        {
            Ogre::Item* item = nullptr;
            std::vector<FlashSubItem> subItems;
        };

        /**
         * @brief A running flash (logic thread only).
         */
        struct Flash
        {
            Ogre::Vector3 colour = Ogre::Vector3::UNIT_SCALE;
            Ogre::Real intensity = 1.0f;
            Ogre::Real duration = 0.1f;
            Ogre::Real timer = 0.0f;
        };

        typedef std::unordered_map<unsigned long, FlashRender> FlashRenderMap;

        // Gives the original datablocks back (restore = true, the item still exists) and destroys the clones
        void endFlash(unsigned long gameObjectId, bool restore);

        void endAllFlashes(bool wait);

    private:
        Ogre::String name;

        Variant* activated;
        Variant* flashColour;
        Variant* flashIntensity;
        Variant* flashDuration;

        // Logic thread only
        std::unordered_map<unsigned long, Flash> flashes;
        bool simulating;

        // Only touched inside render commands
        std::shared_ptr<FlashRenderMap> renderMap;
    };

} // namespace NOWA

#endif
