/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef ROPEBRIDGECOMPONENT_H
#define ROPEBRIDGECOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

#include <vector>

namespace OgreNewt
{
    class Body;
    class Hinge;
}

namespace NOWA
{
    /**
     * @brief   A rope bridge with physically simulated planks.
     *
     *          The game object is the left anchor of the bridge, End Offset (local x/y, z is ignored) is the right anchor. Between both a chain of
     *          planks hangs with the Sag below the straight line. While the simulation runs every plank is a dynamic Newton body with gravity, two
     *          neighbouring planks are connected by a hinge around the local z axis at the point where they meet, the first and the last plank
     *          by a hinge to the world at the anchors. So the bridge only swings in the play plane (x/y), exactly like the player moves, it gives
     *          way under the weight of whoever walks on it and swings back.
     *
     *          The ropes (two under the planks, the handrails and the suspenders) are drawn on every plank and move with it. They are visual only,
     *          only the planks collide. In the editor the whole bridge is one mesh in its rest pose.
     *
     *          The planks take the Category of the game object. For the player use a category with the Contact Behavior 'Carrier' to the player
     *          (e.g. the existing 'Branch', Branch/Player is Carrier): the player latches its velocity every frame and would else slide on a swinging plank.
     *
     *          Keep the scale of the game object at 1 1 1, the sizes are set with the attributes.
     */
    class EXPORTED RopeBridgeComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<RopeBridgeComponent> RopeBridgeComponentPtr;

    public:
        RopeBridgeComponent();

        virtual ~RopeBridgeComponent();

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
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void);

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

        void setEndOffset(const Ogre::Vector3& endOffset);

        Ogre::Vector3 getEndOffset(void) const;

        void setSag(Ogre::Real sag);

        Ogre::Real getSag(void) const;

        void setPlankWidth(Ogre::Real plankWidth);

        Ogre::Real getPlankWidth(void) const;

        void setPlankGap(Ogre::Real plankGap);

        Ogre::Real getPlankGap(void) const;

        void setPlankDepth(Ogre::Real plankDepth);

        Ogre::Real getPlankDepth(void) const;

        void setPlankThickness(Ogre::Real plankThickness);

        Ogre::Real getPlankThickness(void) const;

        void setPlankMass(Ogre::Real plankMass);

        Ogre::Real getPlankMass(void) const;

        void setMaxBend(Ogre::Real maxBend);

        Ogre::Real getMaxBend(void) const;

        void setJointFriction(Ogre::Real jointFriction);

        Ogre::Real getJointFriction(void) const;

        void setGravity(const Ogre::Vector3& gravity);

        Ogre::Vector3 getGravity(void) const;

        void setHandrailHeight(Ogre::Real handrailHeight);

        Ogre::Real getHandrailHeight(void) const;

        void setSuspenderEvery(int suspenderEvery);

        int getSuspenderEvery(void) const;

        void setRopeRadius(Ogre::Real ropeRadius);

        Ogre::Real getRopeRadius(void) const;

        void setPostHeight(Ogre::Real postHeight);

        Ogre::Real getPostHeight(void) const;

        void setPostRadius(Ogre::Real postRadius);

        Ogre::Real getPostRadius(void) const;

        void setPlankDatablock(const Ogre::String& plankDatablock);

        Ogre::String getPlankDatablock(void) const;

        void setRopeDatablock(const Ogre::String& ropeDatablock);

        Ogre::String getRopeDatablock(void) const;

        void setPostDatablock(const Ogre::String& postDatablock);

        Ogre::String getPostDatablock(void) const;

        /**
         * @brief Gets the number of planks of the bridge.
         */
        unsigned int getPlankCount(void) const;

        /**
         * @brief Gets the number of joints: plank count + 1. Joint 0 holds the first plank at the left anchor, the last joint the last plank at
         *        the right anchor, joint i connects plank i - 1 with plank i.
         */
        unsigned int getJointCount(void) const;

        /**
         * @brief Breaks the joint with the given index while the simulation runs (a rope tears). The planks on both sides fall down as far
         *        as the rest of the chain lets them. Breaking both joints of a plank lets it fall down completely.
         */
        void breakJoint(unsigned int index);

        /**
         * @brief Gets whether the joint with the given index is broken.
         */
        bool isJointBroken(unsigned int index) const;

        /**
         * @brief Gets the world position of the plank with the given index (its centre).
         */
        Ogre::Vector3 getPlankPosition(unsigned int index) const;

        /**
         * @brief Gets the index of the plank whose centre is closest to the given world position (e.g. the plank under the player).
         *        Returns getPlankCount() if the bridge is not simulated.
         */
        unsigned int getNearestPlankIndex(const Ogre::Vector3& position) const;

        /**
         * @brief Hangs the whole bridge in again while simulating: every plank back to its rest pose, every joint new (also the broken ones).
         *        Call it only when nobody stands on the bridge, the planks jump back into place.
         */
        void repair(void);

    public:
        /**
         * @see		GameObjectComponent::getStaticClassId
         */
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("RopeBridgeComponent");
        }

        /**
         * @see		GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "RopeBridgeComponent";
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
            return "Usage: A rope bridge with physically simulated planks. The game object is the left anchor, End Offset (local x/y) the right anchor. "
                   "While simulating, every plank is a dynamic body, neighbouring planks are connected by hinges around z, so the bridge swings in the play plane "
                   "and gives way under the player. The planks take the Category of this game object: use a category with Contact Behavior 'Carrier' to the player "
                   "(e.g. 'Bridge', NOT a one way category like 'Branch': its contacts drop when the loaded planks sink). Keep the scale at 1 1 1. "
                   "Lua: breakJoint(index) lets a rope tear, repair() hangs the bridge in again.";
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
        static const Ogre::String AttrEndOffset(void)
        {
            return "End Offset";
        }
        static const Ogre::String AttrSag(void)
        {
            return "Sag";
        }
        static const Ogre::String AttrPlankWidth(void)
        {
            return "Plank Width";
        }
        static const Ogre::String AttrPlankGap(void)
        {
            return "Plank Gap";
        }
        static const Ogre::String AttrPlankDepth(void)
        {
            return "Plank Depth";
        }
        static const Ogre::String AttrPlankThickness(void)
        {
            return "Plank Thickness";
        }
        static const Ogre::String AttrPlankMass(void)
        {
            return "Plank Mass";
        }
        static const Ogre::String AttrMaxBend(void)
        {
            return "Max Bend";
        }
        static const Ogre::String AttrJointFriction(void)
        {
            return "Joint Friction";
        }
        static const Ogre::String AttrGravity(void)
        {
            return "Gravity";
        }
        static const Ogre::String AttrHandrailHeight(void)
        {
            return "Handrail Height";
        }
        static const Ogre::String AttrSuspenderEvery(void)
        {
            return "Suspender Every";
        }
        static const Ogre::String AttrRopeRadius(void)
        {
            return "Rope Radius";
        }
        static const Ogre::String AttrPostHeight(void)
        {
            return "Post Height";
        }
        static const Ogre::String AttrPostRadius(void)
        {
            return "Post Radius";
        }
        static const Ogre::String AttrPlankDatablock(void)
        {
            return "Plank Datablock";
        }
        static const Ogre::String AttrRopeDatablock(void)
        {
            return "Rope Datablock";
        }
        static const Ogre::String AttrPostDatablock(void)
        {
            return "Post Datablock";
        }

    public:
        // Vertex data of one part of a mesh: 12 floats per vertex (position, normal, tangent with handedness, uv)
        struct MeshPart
        {
            std::vector<float> vertices;
            std::vector<Ogre::uint32> indices;
        };

    private:
        // One plank in the rest pose, in the space of the game object (x/y plane)
        struct PlankPose
        {
            Ogre::Vector2 centre = Ogre::Vector2::ZERO;
            Ogre::Real angle = 0.0f;
            bool hasSuspender = false;
        };

        // One simulated plank
        struct Plank
        {
            Ogre::SceneNode* node = nullptr;
            Ogre::Item* item = nullptr;
            OgreNewt::Body* body = nullptr;
        };

    private:
        // Computes joint points and plank poses from the attributes (logic thread)
        void computeLayout(void);

        // Builds the meshes and the items of the editor view (posts + bridge in rest pose)
        void rebuildMeshes(void);

        void destroyMeshes(void);

        void createSimulation(void);

        void destroySimulation(void);

        void setRestDeckVisible(bool visible);

        // Render thread only
        Ogre::MeshPtr createMesh(const Ogre::String& meshName, MeshPart* parts, size_t partCount);

        void applyDatablocks(Ogre::Item* item, const Ogre::String* datablockNames, size_t count);

        void removeMesh(const Ogre::String& meshName);

    private:
        Ogre::String name;

        // Layout
        std::vector<Ogre::Vector2> jointPoints;
        std::vector<PlankPose> plankPoses;
        Ogre::Real pitch;
        Ogre::Real usedPlankWidth;

        // Editor view
        Ogre::Item* postsItem;
        Ogre::Item* deckItem;
        Ogre::String postsMeshName;
        Ogre::String deckMeshName;
        Ogre::String plankMeshName;
        Ogre::String plankSuspenderMeshName;
        // The shared meshes of the simulated planks (render thread)
        Ogre::MeshPtr plankMesh;
        Ogre::MeshPtr plankSuspenderMesh;

        // Simulation
        std::vector<Plank> planks;
        std::vector<OgreNewt::Hinge*> joints;
        bool simulating;

        Variant* activated;
        Variant* endOffset;
        Variant* sag;
        Variant* plankWidth;
        Variant* plankGap;
        Variant* plankDepth;
        Variant* plankThickness;
        Variant* plankMass;
        Variant* maxBend;
        Variant* jointFriction;
        Variant* gravity;
        Variant* handrailHeight;
        Variant* suspenderEvery;
        Variant* ropeRadius;
        Variant* postHeight;
        Variant* postRadius;
        Variant* plankDatablock;
        Variant* ropeDatablock;
        Variant* postDatablock;
    };

}; // namespace end

#endif
