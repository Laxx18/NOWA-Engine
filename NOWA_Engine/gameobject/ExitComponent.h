#ifndef EXIT_COMPONENT_H
#define EXIT_COMPONENT_H

#include "GameObjectComponent.h"
#include "main/Events.h"

namespace NOWA
{
    class EXPORTED ExitComponent : public GameObjectComponent
    {
    public:
        typedef boost::shared_ptr<GameObject> GameObjectPtr;
        typedef boost::shared_ptr<ExitComponent> ExitCompPtr;

    public:
        ExitComponent();
        ~ExitComponent();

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

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("ExitComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "ExitComponent";
        }

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
        {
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
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        virtual bool isActivated(void) const override;

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Adds possibility to load a specified new scene, when the source GameObject reaches the GameObject with the ExitComponent. "
                   "Note: Each GameObject may have only one ExitComponent. When this GameObject does have a PhysicsTriggerComponent, that component is used to trigger the new scene when the source GameObject entered the trigger.";
        }

        Ogre::String getTargetSceneName(void) const;

        Ogre::String getCurrentSceneName(void) const;

        Ogre::Vector2 getExitDirection(void) const;

        Ogre::String getAxis(void) const;

        /**
         * @brief Sets whether this exit is a secret passage. A secret exit is not drawn as a door gap on the exploration map (neither is the exit it leads to).
         */
        void setIsSecret(bool isSecret);

        bool getIsSecret(void) const;

        /**
         * @brief Places the source game object in front of this exit, if the exit of the previous scene requested this exit's name.
         *        Called by the DotSceneImportModule after all post inits.
         */
        void applyArrival(void);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrTargetSceneName(void)
        {
            return "Target Scene Name";
        }
        static const Ogre::String AttrTargetLocationName(void)
        {
            return "Target Location Name";
        }
        static const Ogre::String AttrSourceId(void)
        {
            return "Source Id";
        }
        static const Ogre::String AttrExitDirection(void)
        {
            return "Exit Direction";
        }
        static const Ogre::String AttrAxis(void)
        {
            return "Axis";
        }
        static const Ogre::String AttrOffsetPosition(void)
        {
            return "Offset Position";
        }
        static const Ogre::String AttrIsSecret(void)
        {
            return "Is Secret";
        }

    private:
        void handlePhysicsTrigger(NOWA::EventDataPtr eventData);

    private:
        Variant* activated;
        Variant* targetSceneName;
        Variant* targetLocationName;
        Variant* sourceGameObjectId;
        Variant* exitDirection;
        Variant* axis;
        Variant* offsetPosition;
        Variant* isSecret;
        GameObject* sourceGameObject;
        bool processAlreadyAttached;
    };

}; // namespace end

#endif