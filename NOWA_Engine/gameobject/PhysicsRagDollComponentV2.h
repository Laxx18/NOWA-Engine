#ifndef PHYSICS_RAGDOLL_COMPONENT_V2_H
#define PHYSICS_RAGDOLL_COMPONENT_V2_H

#include "JointComponents.h"
#include "PhysicsActiveComponent.h"
#include "utilities/rapidxml.hpp"

namespace NOWA
{
    typedef boost::shared_ptr<JointComponent> JointCompPtr;

    class EXPORTED PhysicsRagDollComponentV2 : public PhysicsActiveComponent
    {
    public:
        typedef boost::shared_ptr<PhysicsRagDollComponentV2> PhysicsRagDollComponentV2Ptr;

    public:
        enum RDState
        {
            INACTIVE = 0,
            ANIMATION,
            RAGDOLLING,
            PARTIAL_RAGDOLLING
        };

        PhysicsRagDollComponentV2();

        virtual ~PhysicsRagDollComponentV2();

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

        virtual Ogre::String getClassName(void) const override;

        virtual Ogre::String getParentClassName(void) const override;

        virtual Ogre::String getParentParentClassName(void) const override;

        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        /**
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void) override;

        virtual bool isMovable(void) const override
        {
            return true;
        }

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("PhysicsRagDollComponentV2");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "PhysicsRagDollComponentV2";
        }

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: This component is used to create physics rag doll for Ogre::Item (V2). The ragdoll details are specified in a XML file. "
                   "This component has also several states, so that it can also behave like an usual physics active component. "
                   "Even a partial rag doll can be created e.g. just using the right arm of the player as rag doll."
                   "Requirements: A game object with mesh and skeleton (Ogre::Item with SkeletonInstance).";
        }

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
         * @see		GameObjectComponent::showDebugData
         */
        virtual void showDebugData(void) override;

        /**
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        void inheritVelOmega(Ogre::Vector3 vel, Ogre::Vector3 omega);

        /**
         * @brief		Sets the rag doll state.
         * @param[in]	state	The state to set. Possible values are:
         *				'Inactive': No rag dolling, this component behaves like a physics active component with just one collision body.
         * 				'Ragdolling': Changes the state to rag doll mode, using the rag doll configuration file
         * 				'Animation': The collision bodies transform is set to the animated bones
         */
        void setState(const Ogre::String& state);

        /**
         * @brief		Gets the rag doll state.
         * @return		state	The state to get.
         */
        Ogre::String getState(void) const;

        /**
         * @brief		Gets whether the bodies are rag bones driven by the physics (state 'Ragdolling' or 'PartialRagdolling').
         * @note		No string, cheap enough for contact callbacks on the Newton threads.
         * @return		true while rag dolling.
         */
        bool isRagdolling(void) const
        {
            return PhysicsRagDollComponentV2::RAGDOLLING == this->rdState || PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING == this->rdState;
        }

        /**
         *  Just For now return NULL
         */
        virtual OgreNewt::Body* getBody(void) const override;

        /**
         * @brief		Sets the velocity for this game object.
         * @param[in]	velocity	The velocity to set
         */
        virtual void setVelocity(const Ogre::Vector3& velocity) override;

        /**
         * @brief		Gets the currently acting velocity.
         * @return		velocity	The velocity to get
         */
        virtual Ogre::Vector3 getVelocity(void) const override;

        /**
         * @brief		Sets the position for this game object.
         * @param[in]	position	The position to set
         */
        virtual void setPosition(Ogre::Real x, Ogre::Real y, Ogre::Real z);

        /**
         * @brief		Sets the position for this game object.
         * @param[in]	position	The position to set
         */
        virtual void setPosition(const Ogre::Vector3& position) override;

        /**
         * @brief		Translates the game object.
         * @param[in]	relativePosition	The relative position for translation to set
         */
        virtual void translate(const Ogre::Vector3& relativePosition) override;

        /**
         * @brief		Gets the game object position.
         * @return		position	The position to get
         */
        virtual Ogre::Vector3 getPosition(void) const override;

        /**
         * @brief		Sets orientation for the game object.
         * @param[in]	orientation	The orientation to set
         */
        virtual void setOrientation(const Ogre::Quaternion& orientation) override;

        /**
         * @brief		Rotates the game object.
         * @param[in]	relativeRotation	The relative rotation to set
         */
        virtual void rotate(const Ogre::Quaternion& relativeRotation) override;

        /**
         * @brief		Gets the game object orientation.
         * @return		orientation	The orientation to get
         */
        virtual Ogre::Quaternion getOrientation(void) const override;

        void setBoneRotation(const Ogre::String& boneName, const Ogre::Vector3& axis, Ogre::Real degree);

        /**
         * @brief		Sets all bones to initial transform state.
         */
        void setInitialState(void);

        void setAnimationEnabled(bool animationEnabled);

        bool isAnimationEnabled(void) const;

        /**
         * @brief		Sets the bone configuration file.
         * @param[in]	boneConfigFile	The bone configuration file name for rag dolling to set
         * @note		The file must be placed in the same folder as the mesh and skeleton file.
         */
        void setBoneConfigFile(const Ogre::String& boneConfigFile);

        /**
         * @brief		Gets the bone configuration file name.
         * @return		boneConfigFile	The bone configuration file name to get
         */
        Ogre::String getBoneConfigFile(void) const;

        /***************************************Inner bone class*******************************************************/

        /**
         * @class Main bone class, represents a single bone (rigid body) in the ragdoll. Is linked to a bone in the model too.
         */
        class EXPORTED RagBone
        {
        public:
            friend class PhysicsRagDollComponentV2;

            enum BoneShape
            {
                BS_BOX,
                BS_ELLIPSOID,
                BS_CYLINDER,
                BS_CAPSULE,
                BS_CONE,
                BS_CONVEXHULL,
                BS_NULLHULL
            };

            RagBone(const Ogre::String& name, PhysicsRagDollComponentV2* physicsRagDollComponentV2, RagBone* parentRagBone, Ogre::Bone* bone, Ogre::Item* item, const Ogre::Vector3& pose, RagBone::BoneShape shape, Ogre::Vector3& size, Ogre::Real mass,
                bool partial, const Ogre::Vector3& collisionOffset, const Ogre::Vector3& offset, const Ogre::String& category = Ogre::String());

            ~RagBone();

            void update(Ogre::Real dt, bool notSimulating = false);

            void setOrientation(const Ogre::Quaternion& orientation);

            void rotate(const Ogre::Quaternion& rotation);

            void setInitialState(void);

            const Ogre::String& getName(void) const;

            OgreNewt::Body* getBody(void);

            Ogre::Bone* getBone(void) const;

            Ogre::SceneNode* getSceneNode(void) const;

            RagBone* getParentRagBone(void) const;

            Ogre::Vector3 getInitialBonePosition(void);

            Ogre::Quaternion getInitialBoneOrientation(void);

            Ogre::Vector3 getWorldPosition(void);

            Ogre::Quaternion getWorldOrientation(void);

            Ogre::Vector3 getPosition(void) const;

            Ogre::Quaternion getOrientation(void) const;

            Ogre::Vector3 getOffset(void) const;

            void attachToNode(void);

            void detachFromNode(void);

            void deleteRagBone(void);

            void resetBody(void);

            PhysicsRagDollComponentV2* getPhysicsRagDollComponent(void) const;

            const Ogre::Vector3 getRagPose(void);

            void applyPose(const Ogre::Vector3& pose);

            JointCompPtr createJointComponent(const Ogre::String& type);

            JointCompPtr getJointComponent(void) const;

            JointCompPtr getSecondJointComponent(void) const;

            Ogre::Vector3 getBodySize(void) const;

            void applyRequiredForceForVelocity(const Ogre::Vector3& velocity);

            void applyOmegaForce(const Ogre::Vector3& omegaForce);

            /**
             * @brief		Applies the omega force in move callback function in order to rotate the game object to the given orientation.
             * @param[in]	resultOrientation The result orientation to which the game object should be rotated via omega to.
             * @param[in]	axes The axes at which the rotation should occur
             * @param[in]	strength The strength at which the rotation should occur
             */
            void applyOmegaForceRotateTo(const Ogre::Quaternion& resultOrientation, const Ogre::Vector3& axes, Ogre::Real strength = 10.0f);

            /**
             * @brief		Applies the omega force in move callback function in order to rotate the game object to the given result direction.
             * @param[in]	resultDirectoin The result direction to which the game object should be rotated via omega to.
             * @param[in]	strength The strength at which the rotation should occur
             */
            virtual void applyOmegaForceRotateToDirection(const Ogre::Vector3& resultDirection, Ogre::Real strength = 10.0f);

            unsigned long getJointId(void);

        private:
            void moveCallback(OgreNewt::Body* body, Ogre::Real timeStep, int threadIndex);

            struct Command
            {
                Ogre::Vector3 vectorValue;
                std::atomic<bool> pending;
                std::atomic<bool> inProgress;
            };

        private:
            PhysicsRagDollComponentV2* physicsRagDollComponentV2;
            Ogre::String name;
            RagBone* parentRagBone;
            Ogre::SceneNode* sceneNode;
            OgreNewt::Body* body;
            Ogre::Bone* bone;
            OgreNewt::UpVector* upVector;
            Ogre::Vector3 offset;

            Ogre::Real limit1;
            Ogre::Real limit2;

            JointCompPtr jointCompPtr;
            JointCompPtr jointCompPtr2;

            Ogre::Vector3 pose;

            Ogre::Quaternion initialBoneOrientation;
            Ogre::Vector3 initialBonePosition;
            Ogre::Vector3 bodySize;
            bool partial;

            Command requiredVelocityForForceCommand;
            Command omegaForceCommand;
        };

    public:
        struct RagData
        {
            Ogre::String ragBoneName;
            RagBone* ragBone;
        };

        const std::vector<RagData>& getRagDataList(void);

        RagBone* getRagBone(const Ogre::String& name);

    protected:
        enum JointType
        {
            JT_BASE,
            JT_BALLSOCKET,
            JT_HINGE,
            JT_DOUBLE_HINGE,
            JT_HINGE_ACTUATOR,
            JT_DOUBLE_HINGE_ACTUATOR,
            JT_KINEMATIC
        };

        bool createRagDoll(const Ogre::String& boneName);

        // recursive function for creating bones.
        bool createRagDollFromXML(rapidxml::xml_node<>* rootXmlElement, const Ogre::String& boneName);

        // add a joint between 2 bones.
        void joinBones(PhysicsRagDollComponentV2::JointType type, RagBone* childRagBone, RagBone* parentRagBone, const Ogre::Vector3& pin, const Ogre::Degree& minTwistAngle, const Ogre::Degree& maxTwistAngle, const Ogre::Degree& maxConeAngle,
            const Ogre::Degree& minTwistAngle2, const Ogre::Degree& maxTwistAngle2, Ogre::Real friction, bool useSpring, const Ogre::Vector3& offset);

        void internalApplyState(void);

        void createInactiveRagdoll();

        // Self collision group of the walking body and the kinematic hulls in ANIMATION state, see internalApplyState
        unsigned int getAnimationCollisionGroup(void) const;

        void gameObjectAnimationChangedDelegate(EventDataPtr eventData);

        void deleteJointDelegate(EventDataPtr eventData);

        /// Helper: extracts skeleton-local position and orientation from a V2 Bone
        static void extractBoneDerivedTransform(Ogre::Bone* bone, Ogre::Vector3& outPos, Ogre::Quaternion& outOrient);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrBonesConfigFile(void)
        {
            return "Config. File";
        }
        static const Ogre::String AttrState(void)
        {
            return "State";
        }

    private:
        void applyModelStateToRagdoll(void);

        void applyRagdollStateToModel(void);

        void startRagdolling(void);

        void endRagdolling(void);

        void internalShowDebugData(bool activate);

    protected:
        Variant* activated;
        Variant* boneConfigFile;
        Variant* state;

        RDState rdState;
        RDState rdOldState;

        std::vector<RagData> ragDataList;

        JointCompPtr rootJointCompPtr;

        // Skeleton instance (V2 API).
        Ogre::SkeletonInstance* skeletonInstance;

        bool animationEnabled;

        Ogre::Vector3 ragdollPositionOffset;
        Ogre::Quaternion ragdollOrientationOffset;
        bool isSimulating;
        Ogre::String partialRagdollBoneName;
        Ogre::String oldPartialRagdollBoneName;
        short oldAnimationId;

        std::map<Ogre::Bone*, std::pair<Ogre::Bone*, Ogre::Vector3>> boneCorrectionMap;
    };

}; // namespace end

#endif
