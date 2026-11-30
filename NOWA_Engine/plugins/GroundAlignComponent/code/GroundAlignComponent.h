/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef GROUND_ALIGN_COMPONENT_H
#define GROUND_ALIGN_COMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "gameobject/GameObjectController.h"
#include <atomic>
#include <memory>

namespace NOWA
{
    class PhysicsActiveComponent;

    /**
     * @class GroundAlignComponent
     * @brief Keeps a rolling physics body (mine cart, later a train wagon) from tipping over: on the ground its turn around 'Tilt Axis' follows the
     *        slope under it, in the air it may turn only between 'Min Angle' and 'Max Angle'. For 2.5D: the body turns around the camera axis (Z).
     *
     * The ground is measured on the logic thread with two rays down (front and back, 'Ray Half Distance' along the travel direction). The body is
     * steered on the physics thread, in every substep of its force and torque callback (a force observer): only the angular velocity around the
     * tilt axis is set, the physics keeps everything else (rolling, falling, pushing). Never setOrientation.
     *
     * The angles count from the orientation the body was placed with (connect). A cart that stands level in the editor has the angle 0.
     *
     * Requirements: a PhysicsActiveComponent (or a derived one, e.g. PhysicsActiveMeshCompoundComponent). Best together with its
     * 'ConstraintDirection' = the tilt axis (0 0 1), so the body can turn around this axis only.
     * Attention: the body gets no velocity latch anymore (applyRequiredForceForVelocity), as long as this component is connected (a body with a
     * force observer counts as held by a picker). A rolling cart is moved by the physics alone anyway.
     *
     * Lua example:
     * @code
     *   local groundAlign = cart:getGroundAlignComponent();
     *   if (groundAlign:isOnGround()) then
     *       log("Slope: " .. groundAlign:getGroundAngle());
     *   end
     * @endcode
     */
    class EXPORTED GroundAlignComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<GroundAlignComponent> GroundAlignComponentPtr;

        /**
         * @brief	Values shared between the logic thread (component) and the physics thread (force observer). The observer is owned by the
         *			physics component and may outlive this component for a moment, so the state is shared, never this pointer.
         */
        struct SharedState
        {
            std::atomic<bool> active{false};
            std::atomic<bool> grounded{false};
            // Radians, wanted angle around the axis while grounded (slope + placement offset)
            std::atomic<float> targetAngle{0.0f};
            std::atomic<float> minAngle{-0.7f};
            std::atomic<float> maxAngle{0.7f};
            std::atomic<float> stiffness{20.0f};
            std::atomic<float> maxOmega{8.0f};
            // Written by the physics thread, for Lua
            std::atomic<float> currentAngle{0.0f};
            // Set once before the observer is attached, read only afterwards
            Ogre::Vector3 axis{Ogre::Vector3::UNIT_Z};
            Ogre::Vector3 reference{Ogre::Vector3::UNIT_X};
            Ogre::Vector3 longLocal{Ogre::Vector3::UNIT_X};
        };

    public:
        GroundAlignComponent();

        virtual ~GroundAlignComponent();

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
            return GroundAlignComponent::getStaticClassId();
        }

        virtual Ogre::String getClassName(void) const override
        {
            return GroundAlignComponent::getStaticClassName();
        }

        virtual Ogre::String getParentClassName(void) const override
        {
            return "GameObjectComponent";
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("GroundAlignComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "GroundAlignComponent";
        }

        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Keeps a rolling physics body (mine cart, wagon) from tipping over. On the ground its turn around 'Tilt Axis' follows the slope "
                   "under it, in the air it turns only between 'Min Angle' and 'Max Angle'. Requirements: a PhysicsActiveComponent, best with "
                   "'ConstraintDirection' = 'Tilt Axis'.";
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
         * @brief	The world axis the body turns around (2.5D: 0 0 1, the camera axis). Used from the next connect on.
         */
        void setTiltAxis(const Ogre::Vector3& tiltAxis);

        Ogre::Vector3 getTiltAxis(void) const;

        /**
         * @brief	If true, the angle follows the slope under the body while it is on the ground. If false, only the limits work.
         */
        void setAlignToGround(bool alignToGround);

        bool getAlignToGround(void) const;

        /**
         * @brief	Smallest angle in degrees around the tilt axis, counted from the placed orientation (e.g. -40).
         */
        void setMinAngle(Ogre::Real minAngle);

        Ogre::Real getMinAngle(void) const;

        /**
         * @brief	Biggest angle in degrees around the tilt axis, counted from the placed orientation (e.g. 40).
         */
        void setMaxAngle(Ogre::Real maxAngle);

        Ogre::Real getMaxAngle(void) const;

        /**
         * @brief	Metres from the middle to the front and the back ray, along the travel direction (about the half wheel base).
         */
        void setRayHalfDistance(Ogre::Real rayHalfDistance);

        Ogre::Real getRayHalfDistance(void) const;

        /**
         * @brief	Metres above the body position, where the rays start.
         */
        void setRayHeight(Ogre::Real rayHeight);

        Ogre::Real getRayHeight(void) const;

        /**
         * @brief	Metres the body may be higher than at rest and still counts as on the ground. Higher: in the air, only the limits work.
         */
        void setAirGap(Ogre::Real airGap);

        Ogre::Real getAirGap(void) const;

        /**
         * @brief	Categories the rays hit as ground, e.g. 'All-Player-Enemy-Danger'. The own body is always ignored.
         */
        void setGroundCategories(const Ogre::String& groundCategories);

        Ogre::String getGroundCategories(void) const;

        /**
         * @brief	How hard the angle is driven to its target: angular velocity = angle error * stiffness (1/s).
         */
        void setStiffness(Ogre::Real stiffness);

        Ogre::Real getStiffness(void) const;

        /**
         * @brief	Highest angular velocity in rad/s, which this component sets.
         */
        void setMaxOmega(Ogre::Real maxOmega);

        Ogre::Real getMaxOmega(void) const;

        /**
         * @brief	Whether the body is on the ground right now (both rays hit and it is not higher than 'Air Gap' above its rest height).
         */
        bool isOnGround(void) const;

        /**
         * @brief	The slope under the body in degrees around the tilt axis (last measured), 0 if it is in the air.
         */
        Ogre::Real getGroundAngle(void) const;

        /**
         * @brief	The current angle of the body in degrees around the tilt axis, counted from the placed orientation.
         */
        Ogre::Real getTiltAngle(void) const;

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrTiltAxis(void)
        {
            return "Tilt Axis";
        }
        static const Ogre::String AttrAlignToGround(void)
        {
            return "Align To Ground";
        }
        static const Ogre::String AttrMinAngle(void)
        {
            return "Min Angle";
        }
        static const Ogre::String AttrMaxAngle(void)
        {
            return "Max Angle";
        }
        static const Ogre::String AttrRayHalfDistance(void)
        {
            return "Ray Half Distance";
        }
        static const Ogre::String AttrRayHeight(void)
        {
            return "Ray Height";
        }
        static const Ogre::String AttrAirGap(void)
        {
            return "Air Gap";
        }
        static const Ogre::String AttrGroundCategories(void)
        {
            return "Ground Categories";
        }
        static const Ogre::String AttrStiffness(void)
        {
            return "Stiffness";
        }
        static const Ogre::String AttrMaxOmega(void)
        {
            return "Max Omega";
        }

    private:
        void attachObserver(void);

        void detachObserver(void);

        void measureGround(void);

        void writeLimits(void);

    private:
        Ogre::String name;

        Variant* activated;
        Variant* tiltAxis;
        Variant* alignToGround;
        Variant* minAngle;
        Variant* maxAngle;
        Variant* rayHalfDistance;
        Variant* rayHeight;
        Variant* airGap;
        Variant* groundCategories;
        Variant* stiffness;
        Variant* maxOmega;

        PhysicsActiveComponent* physicsActiveComponent;
        std::shared_ptr<SharedState> sharedState;
        Ogre::String observerName;
        unsigned int groundCategoryId;
        // Logic thread: the height above the ground at rest and the angle between body and ground as placed, both measured once
        bool restMeasured;
        Ogre::Real restHeight;
        Ogre::Real angleOffset;
        Ogre::Real groundAngle;
    };

} // namespace NOWA

#endif
