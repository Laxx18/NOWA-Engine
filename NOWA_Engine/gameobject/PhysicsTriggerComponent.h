#ifndef PHYSICS_TRIGGER_COMPONENT_H
#define PHYSICS_TRIGGER_COMPONENT_H

#include "OgreNewt_TriggerBody.h"
#include "OgreNewt_World.h"
#include "PhysicsActiveComponent.h"

#include <mutex>

namespace NOWA
{
    class LuaScript;

    class EXPORTED PhysicsTriggerComponent : public PhysicsActiveComponent
    {
    public:
        class PhysicsTriggerCallback : public OgreNewt::TriggerCallback
        {
        public:
            PhysicsTriggerCallback(GameObject* owner, LuaScript* luaScript, luabind::object& enterClosureFunction, luabind::object& insideClosureFunction, luabind::object& leaveClosureFunction);

            virtual ~PhysicsTriggerCallback();

            virtual void OnEnter(const OgreNewt::Body* visitor) override;

            virtual void OnInside(const OgreNewt::Body* visitor) override;

            virtual void OnExit(const OgreNewt::Body* visitor) override;

            void setLuaScript(LuaScript* luaScript);

            void setDebugData(bool bDebugData);

            void setCategoryId(unsigned int categoryId);

            void setTriggerFunctions(luabind::object& enterClosureFunction, luabind::object& insideClosureFunction, luabind::object& leaveClosureFunction);

        private:
            GameObject* owner;
            LuaScript* luaScript;
            bool bDebugData;
            bool onInsideFunctionAvailable;
            unsigned int categoryId;
            /**
             * @brief Returns a copy of the shared pointer of the given closure, thread safe.
             * @note  Called on the Newton threads. Only the shared pointer is copied, the luabind::object itself is never copied there.
             */
            boost::shared_ptr<luabind::object> getClosure(const boost::shared_ptr<luabind::object>& closure) const;
            // The closures live in shared pointers on purpose. OnEnter/OnExit run in parallel on the Newton worker threads (CalculateJointContacts),
            // OnInside on the Newton thread. Copying a luabind::object there writes to the Lua registry and the Lua stack (lua_rawgeti, luaL_ref),
            // which is not thread safe. Two bodies in the volume at the same time corrupted the registry, then Lua reported
            // 'attempt to call a number value'. Now the luabind::object is only created and called on the logic thread.
            boost::shared_ptr<luabind::object> enterClosureFunction;
            boost::shared_ptr<luabind::object> insideClosureFunction;
            boost::shared_ptr<luabind::object> leaveClosureFunction;
            mutable std::mutex closureMutex;
        };

    public:
        typedef boost::shared_ptr<PhysicsTriggerComponent> PhysicsTriggerCompPtr;

    public:
        PhysicsTriggerComponent();

        virtual ~PhysicsTriggerComponent();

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
         * @see		GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		PhysicsComponent::isMovable
         */
        virtual bool isMovable(void) const override
        {
            return false;
        }

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        virtual void showDebugData(void) override;

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("PhysicsTriggerComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "PhysicsTriggerComponent";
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
            return "Usage: This component is used to specify an area, which is triggered when another game object enters the erea. "
                   "Requirements: A kind of physics component.";
        }

        virtual void reCreateCollision(bool overwrite = false) override;

        void setCategories(const Ogre::String& categories);

        Ogre::String getCategories(void) const;

        /**
         * @brief Lua closure function gets called in order to react when a game object enters the trigger area.
         * @param[in] closureFunction The closure function set.
         */
        void reactOnEnter(luabind::object closureFunction);

        /**
         * @brief Lua closure function gets called in order to react when a game object is inside the trigger area.
         * @param[in] closureFunction The closure function set.
         * @note: This function should only be used if really necessary, because this function gets triggered permanently.
         */
        void reactOnInside(luabind::object closureFunction);

        /**
         * @brief Lua closure function gets called in order to react when a game object leaves the trigger area.
         * @param[in] closureFunction The closure function set.
         */
        void reactOnLeave(luabind::object closureFunction);

    public:
        static const Ogre::String AttrCategories(void)
        {
            return "Categories";
        }

    protected:
        virtual bool createDynamicBody(void);

    private:
        Variant* categories;
        unsigned int categoriesId;
        luabind::object enterClosureFunction;
        luabind::object insideClosureFunction;
        luabind::object leaveClosureFunction;
    };

}; // namespace end

#endif