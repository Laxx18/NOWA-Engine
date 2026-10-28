/*
Copyright (c) 2025 Lukas Kalinowski

GPL v3
*/

#ifndef SPRINGPLATFORMCOMPONENT_H
#define SPRINGPLATFORMCOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

#include <unordered_map>
#include <unordered_set>

namespace OgreNewt
{
    class Body;
}

namespace NOWA
{
    class PhysicsActiveComponent;
    class PhysicsActiveKinematicComponent;

    /**
     * @brief   A spring platform without a joint. Sits on the upper lid of a spring (PhysicsActiveKinematicComponent), the lower lid is the base
     *          (an ordinary PhysicsActiveComponent, it can be pushed, thrown and fall down like a crate).
     *
     *          Before, the two lids were connected by a JointPassiveSliderComponent with spring. Under large forces (landing on it, the spring
     *          thrown down) the limit of the joint gave the lower lid a hard push, Newton 4 solves joint and ground contact only iteratively and has
     *          no continuous collision, so the lower lid was pushed through the ground and the lids through other objects.
     *
     *          Now the spring is simulated here: the upper lid is kinematic, it is placed every frame above the base, pressed down by what stands
     *          on it (its weight and the speed it landed with), and pushed up again by the spring. A kinematic body cannot be pushed through
     *          anything, and the base never feels a force of the spring: nothing can tunnel any more.
     *
     *          The throw itself stays with the PhysicsMaterialComponent Contact Behavior 'Spring' (category 1 the upper lid, category 2 e.g. Player),
     *          it reads the velocity of the upper lid exactly as before. The upper lid must not touch the base, the Max Compression is
     *          limited to the gap between both automatically.
     */
    class EXPORTED SpringPlatformComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<SpringPlatformComponent> SpringPlatformComponentPtr;

    public:
        SpringPlatformComponent();

        virtual ~SpringPlatformComponent();

        /**
         * @see		Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see		Ogre::Plugin::initialise
         * @note		Do nothing here, because its called far to early and nothing is there of NOWA-Engine yet!
         */
        virtual void initialise() override {};

        /**
         * @see		Ogre::Plugin::shutdown
         * @note		Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
         */
        virtual void shutdown() override {};

        /**
         * @see		Ogre::Plugin::uninstall
         * @note		Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
         */
        virtual void uninstall() override {};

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
         * @see		GameObjectComponent::onOtherComponentRemoved
         */
        virtual void onOtherComponentRemoved(unsigned int index) override;

        /**
         * @see		GameObjectComponent::onOtherComponentAdded
         */
        virtual void onOtherComponentAdded(unsigned int index) override;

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

        /**
         * @brief Sets the id of the base game object (the lower lid with an ordinary PhysicsActiveComponent), the upper lid stays above it.
         */
        void setBaseId(unsigned long baseId);

        unsigned long getBaseId(void) const;

        /**
         * @brief Sets the strength of the spring in N/m. The higher, the less it gives way under the weight standing on it.
         */
        void setSpringStrength(Ogre::Real springStrength);

        Ogre::Real getSpringStrength(void) const;

        /**
         * @brief Sets the damping of the spring in Ns/m. The higher, the sooner the spring comes to rest.
         */
        void setSpringDamping(Ogre::Real springDamping);

        Ogre::Real getSpringDamping(void) const;

        /**
         * @brief Sets how far in meters the upper lid can be pressed down. Limited to the gap between the lids at connect.
         */
        void setMaxCompression(Ogre::Real maxCompression);

        Ogre::Real getMaxCompression(void) const;

        /**
         * @brief Sets the categories, which press the spring down when standing on it, e.g. "Player+Enemy+Object".
         */
        void setRiderCategories(const Ogre::String& riderCategories);

        Ogre::String getRiderCategories(void) const;

        /**
         * @brief Sets the upward speed in m/s of a throw from the smallest press (Min Depth).
         */
        void setMinLaunchSpeed(Ogre::Real minLaunchSpeed);

        Ogre::Real getMinLaunchSpeed(void) const;

        /**
         * @brief Sets how much faster in m/s the throw gets per meter the spring was pressed down.
         */
        void setLaunchSpeedPerMeter(Ogre::Real launchSpeedPerMeter);

        Ogre::Real getLaunchSpeedPerMeter(void) const;

        /**
         * @brief Sets the highest upward speed in m/s of a throw.
         */
        void setMaxLaunchSpeed(Ogre::Real maxLaunchSpeed);

        Ogre::Real getMaxLaunchSpeed(void) const;

        /**
         * @brief Sets how far in meters the spring must be pressed down at least, so that it throws.
         */
        void setMinDepth(Ogre::Real minDepth);

        Ogre::Real getMinDepth(void) const;

        /**
         * @brief Gets how far in meters the upper lid is pressed down at the moment.
         */
        Ogre::Real getCompression(void) const;

    public:
        /**
         * @see		GameObjectComponent::getStaticClassId
         */
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("SpringPlatformComponent");
        }

        /**
         * @see		GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "SpringPlatformComponent";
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
            return "Usage: A spring platform without a joint, nothing can be pushed through the ground any more. Put it on the upper lid (needs a PhysicsActiveKinematicComponent) "
                   "and set Base Id to the lower lid (an ordinary PhysicsActiveComponent, which can be pushed). The upper lid is kept above the base and pressed down by what stands on it. "
                   "When the spring turns back up after being pressed, it throws what stands on it upwards (Min Launch Speed + depth * Launch Speed Per Meter) and plays "
                   "the SimpleSoundComponent of the upper lid, if there is one.";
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
        static const Ogre::String AttrBaseId(void)
        {
            return "Base Id";
        }
        static const Ogre::String AttrSpringStrength(void)
        {
            return "Spring Strength";
        }
        static const Ogre::String AttrSpringDamping(void)
        {
            return "Spring Damping";
        }
        static const Ogre::String AttrMaxCompression(void)
        {
            return "Max Compression";
        }
        static const Ogre::String AttrRiderCategories(void)
        {
            return "Rider Categories";
        }
        static const Ogre::String AttrMinLaunchSpeed(void)
        {
            return "Min Launch Speed";
        }
        static const Ogre::String AttrLaunchSpeedPerMeter(void)
        {
            return "Launch Speed Per Meter";
        }
        static const Ogre::String AttrMaxLaunchSpeed(void)
        {
            return "Max Launch Speed";
        }
        static const Ogre::String AttrMinDepth(void)
        {
            return "Min Depth";
        }

    private:
        // The base, looked up by id every frame: it may be deleted at any time.
        PhysicsActiveComponent* getBasePhysics(void) const;

        // Places the upper lid at the current compression above the base.
        void placeLid(PhysicsActiveComponent* basePhysics);

        void forwardSidePushes(PhysicsActiveComponent* basePhysics, const Ogre::Vector3& up, Ogre::Real dt);

        // Plays the SimpleSoundComponent of the upper lid from the start.
        void playLaunchSound(void);

    private:
        // One body standing on the upper lid in this frame
        struct Rider
        {
            OgreNewt::Body* body = nullptr;
            PhysicsActiveComponent* physics = nullptr;
            Ogre::Real mass = 0.0f;
            Ogre::Real gravity = 0.0f;
            bool landed = false;
        };

    private:
        Ogre::String name;
        PhysicsActiveKinematicComponent* lidPhysics;

        // Position and orientation of the upper lid in the space of the base, taken at connect
        Ogre::Vector3 restOffset;
        Ogre::Quaternion restOrientation;
        // Max Compression, limited to the gap between the lids
        Ogre::Real usableCompression;
        // How far the upper lid is pressed down (positive = down) and how fast it moves down
        Ogre::Real compression;
        Ogre::Real compressionVelocity;
        bool hasRest;
        // The lid went down faster than MIN_COMPRESS_SPEED since the last throw, the deepest compression of that press, and no throw before this time
        bool pressing;
        Ogre::Real pressDepth;
        Ogre::Real launchCooldown;

        // Bodies standing on the lid in the last frame, and the vertical speed of every body above it in the last frame. A body that lands is
        // stopped by the kinematic lid in the same physics step, its speed BEFORE the impact is only known from the frame before.
        std::unordered_set<const OgreNewt::Body*> previousRiders;
        std::unordered_map<const OgreNewt::Body*, Ogre::Real> previousVerticalSpeeds;

        Variant* activated;
        Variant* baseId;
        Variant* springStrength;
        Variant* springDamping;
        Variant* maxCompression;
        Variant* riderCategories;
        Variant* minLaunchSpeed;
        Variant* launchSpeedPerMeter;
        Variant* maxLaunchSpeed;
        Variant* minDepth;
    };

}; // namespace end

#endif
