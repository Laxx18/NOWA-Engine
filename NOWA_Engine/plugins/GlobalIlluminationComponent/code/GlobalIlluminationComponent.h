/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef GLOBAL_ILLUMINATION_COMPONENT_H
#define GLOBAL_ILLUMINATION_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

#include <unordered_set>

namespace Ogre
{
    class VctCascadedVoxelizer;
    class Item;
}

namespace NOWA
{
    /**
     * @class GlobalIlluminationComponent
     * @brief Real time global illumination (indirect light) with Ogre-Next's cascaded voxel cone tracing (VctCascadedVoxelizer).
     *        Light that hits a surface bounces to the surfaces nearby: a yellow wall tints the floor and the objects next to it (colour bleeding),
     *        corners and the space below objects get soft, coloured shadows, emissive surfaces light their surroundings.
     *
     *        The items of the game objects of 'Categories' are voxelized in cascades around the active camera: cascade 0 covers 'Area Half Size' meters
     *        in every direction with 'Resolution' voxels, every further cascade covers twice the area (the last ones with half the resolution).
     *        The cascades follow the camera, when it has moved 'Step Size' voxels, the moved part is voxelized again.
     *        Only materials of HlmsPbs receive the indirect light (not Terra, PlanetTerra, Ocean, Wind).
     *
     *        The lighting is only calculated again when a cascade moves. For a moving sun (day and night) set 'Relight Interval'.
     *        Game objects created after the start are not voxelized, call rebuild() (Lua) after spawning big static objects.
     *
     *        Requirements: Compute shaders (D3D11, Vulkan, Metal) and the VCT media of Ogre-Next (media/VCT, VCT/ImageVoxelizer, VCT/Visualizer
     *        as resource locations). Only one GlobalIlluminationComponent per scene. Runs only while the simulation runs.
     *        Expensive: meant for showcases on PC, not for the Steam Deck.
     */
    class EXPORTED GlobalIlluminationComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<GlobalIlluminationComponent> GlobalIlluminationComponentPtr;

    public:
        GlobalIlluminationComponent();

        virtual ~GlobalIlluminationComponent();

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
         * @see GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void) override;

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
         * @see GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        /**
         * @see GameObjectComponent::isActivated
         */
        virtual bool isActivated(void) const override;

        /**
         * @brief Sets the brightness of the indirect light (1 = physically based, 2 = twice as bright).
         */
        void setStrength(Ogre::Real strength);

        Ogre::Real getStrength(void) const;

        /**
         * @brief Sets how often the light bounces (0 - 6) for cascade 0, the other cascades get more bounces automatically, so they are evenly bright.
         */
        void setNumBounces(int numBounces);

        int getNumBounces(void) const;

        /**
         * @brief Sets whether anisotropic voxel mips are used: better quality and less light leaking through thin walls, but more memory and time.
         */
        void setAnisotropic(bool anisotropic);

        bool getAnisotropic(void) const;

        /**
         * @brief Sets the number of cascades (1 - 4). Changing it rebuilds the global illumination.
         */
        void setCascadeCount(int cascadeCount);

        int getCascadeCount(void) const;

        /**
         * @brief Sets the half size in meters of the area of cascade 0 around the camera. Every further cascade covers twice the area. Changing it rebuilds the global illumination.
         */
        void setAreaHalfSize(Ogre::Real areaHalfSize);

        Ogre::Real getAreaHalfSize(void) const;

        /**
         * @brief Sets the voxel resolution of the first two cascades (32 - 256, multiple of 8), the further ones use half of it. Changing it rebuilds the global illumination.
         */
        void setResolution(int resolution);

        int getResolution(void) const;

        /**
         * @brief Sets how many voxels the camera may move before the cascades follow (1 - 16). Small = smooth but often busy, big = rare but visible jumps.
         */
        void setStepSize(Ogre::Real stepSize);

        Ogre::Real getStepSize(void) const;

        /**
         * @brief Sets the thin wall counter (0.5 - 4): higher values let less light leak through thin walls, but make the light more blotchy.
         */
        void setThinWallCounter(Ogre::Real thinWallCounter);

        Ogre::Real getThinWallCounter(void) const;

        /**
         * @brief Sets the categories of the game objects, whose items are voxelized (e.g. "All" or "Default-Building"). Changing it rebuilds the global illumination.
         */
        void setCategories(const Ogre::String& categories);

        Ogre::String getCategories(void) const;

        /**
         * @brief Sets after how many seconds the lighting is calculated again, even if the camera does not move (0 = only when a cascade moves).
         *        Needed for a moving sun (day and night) or lights that are switched on and off.
         */
        void setRelightInterval(Ogre::Real relightInterval);

        Ogre::Real getRelightInterval(void) const;

        /**
         * @brief Shows the lit voxels of cascade 0 instead of the scene (debug).
         */
        void setShowVoxels(bool showVoxels);

        bool getShowVoxels(void) const;

        /**
         * @brief Collects the items of 'Categories' again and voxelizes everything again, e.g. after spawning big static objects.
         */
        void rebuild(void);

        /**
         * @brief Calculates the lighting of all cascades again (no new voxelization), e.g. after the sun has moved or a light was switched.
         */
        void relight(void);

    public:
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("GlobalIlluminationComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "GlobalIlluminationComponent";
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
            return "Usage: Real time global illumination (voxel cone tracing): light bounces from surface to surface, coloured walls tint their surroundings, "
                   "corners get soft coloured shadows, emissive surfaces light the room. Cascades follow the active camera. Only HlmsPbs materials receive it. "
                   "Requirements: Compute shaders and the Ogre-Next VCT media (media/VCT). Only one per scene. Expensive, meant for showcases on PC, not for the Steam Deck. "
                   "Lua: rebuild() after spawning big static objects, relight() after moving the sun.";
        }

        /**
         * @see GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrStrength(void)
        {
            return "Strength";
        }
        static const Ogre::String AttrNumBounces(void)
        {
            return "Num Bounces";
        }
        static const Ogre::String AttrAnisotropic(void)
        {
            return "Anisotropic";
        }
        static const Ogre::String AttrCascadeCount(void)
        {
            return "Cascade Count";
        }
        static const Ogre::String AttrAreaHalfSize(void)
        {
            return "Area Half Size";
        }
        static const Ogre::String AttrResolution(void)
        {
            return "Resolution";
        }
        static const Ogre::String AttrStepSize(void)
        {
            return "Step Size";
        }
        static const Ogre::String AttrThinWallCounter(void)
        {
            return "Thin Wall Counter";
        }
        static const Ogre::String AttrCategories(void)
        {
            return "Categories";
        }
        static const Ogre::String AttrRelightInterval(void)
        {
            return "Relight Interval";
        }
        static const Ogre::String AttrShowVoxels(void)
        {
            return "Show Voxels";
        }

    private:
        /**
         * @brief Creates the cascades, voxelizes the items of 'Categories' and hands the lighting to HlmsPbs.
         */
        void createGlobalIllumination(void);

        /**
         * @brief Takes the lighting away from HlmsPbs and destroys the cascades.
         */
        void destroyGlobalIllumination(void);

        /**
         * @brief Collects the items of the game objects of 'Categories' (logic thread).
         */
        std::vector<Ogre::Item*> collectItems(void) const;

        /**
         * @brief Adds the items to all cascades and remembers them (render thread). Meshes without cache hash get one, so the voxelized mesh cache
         *        neither warns nor voxelizes the same mesh twice.
         */
        void addItemsInternal(const std::vector<Ogre::Item*>& items);

        /**
         * @brief Calculates the lighting of all cascades again, with the same bounce count per cascade as VctCascadedVoxelizer::update (render thread).
         */
        void relightInternal(void);

        /**
         * @brief Pushes strength and voxel visualisation to the cascades (render thread).
         */
        void applyLookInternal(void);

        /**
         * @brief Removes the item of a deleted game object from the cascades, before Ogre destroys it.
         */
        void handleDeleteGameObject(NOWA::EventDataPtr eventData);

        Ogre::String getUpdateClosureId(void) const;

    private:
        Ogre::String name;

        // Render thread only
        Ogre::VctCascadedVoxelizer* cascadedVoxelizer;
        std::unordered_set<Ogre::Item*> voxelizedItems;

        // Logic thread only
        Ogre::Real relightTimer;
        bool deleteListenerAdded;

        Variant* activated;
        Variant* strength;
        Variant* numBounces;
        Variant* anisotropic;
        Variant* cascadeCount;
        Variant* areaHalfSize;
        Variant* resolution;
        Variant* stepSize;
        Variant* thinWallCounter;
        Variant* categories;
        Variant* relightInterval;
        Variant* showVoxels;
    };

}; // namespace end

#endif
