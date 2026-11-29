#ifndef CAMERA_COMPONENT_H
#define CAMERA_COMPONENT_H

#include "GameObjectComponent.h"
#include "camera/BaseCamera.h"
#include "main/Events.h"

namespace NOWA
{
    class EXPORTED CameraComponent : public GameObjectComponent
    {
    public:
        friend class WorkspaceBaseComponent;

        typedef boost::shared_ptr<NOWA::CameraComponent> CameraCompPtr;

    public:
        CameraComponent();

        virtual ~CameraComponent();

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
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        /**
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void) override;

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("CameraComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "CameraComponent";
        }

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
        {
        }

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Creates a camera for camera switching or viewport tiling or vr etc.";
        }

        static std::optional<NOWA::GameObjectTypeDescriptor> getStaticTypeDescriptor();

        /**
         * @see		GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @brief	Sets this camera component as active one.
         * @param[in] activated Whether ativate this camera component or not
         */
        virtual void setActivated(bool activated) override;

        virtual bool isActivated(void) const override;

        void applySplitScreen(bool useSplitScreen, int eyeId);

        /**
         * @brief	Just sets internally the actived flag
         * @param[in] activated Whether the activate flag is set to true or false
         */
        void setActivatedFlag(bool activated);

        void setCameraPosition(const Ogre::Vector3& position);

        Ogre::Vector3 getCameraPosition(void) const;

        void setCameraDegreeOrientation(const Ogre::Vector3& orientation);

        void setCameraOrientation(const Ogre::Quaternion& orientation);

        Ogre::Vector3 getCameraDegreeOrientation(void) const;

        void setNearClipDistance(Ogre::Real nearClipDistance);

        Ogre::Real getNearClipDistance(void) const;

        void setFarClipDistance(Ogre::Real farClipDistance);

        Ogre::Real getFarClipDistance(void) const;

        void setOrthographic(bool orthographic);

        bool getIsOrthographic(void) const;

        void setOrthoWindowSize(const Ogre::Vector2& orthoWindowSize);

        Ogre::Vector2 getOrthoWindowSize(void) const;

        void setFovy(const Ogre::Degree& fovy);

        Ogre::Degree getFovy(void) const;

        /**
         * @brief	On a screen narrower than the design screen (16:9, Full HD 1920 x 1080), the vertical FOV is widened by default, so that the horizontal view stays the same.
         *			A camera behavior that keeps the horizontal view by moving the camera back instead (e.g. FollowCamera2D, which keeps the 2.5D look)
         *			switches this off, then the designed FOV is used as is.
         * @param[in] aspectFovyAdjustment True (default) to widen the FOV on narrower screens, false to always use the designed FOV
         */
        void setAspectFovyAdjustment(bool aspectFovyAdjustment);

        bool getAspectFovyAdjustment(void) const;

        /**
         * @brief	The aspect ratio of the design screen (16:9, Full HD 1920 x 1080), the scenes and their cameras are authored for.
         */
        static Ogre::Real getDesignAspectRatio(void);

        /**
         * @brief	The aspect ratio this camera's shot is composed for (default the design screen 16:9). A narrower screen widens the vertical FOV, so that the
         *			horizontal view of this aspect ratio stays visible. E.g. a cutscene camera composed on a 21:9 screen (2560 x 1080) uses 2.37, then on 16:9 and on the
         *			Steam Deck (1280 x 800, 16:10) everything left and right stays in the picture.
         * @param[in] designAspectRatio The aspect ratio (width / height), values <= 0 use the design screen 16:9
         */
        void setDesignAspectRatio(Ogre::Real designAspectRatio);

        Ogre::Real getCameraDesignAspectRatio(void) const;

        void setFixedYawAxis(bool fixedYawAxis);

        bool getFixedYawAxis(void) const;

        void setShowDummyEntity(bool showDummyEntity);

        bool getShowDummyEntity(void) const;

        void setAspectRatio(Ogre::Real aspectRatio);

        Ogre::Camera* getCamera(void) const;

        Ogre::uint8 getEyeId(void) const;

    public:
        static const Ogre::String AttrActive(void)
        {
            return "Active";
        }
        static const Ogre::String AttrPosition(void)
        {
            return "Position";
        }
        static const Ogre::String AttrOrientation(void)
        {
            return "Orientation";
        }
        static const Ogre::String AttrNearClipDistance(void)
        {
            return "Near Clip Distance";
        }
        static const Ogre::String AttrFarClipDistance(void)
        {
            return "Far Clip Distance";
        }
        static const Ogre::String AttrOrthographic(void)
        {
            return "Orthographic";
        }
        static const Ogre::String AttrOrthoWindowSize(void)
        {
            return "Ortho Window Size";
        }
        static const Ogre::String AttrFovy(void)
        {
            return "Fovy";
        }
        static const Ogre::String AttrFixedYawAxis(void)
        {
            return "Fixed Yaw Axis";
        }
        static const Ogre::String AttrShowDummyItem(void)
        {
            return "Show Dummy Item";
        }
        static const Ogre::String AttrDesignAspectRatio(void)
        {
            return "Design Aspect Ratio";
        }

        /**
         * @brief This is required when a camera is created via the editor, it must be placed where placenode has been when the user clicked the mouse button.
         *		 But when a camera is loaded from scene, it must not have an orientation, else there are ugly side effects
         */
        static void setJustCreated(bool justCreated);

    private:
        void createCamera(void);
        void handleSwitchCamera(NOWA::EventDataPtr eventData);
        void handleRemoveCamera(NOWA::EventDataPtr eventData);
        void handleRemoveCameraBehavior(NOWA::EventDataPtr eventData);

        /**
         * @brief Deactivates every other camera component that is still active (without sending switch events).
         *        Called synchronously when this camera becomes active, so the camera activated last always wins.
         */
        void deactivateOtherCameras(void);

        Ogre::Radian computeFovy(const Ogre::Degree& designFovy, Ogre::Real aspectRatio) const;

    private:
        static bool justCreated;

    private:
        Ogre::Camera* camera;
        Ogre::Item* dummyItem;
        BaseCamera* baseCamera;
        Variant* active;
        Variant* position;
        Variant* orientation;
        Variant* nearClipDistance;
        Variant* farClipDistance;
        Variant* orthographic;
        Variant* orthoWindowSize;
        Variant* fovy;
        Variant* fixedYawAxis;
        Variant* showDummyEntity;
        Variant* designAspectRatio;

        Ogre::Real timeSinceLastUpdate;
        WorkspaceBaseComponent* workspaceBaseComponent;
        int eyeId;
        bool aspectFovyAdjustment;
    };

}; // namespace end

#endif