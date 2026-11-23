/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef SEE_THROUGH_COMPONENT_H
#define SEE_THROUGH_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "gameobject/GameObjectController.h"

namespace Ogre
{
    class Item;
    class HlmsDatablock;
}

namespace NOWA
{
    /**
     * @class SeeThroughComponent
     * @brief Makes the game object (nearly) transparent while a game object of the given categories (e.g. the player) is behind or inside it.
     *        Like 'See Through' of the ProceduralBlockComponent, but for any game object with an Item: rocks, trees, houses, pillars in front
     *        of the play plane, secret passages...
     *
     * The test is 2.5D: the target counts when its feet or its middle lie inside the world bounding box of the game object, seen along the
     * camera axis (X and Y only, plus 'Margin'). With 'Only In Front' a game object fully behind the target (background decoration) never fades.
     *
     * Every sub item gets its own clone of its Pbs datablock while transparent (the originals are usually shared by many game objects).
     * When the object is opaque again, the originals are set back and the clones destroyed. Unlit datablocks stay as they are.
     *
     * Lua example:
     * @code
     *   local seeThrough = rock:getSeeThroughComponent();
     *   seeThrough:setTransparency(0.7);
     *   seeThrough:setCategories("Player+Enemy");
     * @endcode
     */
    class EXPORTED SeeThroughComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<SeeThroughComponent> SeeThroughComponentPtr;

    public:
        SeeThroughComponent();

        virtual ~SeeThroughComponent();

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
            return SeeThroughComponent::getStaticClassId();
        }

        virtual Ogre::String getClassName(void) const override
        {
            return SeeThroughComponent::getStaticClassName();
        }

        virtual Ogre::String getParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("SeeThroughComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "SeeThroughComponent";
        }

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Makes this game object transparent while a game object of 'Categories' (e.g. the player) is behind or inside it, "
                   "seen along the camera axis (2.5D: X and Y of the bounding box). Requirements: an Item as movable object with Pbs datablocks.";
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

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @brief	How transparent the game object gets: 0.8 = 80 percent transparent, 1 = invisible.
         */
        void setTransparency(Ogre::Real transparency);

        Ogre::Real getTransparency(void) const;

        /**
         * @brief	Categories of the game objects, which make this one transparent, e.g. 'Player' or 'Player+Enemy'.
         */
        void setCategories(const Ogre::String& categories);

        Ogre::String getCategories(void) const;

        /**
         * @brief	Seconds for fading in and out. 0 = at once.
         */
        void setFadeTime(Ogre::Real fadeTime);

        Ogre::Real getFadeTime(void) const;

        /**
         * @brief	Extra metres around the bounding box (X and Y), so the object does not flicker at its edge. May be negative to shrink the box.
         */
        void setMargin(Ogre::Real margin);

        Ogre::Real getMargin(void) const;

        /**
         * @brief	If true, only a game object, whose bounding box reaches in front of the target (towards the camera, +Z), fades.
         */
        void setOnlyInFront(bool onlyInFront);

        bool getOnlyInFront(void) const;

        /**
         * @brief	Whether the game object is (partly) transparent right now.
         */
        bool isSeeThroughActive(void) const;

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrTransparency(void)
        {
            return "Transparency";
        }
        static const Ogre::String AttrCategories(void)
        {
            return "Categories";
        }
        static const Ogre::String AttrFadeTime(void)
        {
            return "Fade Time";
        }
        static const Ogre::String AttrMargin(void)
        {
            return "Margin";
        }
        static const Ogre::String AttrOnlyInFront(void)
        {
            return "Only In Front";
        }

    private:
        bool isTargetBehind(void) const;

        void readLocalBounds(void);

        void applyAmount(Ogre::Real amount);

        void restoreAtOnce(void);

        // RUNS ON RENDER THREAD!
        void applyInternal(Ogre::Real amount, Ogre::Real transparency);

        // RUNS ON RENDER THREAD! destroyClones false: only the original datablocks go back, the clones stay for the next fade
        // (destroying and cloning again on every entry cost a render frame).
        void restoreInternal(bool destroyClones);

        // RUNS ON RENDER THREAD! Destroys the clones of this component (names see applyInternal).
        void destroyClonesInternal(void);

    private:
        Ogre::String name;

        Variant* activated;
        Variant* transparency;
        Variant* categories;
        Variant* fadeTime;
        Variant* margin;
        Variant* onlyInFront;

        unsigned int categoryId;
        // 0 = opaque, 1 = fully faded to 'Transparency'
        Ogre::Real amount;

        // Local bounding box of the item, read on the render thread at connect
        Ogre::Vector3 localMinimum;
        Ogre::Vector3 localMaximum;
        bool boundsValid;

        // Render thread only: the item, whose sub items got the clones, its original datablocks and the clone names
        Ogre::Item* fadedItem;
        std::vector<Ogre::HlmsDatablock*> originalDatablocks;
        std::vector<Ogre::String> cloneNames;

        // Shader warm up at connect: the faded (transparent) datablock needs its own PBS shaders. Compiled only when the player
        // first walked in, that cost ~200 ms in one render frame (Level27 shack). Now the clones are rendered faded for a few
        // frames right after connect, with the bounding box enlarged so the item is not culled even off screen.
        // Logic thread: frames left. Render thread: the original local bounding box.
        int warmupFrames;
        Ogre::Aabb warmupOriginalAabb;
        bool warmupAabbChanged;
    };

} // namespace NOWA

#endif
