#include "NOWAPrecompiled.h"
#include "PhysicsRagDollComponentV2.h"
#include "JointComponents.h"
#include "OgreNewt_KinematicBody.h"
#include "TagPointComponent.h"
#include "main/AppStateManager.h"
#include "utilities/AnimationBlenderV2.h"
#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

#include "Animation/OgreBone.h"
#include "Animation/OgreSkeletonAnimation.h"
#include "Animation/OgreSkeletonInstance.h"
#include "OgreMesh2.h"
#include "OgreSubMesh2.h"
#include "Vao/OgreVertexArrayObject.h"

#include <atomic>
#include <chrono>
#include <unordered_map>
#include <vector>

// Diagnostic: logs per ragdoll state change how long destroyBody() (includes the Newton Sync) and createRagDoll() (rag bones and hulls)
// took on the render thread. One line per state change, so it never spams. Comment in to measure.
// #define NOWA_RAGDOLL_TIMING_DIAG

namespace
{
    // Content of the .rag files, so a ragdoll state change (e.g. every kill) does not open the file again.
    // Measured: openResource + reading took about 7 ms per kill (Ogre searches the resource groups and archives), parsing the cached text is
    // negligible. Only used inside createRagDoll(), which only runs in the render command of internalApplyState(), so only one thread is here.
    // connect() (simulation start in the editor, level start in the game) increments the generation, then the cache is emptied on the next use,
    // so a .rag file changed in the editor is read again on the next play.
    std::atomic<unsigned int> ragConfigGeneration{0};
    unsigned int ragConfigCacheGeneration = 0;
    std::unordered_map<Ogre::String, Ogre::String> ragConfigCache;

    bool getRagConfigText(const Ogre::String& fileName, Ogre::String& outText)
    {
        const unsigned int generation = ragConfigGeneration.load(std::memory_order_acquire);
        if (generation != ragConfigCacheGeneration)
        {
            ragConfigCache.clear();
            ragConfigCacheGeneration = generation;
        }

        auto it = ragConfigCache.find(fileName);
        if (it != ragConfigCache.end())
        {
            outText = it->second;
            return true;
        }

        Ogre::DataStreamPtr stream = Ogre::ResourceGroupManager::getSingleton().openResource(fileName);
        if (stream.isNull())
        {
            return false;
        }
        outText = stream->getAsString();
        stream->close();

        ragConfigCache[fileName] = outText;
        return true;
    }
}

#ifdef NOWA_RAGDOLL_TIMING_DIAG
namespace
{
    // Finer split of one state change, summed over all rag bones. Only written on the render thread, inside internalApplyState.
    struct RagdollTimingDiag
    {
        double xmlMs = 0.0;         // open + parse the .rag file
        double ragBonesMs = 0.0;    // all RagBone constructors (includes hulls and Newton bodies)
        double hullsMs = 0.0;       // only the convex hulls inside the RagBone constructors
        double jointsMs = 0.0;      // all joinBones
        double inactiveMs = 0.0;    // createInactiveRagdoll as a whole
        double endRagdollMs = 0.0;  // endRagdolling inside createInactiveRagdoll
        double dynamicBodyMs = 0.0; // createDynamicBody inside createInactiveRagdoll
    };
    RagdollTimingDiag g_ragdollTimingDiag;

    double ragdollDiagMs(const std::chrono::steady_clock::time_point& start)
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
}
#endif

#include "modules/LuaScriptApi.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    typedef boost::shared_ptr<JointComponent> JointCompPtr;
    typedef boost::shared_ptr<JointBallAndSocketComponent> JointBallAndSocketCompPtr;
    typedef boost::shared_ptr<JointHingeComponent> JointHingeCompPtr;
    typedef boost::shared_ptr<JointHingeActuatorComponent> JointHingeActuatorCompPtr;
    typedef boost::shared_ptr<JointUniversalComponent> JointUniversalCompPtr;
    typedef boost::shared_ptr<JointUniversalActuatorComponent> JointUniversalActuatorCompPtr;
    typedef boost::shared_ptr<JointKinematicComponent> JointKinematicCompPtr;

    // ============================================================================
    // Helper: extract skeleton-local position and orientation from a V2 Bone.
    // _getLocalSpaceTransform() returns the accumulated bone transform in skeleton
    // space (all parent bones applied, but NOT the parent SceneNode). This is the
    // direct equivalent of V1's OldBone::_getDerivedPosition/Orientation().
    // ============================================================================

    void PhysicsRagDollComponentV2::extractBoneDerivedTransform(Ogre::Bone* bone, Ogre::Vector3& outPos, Ogre::Quaternion& outOrient)
    {
        const Ogre::SimpleMatrixAf4x3& t = bone->_getLocalSpaceTransform();

        Ogre::Matrix4 mat4;
        t.store(&mat4);

        Ogre::Vector3 scale;
        mat4.decomposition(outPos, scale, outOrient);
    }

    // ============================================================================
    // Constructor / Destructor
    // ============================================================================

    PhysicsRagDollComponentV2::PhysicsRagDollComponentV2() :
        PhysicsActiveComponent(),
        rdState(PhysicsRagDollComponentV2::INACTIVE),
        rdOldState(PhysicsRagDollComponentV2::INACTIVE),
        skeletonInstance(nullptr),
        animationEnabled(true),
        ragdollPositionOffset(Ogre::Vector3::ZERO),
        ragdollOrientationOffset(Ogre::Quaternion::IDENTITY),
        activated(new Variant(PhysicsRagDollComponentV2::AttrActivated(), true, this->attributes)),
        boneConfigFile(new Variant(PhysicsRagDollComponentV2::AttrBonesConfigFile(), Ogre::String(), this->attributes)),
        state(new Variant(PhysicsRagDollComponentV2::AttrState(), {"Inactive", "Animation", "Ragdolling", "PartialRagdolling"}, this->attributes)),
        isSimulating(false),
        oldAnimationId(-1)
    {
        this->boneConfigFile->setDescription("Name of the XML config file, no path, e.g. FlubberRagdoll.rag");
        this->boneConfigFile->addUserData(GameObject::AttrActionFileOpenDialog(), "Models");

        this->gyroscopicTorque->setValue(false);
        this->gyroscopicTorque->setVisible(false);

        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &PhysicsRagDollComponentV2::gameObjectAnimationChangedDelegate), EventDataAnimationChanged::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &PhysicsRagDollComponentV2::deleteJointDelegate), EventDataDeleteJoint::getStaticEventType());
    }

    PhysicsRagDollComponentV2::~PhysicsRagDollComponentV2()
    {
    }

    // ============================================================================
    // init
    // ============================================================================

    bool PhysicsRagDollComponentV2::init(rapidxml::xml_node<>*& propertyElement)
    {
        PhysicsActiveComponent::parseCommonProperties(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BoneConfigFile")
        {
            this->boneConfigFile->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (this->boneConfigFile->getString().length() == 0)
        {
            return false;
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "State")
        {
            Ogre::String stateCaption = XMLConverter::getAttrib(propertyElement, "data", "Inactive");
            this->state->setListSelectedValue(stateCaption);
            if (stateCaption == "Inactive")
            {
                this->rdState = PhysicsRagDollComponentV2::INACTIVE;
            }
            else if (stateCaption == "Animation")
            {
                this->rdState = PhysicsRagDollComponentV2::ANIMATION;
            }
            else if (stateCaption == "Ragdolling")
            {
                this->rdState = PhysicsRagDollComponentV2::RAGDOLLING;
                this->animationEnabled = false;
            }
            else if (stateCaption == "PartialRagdolling")
            {
                this->rdState = PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING;
            }
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    // ============================================================================
    // clone
    // ============================================================================

    GameObjectCompPtr PhysicsRagDollComponentV2::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PhysicsRagDollComponentV2Ptr clonedCompPtr(boost::make_shared<PhysicsRagDollComponentV2>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setMass(this->mass->getReal());
        clonedCompPtr->setMassOrigin(this->massOrigin->getVector3());
        clonedCompPtr->setLinearDamping(this->linearDamping->getReal());
        clonedCompPtr->setAngularDamping(this->angularDamping->getVector3());
        clonedCompPtr->setGravity(this->gravity->getVector3());
        clonedCompPtr->setGravitySourceCategory(this->gravitySourceCategory->getString());
        clonedCompPtr->setConstraintDirection(this->constraintDirection->getVector3());
        clonedCompPtr->setDensity(this->density->getReal());

        clonedCompPtr->setSpeed(this->speed->getReal());
        clonedCompPtr->setMinSpeed(this->minSpeed->getReal());
        clonedCompPtr->setMaxSpeed(this->maxSpeed->getReal());
        clonedCompPtr->setCollisionType(this->collisionType->getListSelectedValue());
        // Attention: Was missing, so every clone (copy, placed group) got 0 0 0 and was no more locked to the 2D plane (enemies drifted away in z).
        clonedCompPtr->setConstraintAxis(this->constraintAxis->getVector3());
        clonedCompPtr->setCollisionSize(this->collisionSize->getVector3());
        clonedCompPtr->setCollisionPosition(this->collisionPosition->getVector3());
        clonedCompPtr->setCollisionDirection(this->collisionDirection->getVector3());
        clonedCompPtr->setGyroscopicTorqueEnabled(this->gyroscopicTorque->getBool());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setBoneConfigFile(this->boneConfigFile->getString());
        clonedCompPtr->setState(this->state->getListSelectedValue());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCollidable(this->collidable->getBool());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    // ============================================================================
    // postInit
    // ============================================================================

    bool PhysicsRagDollComponentV2::postInit(void)
    {
        bool success = PhysicsComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsRagDollComponentV2] Post init physics rag doll component for game object: " + this->gameObjectPtr->getName());

        // Physics active component must be dynamic, else a mess occurs
        this->gameObjectPtr->setDynamic(true);
        this->gameObjectPtr->getAttribute(GameObject::AttrDynamic())->setVisible(false);

        return success;
    }

    // ============================================================================
    // onRemoveComponent
    // ============================================================================

    void PhysicsRagDollComponentV2::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsRagDollComponentV2] Destructor physics rag doll component for game object: " + this->gameObjectPtr->getName());

        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &PhysicsRagDollComponentV2::gameObjectAnimationChangedDelegate), EventDataAnimationChanged::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &PhysicsRagDollComponentV2::deleteJointDelegate), EventDataDeleteJoint::getStaticEventType());

        // Cut the physics thread loose from this object FIRST. The root rag bone body carries a force
        // and torque callback bound to this instance, and this derived destructor runs before
        // ~PhysicsComponent (which is where destroyBody() finally removes it). Everything below
        // destroys the derived part of the object, so any call the physics thread makes in the meantime
        // lands in freed memory.
        // Remembered for the rag bones below: destroyBody() deletes the body and sets physicsBody to nullptr.
        OgreNewt::Body* destroyedBody = this->physicsBody;
        if (nullptr != this->physicsBody && nullptr != this->ogreNewt && false == this->ogreNewt->isShuttingDown())
        {
            this->destroyBody();
        }
        else
        {
            destroyedBody = nullptr;
        }

        // Attention: While ragdolling the root rag bone shares the component body. deleteRagBone() only skips it by identity
        // (body != physicsBody). After destroyBody() physicsBody is nullptr, so the root rag bone deleted the already freed body
        // a second time -> heap corruption in RtlFreeHeap (an enemy killed in ragdoll state, deleted delayed).
        if (nullptr != destroyedBody)
        {
            for (auto& ragData : this->ragDataList)
            {
                if (nullptr != ragData.ragBone && destroyedBody == ragData.ragBone->body)
                {
                    ragData.ragBone->body = nullptr;
                }
            }
        }

        // The rag bones own scene nodes (removeAndDestroyChild in deleteRagBone). Destroying them here on the
        // logic thread raced the render thread, which updates the scene graph with the SceneManager worker
        // threads at the same time: the node memory got corrupted and a later frame crashed in a SceneMgr
        // worker (seen after dying, which builds the ragdoll, and then loading another scene). The same
        // deletion in endRagdolling() already runs on the render thread.
        if (false == this->ragDataList.empty())
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                while (this->ragDataList.size() > 0)
                {
                    RagBone* ragBone = this->ragDataList.back().ragBone;
                    delete ragBone;
                    this->ragDataList.pop_back();
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsRagDollComponentV2::onRemoveComponent");
        }

        this->rdState = PhysicsRagDollComponentV2::INACTIVE;
        boost::shared_ptr<EventDataGameObjectIsInRagDollingState> eventDataGameObjectIsInRagDollingState(new EventDataGameObjectIsInRagDollingState(this->gameObjectPtr->getId(), false));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGameObjectIsInRagDollingState);
        this->activated->setValue(false);
    }

    // ============================================================================
    // createRagDoll
    // ============================================================================

    bool PhysicsRagDollComponentV2::createRagDoll(const Ogre::String& boneName)
    {
        // ALWAYS capture the current scene node transform.
        // V2 meshes typically use non-unit scale (e.g., 0.01 for cm->m conversion).
        //
        // FIX: Use the DERIVED transform (and force it to be up to date) instead of the
        // local transform. applyModelStateToRagdoll() and applyRagdollStateToModel() both
        // operate on the DERIVED node transform. Capturing the LOCAL transform here mixed
        // two different spaces, which offsets the whole ragdoll as soon as the game object
        // node is parented below another node. For a root level node both are identical,
        // so this change is a no-op in the simple case and correct in the general case.
        this->initialPosition = this->gameObjectPtr->getSceneNode()->_getDerivedPositionUpdated();
        this->initialScale = this->gameObjectPtr->getSceneNode()->_getDerivedScaleUpdated();
        this->initialOrientation = this->gameObjectPtr->getSceneNode()->_getDerivedOrientationUpdated();

        if (true == this->boneConfigFile->getString().empty())
        {
            return true;
        }

#ifdef NOWA_RAGDOLL_TIMING_DIAG
        const auto diagXmlStart = std::chrono::steady_clock::now();
#endif
        // Read once per file and level, see getRagConfigText()
        Ogre::String data;
        if (false == getRagConfigText(this->boneConfigFile->getString(), data))
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2] Could not open bone configuration file: " + this->boneConfigFile->getString() + " for game object: " + this->gameObjectPtr->getName());
            return false;
        }

        // Attention: rapidxml parses in place and the nodes point into xmlBuffer, so it must live until the end of this function
        rapidxml::xml_document<> doc;
        std::vector<char> xmlBuffer(data.begin(), data.end());
        xmlBuffer.push_back('\0');
        try
        {
            doc.parse<0>(&xmlBuffer[0]);
        }
        catch (const rapidxml::parse_error&)
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2] Could not parse configuration file: " + this->boneConfigFile->getString() + " for game object: " + this->gameObjectPtr->getName());
            return false;
        }
#ifdef NOWA_RAGDOLL_TIMING_DIAG
        g_ragdollTimingDiag.xmlMs += ragdollDiagMs(diagXmlStart);
#endif
        rapidxml::xml_node<>* root = doc.first_node();

        if (!root)
        {
            Ogre::LogManager::getSingleton().logMessage("[PhysicsRagDollComponentV2] Error: cannot find 'root' in xml file: " + this->boneConfigFile->getString());
            return false;
        }

        // Check if the ragdoll config has a default pose
        Ogre::String defaultPose;
        if (auto* poseAttr = root->first_attribute("Pose"))
        {
            defaultPose = poseAttr->value();
        }

        if (auto* posOffsetAttr = root->first_attribute("PositionOffset"))
        {
            this->ragdollPositionOffset = Ogre::StringConverter::parseVector3(posOffsetAttr->value());
        }

        if (auto* orientOffsetAttr = root->first_attribute("OrientationOffset"))
        {
            Ogre::Vector3 dirOffset = Ogre::StringConverter::parseVector3(orientOffsetAttr->value());
            if (dirOffset != Ogre::Vector3::ZERO)
            {
                Ogre::Matrix3 rot;
                rot.FromEulerAnglesXYZ(Ogre::Degree(dirOffset.x), Ogre::Degree(dirOffset.y), Ogre::Degree(dirOffset.z));
                this->ragdollOrientationOffset.FromRotationMatrix(rot);
            }
        }

        // Get the Item (V2)
        Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr == item)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2] Error cannot create rag doll body, because the game object has no Item with mesh for game object: " + this->gameObjectPtr->getName());
            return false;
        }

        if (!item->hasSkeleton())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2] Error: Item has no skeleton for game object: " + this->gameObjectPtr->getName());
            return false;
        }

        this->skeletonInstance = item->getSkeletonInstance();

        // Apply default pose if specified
        if (defaultPose.length() > 0 && nullptr != this->skeletonInstance)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, defaultPose, item]()
            {
                Ogre::IdString poseIdString(defaultPose);
                if (this->skeletonInstance->hasAnimation(poseIdString))
                {
                    Ogre::SkeletonAnimation* anim = this->skeletonInstance->getAnimation(poseIdString);
                    anim->setEnabled(true);
                    anim->setLoop(false);
                    anim->setTime(100.0f);
                    this->skeletonInstance->update();
                    anim->setEnabled(false);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsRagDollComponentV2::createRagDoll_pose");
        }

        // First delete all prior created ragbones
        while (this->ragDataList.size() > 0)
        {
            RagBone* ragBone = this->ragDataList.back().ragBone;
            delete ragBone;
            this->ragDataList.pop_back();
        }

        if (nullptr != this->rootJointCompPtr)
        {
            this->rootJointCompPtr.reset();
        }

        bool success = false;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, &success, root, boneName]()
        {
            // Parse rag doll data from xml (must run on render thread for bone access)
            success = this->createRagDollFromXML(root, boneName);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsRagDollComponentV2::createRagDollFromXML");

        if (false == success)
        {
            return false;
        }

        this->physicsBody->setUserData(OgreNewt::Any(dynamic_cast<PhysicsComponent*>(this)));
        this->physicsBody->setType(this->gameObjectPtr->getCategoryId());

        const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), this->ogreNewt);
        this->physicsBody->setMaterialGroupID(materialId);

        return true;
    }

    // ============================================================================
    // connect
    // ============================================================================

    bool PhysicsRagDollComponentV2::connect(void)
    {
        bool success = PhysicsActiveComponent::connect();

        this->isSimulating = true;

        // A .rag file changed in the editor must be read again, see getRagConfigText()
        ragConfigGeneration.fetch_add(1, std::memory_order_release);

        this->internalApplyState();

        return success;
    }

    // ============================================================================
    // disconnect
    // ============================================================================

    bool PhysicsRagDollComponentV2::disconnect(void)
    {
        // Remove the tracked closure FIRST. applyRagdollStateToModel() drives the game object
        // scene node from the root body, so as long as the closure is still registered it can fire
        // once more on the render thread while the rest of this function runs, and drag the node
        // back to the collapsed ragdoll pose after it has been restored below.
        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);

        const bool wasRagdolling = (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING && false == this->ragDataList.empty());

        bool success = PhysicsActiveComponent::disconnect();

        this->isSimulating = false;
        this->internalShowDebugData(false);

        if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING || this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
        {
            this->endRagdolling();
        }
        else if (nullptr != this->skeletonInstance)
        {
            // endRagdolling() is skipped when a script already switched the state back to
            // Inactive - but the bones it made manual were never released in that case, so
            // the next connect() found a skeleton that ignores all animations. Released
            // unconditionally here, which is harmless when nothing was manual.
            for (auto it = this->ragDataList.cbegin(); it != this->ragDataList.cend(); ++it)
            {
                if (nullptr != it->ragBone && nullptr != it->ragBone->getBone())
                {
                    this->skeletonInstance->setManualBone(it->ragBone->getBone(), false);
                }
            }
            this->animationEnabled = true;
        }

        if (true == wasRagdolling)
        {
            // endRagdolling() has reset all bones to the bind pose, but the game object node is
            // still where the ragdoll collapsed to. Since the node was driven from the ROOT body,
            // it sits roughly one pelvis height below the object origin once the ragdoll has fallen
            // over, which is exactly why the character ended up half way in the ground after
            // stopping the simulation. Put the node back to where the ragdoll started.
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                auto node = this->gameObjectPtr->getSceneNode();
                node->setPosition(this->initialPosition);
                node->setOrientation(this->initialOrientation);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsRagDollComponentV2::disconnect_restoreNode");
        }

        // Only rdOldState was reset here, rdState kept whatever it was when the simulation
        // stopped. The next connect() then ran internalApplyState() with RAGDOLLING again
        // and rebuilt the ragdoll, disabling all animations right after the blender had
        // enabled them.
        const Ogre::String configuredState = this->state->getListSelectedValue();
        if ("Ragdolling" == configuredState)
        {
            this->rdState = PhysicsRagDollComponentV2::RAGDOLLING;
        }
        else if ("PartialRagdolling" == configuredState)
        {
            this->rdState = PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING;
        }
        else if ("Animation" == configuredState)
        {
            this->rdState = PhysicsRagDollComponentV2::ANIMATION;
        }
        else
        {
            this->rdState = PhysicsRagDollComponentV2::INACTIVE;
        }

        this->rdOldState = PhysicsRagDollComponentV2::INACTIVE;

        return success;
    }

    // ============================================================================
    // getClassName / getParentClassName / getParentParentClassName
    // ============================================================================

    Ogre::String PhysicsRagDollComponentV2::getClassName(void) const
    {
        return "PhysicsRagDollComponentV2";
    }

    Ogre::String PhysicsRagDollComponentV2::getParentClassName(void) const
    {
        return "PhysicsActiveComponent";
    }

    Ogre::String PhysicsRagDollComponentV2::getParentParentClassName(void) const
    {
        return "PhysicsComponent";
    }

    // ============================================================================
    // gameObjectAnimationChangedDelegate
    // ============================================================================

    void PhysicsRagDollComponentV2::gameObjectAnimationChangedDelegate(EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataAnimationChanged> castEventData = boost::static_pointer_cast<NOWA::EventDataAnimationChanged>(eventData);
        unsigned long id = castEventData->getGameObjectId();

        if (this->gameObjectPtr->getId() == id)
        {
            if (this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING && AnimationBlenderV2::ANIM_JUMP_START == castEventData->getAnimationId() && this->oldAnimationId != castEventData->getAnimationId())
            {
                // Could trigger state changes on specific animations
            }

            this->oldAnimationId = castEventData->getAnimationId();
        }
    }

    // ============================================================================
    // setActivated
    // ============================================================================

    void PhysicsRagDollComponentV2::setActivated(bool activated)
    {
        // ANIMATION state: the game object walks with its ordinary dynamic body (exactly like Inactive), the rag bone hulls are
        // kinematic and only follow the animated bones. So the base class handles the body, the hulls need no callback.
        if (PhysicsRagDollComponentV2::ANIMATION == this->rdState)
        {
            PhysicsActiveComponent::setActivated(activated);
            return;
        }

        // Discriminate on the presence of rag bones, not on the state name: ANIMATION state also owns
        // rag bone bodies now, and handing those to the base class would install its moveCallback on
        // the root body and thus re-introduce gravity on an animation-driven ragdoll.
        if (false == this->ragDataList.empty())
        {
            this->activated->setValue(activated);

            for (auto it = this->ragDataList.begin(); it != this->ragDataList.end(); ++it)
            {
                if (true == activated)
                {
                    (*it).ragBone->getBody()->unFreeze();
                }
                else
                {
                    (*it).ragBone->getBody()->freeze();
                }
            }

            // Freezing alone does NOT stop the force and torque callback of the ROOT body, which is
            // bound to this component. Deactivating a ragdoll before deleting its game object - the
            // usual way to make a teardown safe - therefore did not actually make it safe. Bind and
            // unbind that callback here, mirroring what the RagBone constructor does.
            for (size_t j = 0; j < this->ragDataList.size(); j++)
            {
                if (nullptr == this->ragDataList[j].ragBone || this->ragDataList[j].ragBone->getBody() != this->physicsBody)
                {
                    continue;
                }

                if (true == activated)
                {
                    // ANIMATION state must stay without a callback: there the bodies are pinned to the
                    // animated bones and must not receive gravity or any other force.
                    if (PhysicsRagDollComponentV2::ANIMATION != this->rdState)
                    {
                        this->physicsBody->setCustomForceAndTorqueCallback<PhysicsRagDollComponentV2>(&PhysicsActiveComponent::moveCallback, this);
                    }
                }
                else
                {
                    if (nullptr != this->ogreNewt && false == this->ogreNewt->isShuttingDown())
                    {
                        this->ogreNewt->Sync();
                    }

                    this->physicsBody->removeForceAndTorqueCallback();
                }
            }
        }
        else
        {
            // Inactive state: createDynamicBody() has created ONE ordinary dynamic body, which must
            // behave exactly like a plain PhysicsActiveComponent. The base class installs the force
            // and torque callback here (and adds the body to the world) - skipping that left the body
            // without gravity, so Newton pushed it out of the ground penetration and nothing ever
            // pulled it back down.
            PhysicsActiveComponent::setActivated(activated);
        }
    }

    // ============================================================================
    // update
    //
    // ROOT CAUSE EXPLAINED (V1 vs V2 bone cascade):
    //
    // V1 OldNode with inheritOrientation=false:
    //   derivedOri = localOri                                          (orientation: no parent)
    //   derivedPos = parentOri * (parentScale * localPos) + parentPos  (position: STILL uses parentOri!)
    //
    // V2 Bone with inheritOrientation=false (via retain()):
    //   derivedOri = localOri                                          (orientation: no parent)
    //   derivedPos = parentScale * localPos + parentPos                (position: NO parentOri!)
    //
    // These are fundamentally different! V1 still rotates position by parent orientation,
    // V2 does not. This cannot be fixed by adjusting the localPos formula alone because
    // extractBoneDerivedTransform returns stale data computed with the wrong cascade math.
    //
    // SOLUTION: Keep inheritOrientation=TRUE. Then V2 cascade matches V1 exactly:
    //   derivedOri = parentOri * localOri
    //   derivedPos = parentOri * (parentScale * localPos) + parentPos
    //
    // We set LOCAL (not derived) transforms:
    //   localOri = invParentOri * skelOri
    //   localPos = invParentOri * (skelPos - parentPos)  [parentScale=(1,1,1)]
    //
    // This is the SAME math as V1 applyRagdollStateToModel.
    // ============================================================================

    void PhysicsRagDollComponentV2::update(Ogre::Real dt, bool notSimulating)
    {
        if (this->rdState == PhysicsRagDollComponentV2::INACTIVE)
        {
            // No ragdoll at all in this state, only the single dynamic body from createDynamicBody().
            // Inactive is supposed to be plain PhysicsActiveComponent behaviour, so hand over completely.
            PhysicsActiveComponent::update(dt, notSimulating);
            return;
        }

        if (this->rdState == PhysicsRagDollComponentV2::ANIMATION)
        {
            // Walking, AI and contacts run on the ordinary dynamic body like in Inactive state. The kinematic rag bone hulls are
            // placed onto the animated bones afterwards, see applyModelStateToRagdoll().
            PhysicsActiveComponent::update(dt, notSimulating);
            if (true == activated->getBool() && false == notSimulating && nullptr != this->skeletonInstance)
            {
                this->applyModelStateToRagdoll();
            }
            return;
        }

        if (true == activated->getBool() && false == notSimulating)
        {
            if (this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING || this->rdState == PhysicsRagDollComponentV2::RAGDOLLING || this->rdState == PhysicsRagDollComponentV2::ANIMATION)
            {
                if (nullptr != this->skeletonInstance)
                {
                    if (this->rdState == PhysicsRagDollComponentV2::ANIMATION)
                    {
                        // Inverse direction: the animated bones drive the bodies.
                        // No renderDt anywhere in here: OgreNewt/Newton run their own timing, and
                        // deriving a velocity from a render frame delta only feeds the solver values
                        // from the wrong clock.
                        this->applyModelStateToRagdoll();
                    }
                    else
                    {
                        // Physics drives the bones.
                        this->applyRagdollStateToModel();
                    }
                }
            }

            if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING || this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING || this->rdState == PhysicsRagDollComponentV2::ANIMATION)
            {
                for (auto it = this->ragDataList.begin(); it != this->ragDataList.end(); ++it)
                {
                    (*it).ragBone->update(dt, notSimulating);
                }
            }
        }
    }

    // ============================================================================
    // actualizeValue
    // ============================================================================

    void PhysicsRagDollComponentV2::actualizeValue(Variant* attribute)
    {
        PhysicsActiveComponent::actualizeCommonValue(attribute);

        if (PhysicsRagDollComponentV2::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (PhysicsRagDollComponentV2::AttrBonesConfigFile() == attribute->getName())
        {
            this->setBoneConfigFile(attribute->getString());
        }
        else if (PhysicsRagDollComponentV2::AttrState() == attribute->getName())
        {
            this->setState(attribute->getListSelectedValue());
        }
    }

    // ============================================================================
    // writeXML
    // ============================================================================

    void PhysicsRagDollComponentV2::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        PhysicsActiveComponent::writeCommonProperties(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BoneConfigFile"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->boneConfigFile->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "State"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->state->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);
    }

    // ============================================================================
    // showDebugData / internalShowDebugData
    // ============================================================================

    void PhysicsRagDollComponentV2::showDebugData(void)
    {
        GameObjectComponent::showDebugData();
        // Attention: formerly only the flag was toggled, the hulls appeared at the next state change at the earliest (e.g. the death). A script
        // (showEnemyCollisionHulls in PrehistoricLax init.lua) or the editor switching it while the game runs saw nothing. Now at once while
        // simulating; internalShowDebugData shows the hulls of the current state (rag bones, or the single body when inactive).
        if (true == this->isSimulating)
        {
            this->internalShowDebugData(true);
        }
    }

    void PhysicsRagDollComponentV2::internalShowDebugData(bool activate)
    {
        if (false == this->ragDataList.empty())
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, activate]()
            {
                // ANIMATION state: the hull bodies only have a scene node while the debug collision is shown (see internalApplyState),
                // otherwise every placement of a hull would wait for the render thread.
                const bool animationHulls = (PhysicsRagDollComponentV2::ANIMATION == this->rdState);
                for (auto it = this->ragDataList.begin(); it != this->ragDataList.end(); ++it)
                {
                    if (true == animationHulls && true == activate && true == this->bShowDebugData)
                    {
                        (*it).ragBone->attachToNode();
                    }

                    if (true == activate)
                    {
                        (*it).ragBone->getBody()->showDebugCollision(false, this->bShowDebugData && activate);
                        if (nullptr != (*it).ragBone->getJointComponent())
                        {
                            (*it).ragBone->getJointComponent()->showDebugData();
                            (*it).ragBone->getJointComponent()->forceShowDebugData(this->bShowDebugData && activate);
                        }
                    }
                    else
                    {
                        (*it).ragBone->getBody()->showDebugCollision(false, false);
                        if (nullptr != (*it).ragBone->getJointComponent())
                        {
                            (*it).ragBone->getJointComponent()->showDebugData();
                            (*it).ragBone->getJointComponent()->forceShowDebugData(false);
                        }
                    }

                    if (true == animationHulls && (false == activate || false == this->bShowDebugData))
                    {
                        (*it).ragBone->detachFromNode();
                    }
                }

                // Attention: in the ANIMATION state the component keeps its own dynamic body (e.g. the box around the belly of the brachiosaurus)
                // besides the kinematic hulls of the bones. Formerly only the bone hulls were drawn, so the body looked as if it had no collision.
                if (true == animationHulls && nullptr != this->physicsBody)
                {
                    this->physicsBody->showDebugCollision(false, true == activate && true == this->bShowDebugData);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsRagDollComponentV2::internalShowDebugData");
        }
        else
        {
            if (nullptr != this->physicsBody)
            {
                NOWA::GraphicsModule::RenderCommand renderCommand = [this, activate]()
                {
                    if (true == activate)
                    {
                        this->physicsBody->showDebugCollision(false, this->bShowDebugData && activate);
                    }
                    else
                    {
                        this->physicsBody->showDebugCollision(false, false);
                    }
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsRagDollComponentV2::showDebugData");
            }
        }
    }

    // ============================================================================
    // internalApplyState
    // ============================================================================

    void PhysicsRagDollComponentV2::internalApplyState(void)
    {
        if (true == this->isSimulating)
        {
            // Bug: the dead player was thrown away and slid on and on, after a jump on dying he flew against the ceiling and stayed there.
            // The root rag body runs PhysicsActiveComponent::moveCallback, and the velocity the walking state (or the AI) had latched last
            // was still set: it drove the pelvis with up to 300 m/s2 to that velocity for the whole ragdoll time, the upward jump velocity
            // included. A ragdoll belongs to the physics alone, so the latch and a still pending velocity command are dropped here.
            // A knockback sent after setState (applyRequiredForceForJumpVelocity) works once, as meant.
            if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING || this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
            {
                this->requiredVelocityForForceCommand.pending.store(false);
                this->clearLatchedValues();
            }

            // Note: triggerevent must run on main thread, hence duplication of conditions, so that animation component gets immediately, if it can animate or not, this is important for ragdoll. Else bones will corrupt, if
            // animation is still running for a part of time, and ragdoll physics is applied.
            if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING)
            {
                boost::shared_ptr<EventDataGameObjectIsInRagDollingState> eventDataGameObjectIsInRagDollingState(new EventDataGameObjectIsInRagDollingState(this->gameObjectPtr->getId(), true));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataGameObjectIsInRagDollingState);
            }
            else if (this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
            {
                boost::shared_ptr<EventDataGameObjectIsInRagDollingState> eventDataGameObjectIsInRagDollingState(new EventDataGameObjectIsInRagDollingState(this->gameObjectPtr->getId(), false));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataGameObjectIsInRagDollingState);
            }
            else if (this->rdState == PhysicsRagDollComponentV2::INACTIVE)
            {
                boost::shared_ptr<EventDataGameObjectIsInRagDollingState> eventDataGameObjectIsInRagDollingState(new EventDataGameObjectIsInRagDollingState(this->gameObjectPtr->getId(), false));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataGameObjectIsInRagDollingState);
            }
            else if (this->rdState == PhysicsRagDollComponentV2::ANIMATION)
            {
                boost::shared_ptr<EventDataGameObjectIsInRagDollingState> eventDataGameObjectIsInRagDollingState(new EventDataGameObjectIsInRagDollingState(this->gameObjectPtr->getId(), false));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataGameObjectIsInRagDollingState);
            }

            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
#ifdef NOWA_RAGDOLL_TIMING_DIAG
                const auto diagStart = std::chrono::steady_clock::now();
                g_ragdollTimingDiag = RagdollTimingDiag();
                double diagDestroyMs = 0.0;
                double diagCreateMs = 0.0;
#endif
                // Same calls as before, only wrapped for the optional timing diagnostic
                auto destroyBodyTimed = [&]()
                {
#ifdef NOWA_RAGDOLL_TIMING_DIAG
                    const auto start = std::chrono::steady_clock::now();
#endif
                    this->destroyBody();
#ifdef NOWA_RAGDOLL_TIMING_DIAG
                    diagDestroyMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
#endif
                };
                auto createRagDollTimed = [&]()
                {
#ifdef NOWA_RAGDOLL_TIMING_DIAG
                    const auto start = std::chrono::steady_clock::now();
#endif
                    this->createRagDoll(this->partialRagdollBoneName);
#ifdef NOWA_RAGDOLL_TIMING_DIAG
                    diagCreateMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
#endif
                };

                // First deactivate debug data if set
                this->internalShowDebugData(false);

                if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING)
                {
                    // if (this->rdOldState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
                    {
                        this->initialPosition = this->gameObjectPtr->getSceneNode()->getPosition();
                        this->initialScale = this->gameObjectPtr->getSceneNode()->getScale();
                        this->initialOrientation = this->gameObjectPtr->getSceneNode()->getOrientation();
                    }

                    this->partialRagdollBoneName = "";
                    this->releaseConstraintDirection();
                    this->releaseConstraintAxis();
                    destroyBodyTimed();
                    createRagDollTimed();
                    this->startRagdolling();
                }
                else if (this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
                {
                    // See the Animation branch: only restore when a full ragdoll really ran, otherwise
                    // initialPosition may never have been filled by createRagDoll().
                    const bool ragdollWasActive = (this->rdOldState == PhysicsRagDollComponentV2::RAGDOLLING && false == this->ragDataList.empty());

                    this->endRagdolling();

                    if (true == ragdollWasActive)
                    {
                        this->gameObjectPtr->getSceneNode()->setPosition(this->initialPosition);
                        this->gameObjectPtr->getSceneNode()->setOrientation(this->initialOrientation);
                    }
                    else
                    {
                        this->initialPosition = this->gameObjectPtr->getSceneNode()->getPosition();
                        this->initialOrientation = this->gameObjectPtr->getSceneNode()->getOrientation();
                    }
                    this->initialScale = this->gameObjectPtr->getSceneNode()->getScale();

                    this->releaseConstraintDirection();
                    this->releaseConstraintAxis();
                    destroyBodyTimed();
                    createRagDollTimed();

                    this->startRagdolling();
                }
                else if (this->rdState == PhysicsRagDollComponentV2::INACTIVE)
                {
#ifdef NOWA_RAGDOLL_TIMING_DIAG
                    const auto diagInactiveStart = std::chrono::steady_clock::now();
#endif
                    createInactiveRagdoll();
#ifdef NOWA_RAGDOLL_TIMING_DIAG
                    g_ragdollTimingDiag.inactiveMs += ragdollDiagMs(diagInactiveStart);
#endif
                }
                else if (this->rdState == PhysicsRagDollComponentV2::ANIMATION)
                {
                    // The node must only be restored if a full ragdoll REALLY ran and therefore really
                    // displaced the node. rdOldState alone is not sufficient: switching the state
                    // attribute in the editor while the simulation is stopped records
                    // rdOldState = RAGDOLLING without ever calling createRagDoll(), so initialPosition
                    // is still its default ZERO and restoring from it would teleport the game object to
                    // the world origin. Existing rag bones are the reliable evidence, so ask before
                    // endRagdolling() deletes them.
                    const bool ragdollWasActive = (this->rdOldState == PhysicsRagDollComponentV2::RAGDOLLING && false == this->ragDataList.empty());

                    this->endRagdolling();

                    if (true == ragdollWasActive)
                    {
                        this->gameObjectPtr->getSceneNode()->setPosition(this->initialPosition);
                        this->gameObjectPtr->getSceneNode()->setOrientation(this->initialOrientation);
                    }
                    else
                    {
                        this->initialPosition = this->gameObjectPtr->getSceneNode()->getPosition();
                        this->initialOrientation = this->gameObjectPtr->getSceneNode()->getOrientation();
                    }
                    this->initialScale = this->gameObjectPtr->getSceneNode()->getScale();

                    // Attention: formerly the ordinary body was destroyed here and the rag bones became ordinary DYNAMIC bodies with all the
                    // ragdoll joints, which were teleported onto the bones every frame. Joints, ground contacts and the teleport fought each
                    // other: the hulls flew apart, the solver needed so long per step that the logic loop fell behind (the whole game ran in
                    // slow motion) and the game object had no body left to walk with.
                    // Now the game object keeps its ordinary dynamic body for walking (exactly like Inactive), and the rag bones get
                    // KINEMATIC hulls without joints, which only follow the animation (hits, pushing). Hulls and body share one self
                    // collision group, so they never collide with each other.
                    destroyBodyTimed();
                    this->createDynamicBody();
                    if (nullptr != this->physicsBody)
                    {
                        this->physicsBody->setSelfCollisionGroup(this->getAnimationCollisionGroup());
                    }

                    // ANIMATION state: build the SAME rag bone bodies as for ragdolling, but run the
                    // data flow in the opposite direction. The bones stay under animation control
                    // (no setManualBone, no startRagdolling) and applyModelStateToRagdoll() pushes the
                    // animated bone transforms into the bodies every render frame, so the collision
                    // hulls follow the animation and can push other physics objects around.
                    this->partialRagdollBoneName = "";
                    createRagDollTimed();

                    // Attention: the rag bone bodies get their scene nodes ONLY while the debug collision is shown (see
                    // internalShowDebugData). Nothing in ANIMATION state reads those nodes, but an attached node turns every
                    // setPositionOrientation of applyModelStateToRagdoll into a teleport of the node: OgreNewtModule's render callback
                    // then waits for the render thread (enqueueAndWait 'OgreNewtModule::teleportNode', about one rendered frame),
                    // per hull and per logic step. Four brachiosaurs with three hulls each = ~720 waits per second, the whole level
                    // (all enemies, the player) ran in slow motion (Level39, 2026-12-07).
                    // Body::showDebugCollision() needs the node, so it is attached for the debug view only.
                    if (true == this->bShowDebugData)
                    {
                        for (size_t j = 0; j < this->ragDataList.size(); j++)
                        {
                            this->ragDataList[j].ragBone->attachToNode();
                        }
                    }
                }

                this->internalShowDebugData(true);

#ifdef NOWA_RAGDOLL_TIMING_DIAG
                const double diagTotalMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - diagStart).count();
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[RAGDOLL-TIMING] '" + this->gameObjectPtr->getName() + "' state " + Ogre::StringConverter::toString(static_cast<int>(this->rdState)) + ": total=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(diagTotalMs)) +
                        "ms destroyBody=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(diagDestroyMs)) + "ms createRagDoll=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(diagCreateMs)) +
                        "ms rag bones=" + Ogre::StringConverter::toString(this->ragDataList.size()));
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[RAGDOLL-TIMING]   detail: xml=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(g_ragdollTimingDiag.xmlMs)) + "ms ragBones=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(g_ragdollTimingDiag.ragBonesMs)) +
                        "ms (hulls=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(g_ragdollTimingDiag.hullsMs)) + "ms) joints=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(g_ragdollTimingDiag.jointsMs)) +
                        "ms inactive=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(g_ragdollTimingDiag.inactiveMs)) + "ms (endRagdolling=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(g_ragdollTimingDiag.endRagdollMs)) +
                        "ms createDynamicBody=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(g_ragdollTimingDiag.dynamicBodyMs)) + "ms)");
#endif
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsRagDollComponentV2::internalApplyState");
        }
    }

    // ============================================================================
    // createInactiveRagdoll
    // ============================================================================

    unsigned int PhysicsRagDollComponentV2::getAnimationCollisionGroup(void) const
    {
        // Any group number unique per game object; 0 means "no group".
        return static_cast<unsigned int>(this->gameObjectPtr->getId() & 0x7FFFFFFF) | 1u;
    }

    void PhysicsRagDollComponentV2::createInactiveRagdoll()
    {
        /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2][DIAG] createInactiveRagdoll for '" + this->gameObjectPtr->getName() +
                                                                                "' rdState: " + Ogre::StringConverter::toString(static_cast<int>(this->rdState)) + " rdOldState: " + Ogre::StringConverter::toString(static_cast<int>(this->rdOldState)) +
                                                                                " ragDataListSize: " + Ogre::StringConverter::toString(this->ragDataList.size()) + " animationEnabled: " + Ogre::StringConverter::toString(this->animationEnabled));*/

        this->partialRagdollBoneName = "";

        // See internalApplyState(): the rag bones are the evidence that a full ragdoll really ran and
        // therefore really displaced the node. Ask before endRagdolling() deletes them.
        const bool ragdollWasActive = (this->rdOldState == PhysicsRagDollComponentV2::RAGDOLLING && false == this->ragDataList.empty());

        this->destroyBody();

#ifdef NOWA_RAGDOLL_TIMING_DIAG
        const auto diagEndStart = std::chrono::steady_clock::now();
#endif
        this->endRagdolling();
#ifdef NOWA_RAGDOLL_TIMING_DIAG
        g_ragdollTimingDiag.endRagdollMs += ragdollDiagMs(diagEndStart);
#endif
        this->releaseConstraintDirection();
        this->releaseConstraintAxis();

        if (true == ragdollWasActive)
        {
            this->gameObjectPtr->getSceneNode()->setPosition(this->initialPosition);
            this->gameObjectPtr->getSceneNode()->setOrientation(this->initialOrientation);
        }
        else
        {
            this->initialPosition = this->gameObjectPtr->getSceneNode()->getPosition();
            this->initialOrientation = this->gameObjectPtr->getSceneNode()->getOrientation();
        }
        this->initialScale = this->gameObjectPtr->getSceneNode()->getScale();

#ifdef NOWA_RAGDOLL_TIMING_DIAG
        const auto diagDynamicStart = std::chrono::steady_clock::now();
#endif
        this->createDynamicBody();
#ifdef NOWA_RAGDOLL_TIMING_DIAG
        g_ragdollTimingDiag.dynamicBodyMs += ragdollDiagMs(diagDynamicStart);
#endif

        // V2: Restore all bones to animation control
        // (endRagdolling already handles resetToPose and manual bone restoration)
    }

    // ============================================================================
    // setBoneConfigFile / getBoneConfigFile
    // ============================================================================

    void PhysicsRagDollComponentV2::setBoneConfigFile(const Ogre::String& boneConfigFile)
    {
        this->boneConfigFile->setValue(boneConfigFile);
    }

    Ogre::String PhysicsRagDollComponentV2::getBoneConfigFile(void) const
    {
        return this->boneConfigFile->getString();
    }

    // ============================================================================
    // setVelocity / getVelocity
    // ============================================================================

    void PhysicsRagDollComponentV2::setVelocity(const Ogre::Vector3& velocity)
    {
        if (true == this->isSimulating)
        {
            this->physicsBody->setVelocity(velocity);
        }
    }

    Ogre::Vector3 PhysicsRagDollComponentV2::getVelocity(void) const
    {
        if (true == this->isSimulating)
        {
            if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING)
            {
                return this->ragDataList[0].ragBone->getBody()->getVelocity();
            }
            else
            {
                if (nullptr != this->physicsBody)
                {
                    return this->physicsBody->getVelocity();
                }
            }
        }
        return Ogre::Vector3::ZERO;
    }

    // ============================================================================
    // setPosition / getPosition / translate
    // ============================================================================

    void PhysicsRagDollComponentV2::setPosition(Ogre::Real x, Ogre::Real y, Ogre::Real z)
    {
        this->setPosition(Ogre::Vector3(x, y, z));
    }

    void PhysicsRagDollComponentV2::setPosition(const Ogre::Vector3& position)
    {
        if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING)
        {
            if (false == this->isSimulating)
            {
                NOWA::GraphicsModule::getInstance()->updateNodePosition(this->gameObjectPtr->getSceneNode(), position);
            }
            else
            {
                PhysicsComponent::setPosition(position);
            }
        }
        else
        {
            PhysicsComponent::setPosition(position);
        }
    }

    void PhysicsRagDollComponentV2::translate(const Ogre::Vector3& relativePosition)
    {
        if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING)
        {
            if (false == this->isSimulating)
            {
                NOWA::GraphicsModule::getInstance()->updateNodePosition(this->gameObjectPtr->getSceneNode(), this->gameObjectPtr->getSceneNode()->getPosition() + relativePosition);
            }
        }
        else
        {
            PhysicsComponent::translate(relativePosition);
        }
    }

    Ogre::Vector3 PhysicsRagDollComponentV2::getPosition(void) const
    {
        if (false == this->isSimulating || nullptr == this->physicsBody)
        {
            return this->gameObjectPtr->getPosition();
        }
        else
        {
            return this->physicsBody->getPosition();
        }
    }

    // ============================================================================
    // setOrientation / getOrientation / rotate
    // ============================================================================

    void PhysicsRagDollComponentV2::setOrientation(const Ogre::Quaternion& orientation)
    {
        if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING || this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
        {
            if (false == this->isSimulating)
            {
                NOWA::GraphicsModule::getInstance()->updateNodeOrientation(this->gameObjectPtr->getSceneNode(), orientation);
            }
            else
            {
                PhysicsComponent::setOrientation(orientation);
            }
        }
        else
        {
            PhysicsComponent::setOrientation(orientation);
        }
    }

    void PhysicsRagDollComponentV2::rotate(const Ogre::Quaternion& relativeRotation)
    {
        if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING)
        {
            if (false == this->isSimulating)
            {
                NOWA::GraphicsModule::getInstance()->updateNodeOrientation(this->gameObjectPtr->getSceneNode(), this->gameObjectPtr->getSceneNode()->getOrientation() * relativeRotation);
            }
        }
        else
        {
            PhysicsComponent::rotate(relativeRotation);
        }
    }

    Ogre::Quaternion PhysicsRagDollComponentV2::getOrientation(void) const
    {
        if (false == this->isSimulating || nullptr == this->physicsBody)
        {
            return this->gameObjectPtr->getOrientation();
        }
        else
        {
            return this->physicsBody->getOrientation();
        }
    }

    // ============================================================================
    // setBoneRotation
    // ============================================================================

    void PhysicsRagDollComponentV2::setBoneRotation(const Ogre::String& boneName, const Ogre::Vector3& axis, Ogre::Real degree)
    {
        this->oldPartialRagdollBoneName = boneName;
        this->partialRagdollBoneName = boneName;
        this->rdOldState = this->rdState;
    }

    // ============================================================================
    // setInitialState
    // ============================================================================

    void PhysicsRagDollComponentV2::setInitialState(void)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            size_t offset = 0;
            if (this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
            {
                offset = 1;
            }

            for (auto it = this->ragDataList.cbegin() + offset; it != this->ragDataList.cend(); ++it)
            {
                it->ragBone->setInitialState();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsRagDollComponentV2::setInitialState");
    }

    // ============================================================================
    // setAnimationEnabled / isAnimationEnabled
    // ============================================================================

    void PhysicsRagDollComponentV2::setAnimationEnabled(bool animationEnabled)
    {
        this->animationEnabled = animationEnabled;

        size_t offset = 0;
        if (this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
        {
            offset = 1;
        }

        // With an empty list and offset 1, 'cbegin() + 1' points past the end and the
        // 'it != cend()' comparison never matches - the loop then walks off into invalid
        // memory.
        if (this->ragDataList.size() <= offset)
        {
            return;
        }

        for (auto it = this->ragDataList.cbegin() + offset; it != this->ragDataList.cend(); ++it)
        {
            // V2: use setManualBone instead of setManuallyControlled
            if (nullptr != this->skeletonInstance)
            {
                this->skeletonInstance->setManualBone(it->ragBone->getBone(), !animationEnabled);
            }
            it->ragBone->applyPose(Ogre::Vector3::ZERO);
        }
    }

    bool PhysicsRagDollComponentV2::isAnimationEnabled(void) const
    {
        return this->animationEnabled;
    }

    // ============================================================================
    // createRagDollFromXML - Parses the SAME .rag XML format as V1
    // ============================================================================

    bool PhysicsRagDollComponentV2::createRagDollFromXML(rapidxml::xml_node<>* rootXmlElement, const Ogre::String& boneName)
    {
        RagBone* parentRagBone = nullptr;

        // The state "Animation" takes the optional section 'AnimationBones', if the .rag has one. So one file holds both: the full death ragdoll
        // in 'Bones' (with joints) and only the kinematic hit zones that follow the animation (e.g. the tail of the ankylosaurus) in 'AnimationBones'.
        // Without the section the state "Animation" uses 'Bones' as before (Brachiosaurus.rag).
        rapidxml::xml_node<>* bonesXmlElement = nullptr;
        if (PhysicsRagDollComponentV2::ANIMATION == this->rdState)
        {
            bonesXmlElement = rootXmlElement->first_node("AnimationBones");
        }
        if (nullptr == bonesXmlElement)
        {
            bonesXmlElement = rootXmlElement->first_node("Bones");
        }
        if (nullptr == bonesXmlElement)
        {
            Ogre::LogManager::getSingleton().logMessage("[PhysicsRagDollComponentV2] Error: cannot find 'Bones' XML element in xml file: " + this->boneConfigFile->getString());
            return false;
        }

        bool partial = false;
        bool first = true;
        if (PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING == this->rdState)
        {
            partial = true;
        }

        Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();

        // CRITICAL: Ensure skeleton derived transforms are up-to-date before creating rag bones.
        // V2 Bone::_getLocalSpaceTransform() assumes caches are already updated (unlike V1's
        // _getDerivedPosition() which lazily recomputes). Without this, the RagBone constructor
        // gets stale/uninitialized position values, causing the ragdoll to explode.
        if (nullptr != this->skeletonInstance)
        {
            this->skeletonInstance->update();
        }

        rapidxml::xml_node<>* boneXmlElement = bonesXmlElement->first_node("Bone");
        while (nullptr != boneXmlElement)
        {
            // Check if there is a source, that points to a target for position correction
            if (auto* sourceAttr = boneXmlElement->first_attribute("Source"))
            {
                Ogre::String sourceBoneName = sourceAttr->value();
                if (false == boneName.empty())
                {
                    if (sourceBoneName != boneName)
                    {
                        boneXmlElement = boneXmlElement->next_sibling("Bone");
                        continue;
                    }
                }

                auto* targetAttr = boneXmlElement->first_attribute("Target");
                Ogre::String targetBoneName = targetAttr ? targetAttr->value() : "";

                auto* offsetAttr = boneXmlElement->first_attribute("Offset");
                Ogre::Vector3 offset = Ogre::Vector3::ZERO;
                if (offsetAttr)
                {
                    offset = Ogre::StringConverter::parseVector3(offsetAttr->value());
                }

                // V2: Use IdString for bone lookup
                Ogre::Bone* sourceBone = this->skeletonInstance->getBone(Ogre::IdString(sourceBoneName));
                Ogre::Bone* targetBone = this->skeletonInstance->getBone(Ogre::IdString(targetBoneName));
                this->boneCorrectionMap.emplace(sourceBone, std::make_pair(targetBone, offset));

                boneXmlElement = boneXmlElement->next_sibling("Bone");
                continue;
            }

            // Get bone size
            auto* sizeAttr = boneXmlElement->first_attribute("Size");
            if (nullptr == sizeAttr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2] Error: Size could not be loaded from XML for: " + this->gameObjectPtr->getName());
                return false;
            }
            Ogre::Vector3 size = Ogre::StringConverter::parseVector3(sizeAttr->value());

            // Get skeleton bone name
            auto* skeletonBoneAttr = boneXmlElement->first_attribute("SkeletonBone");
            Ogre::String skeletonBone = skeletonBoneAttr ? skeletonBoneAttr->value() : "";

            if (skeletonBone.empty() && (false == first || false == partial))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2] Error: Skeleton bone name could not be loaded from XML for: " + this->gameObjectPtr->getName());
                return false;
            }

            // V2: Get bone via IdString
            Ogre::Bone* bone = nullptr;
            if (false == skeletonBone.empty())
            {
                Ogre::IdString boneIdString(skeletonBone);
                if (!this->skeletonInstance->hasBone(boneIdString))
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2] Error: Skeleton bone name: " + skeletonBone + " not found for game object: " + this->gameObjectPtr->getName());
                    return false;
                }
                bone = this->skeletonInstance->getBone(boneIdString);
            }

            // The child bone decides the DIRECTION and LENGTH of the collision hull. By default the
            // child with the greatest distance is picked, which skips co-located twist bones. That
            // heuristic is wrong for bones that branch: for the pelvis the farthest child is the spine,
            // so the hull points UP towards the chest instead of spanning the hips - which is exactly
            // why the pelvis capsule ends up offset from the legs. An explicit ChildBone attribute
            // overrides the heuristic, e.g. ChildBone="Boy 1 L Thigh" for the pelvis.
            Ogre::Bone* childSkeletonBone = nullptr;

            if (auto* childBoneAttr = boneXmlElement->first_attribute("ChildBone"))
            {
                Ogre::String childBoneName = childBoneAttr->value();
                if (false == childBoneName.empty())
                {
                    Ogre::IdString childBoneIdString(childBoneName);
                    if (this->skeletonInstance->hasBone(childBoneIdString))
                    {
                        childSkeletonBone = this->skeletonInstance->getBone(childBoneIdString);
                    }
                    else
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                            "[PhysicsRagDollComponentV2] Warning: ChildBone: " + childBoneName + " not found for game object: " + this->gameObjectPtr->getName() + ", falling back to auto detection");
                    }
                }
            }

            // Pick the child bone with the greatest distance -- this skips twist bones
            // (which sit nearly at the same position as the parent) and finds the real
            // limb segment child regardless of child ordering in the skeleton.
            if (nullptr == childSkeletonBone && nullptr != bone)
            {
                Ogre::Vector3 boneSkelPos;
                Ogre::Quaternion boneSkelOri;
                PhysicsRagDollComponentV2::extractBoneDerivedTransform(bone, boneSkelPos, boneSkelOri);

                Ogre::Real bestDistSq = 1e-6f; // minimum threshold -- ignore co-located twist bones
                for (size_t ci = 0; ci < bone->getNumChildren(); ++ci)
                {
                    Ogre::Bone* candidate = static_cast<Ogre::Bone*>(bone->getChild(ci));
                    Ogre::Vector3 candidatePos;
                    Ogre::Quaternion candidateOri;
                    PhysicsRagDollComponentV2::extractBoneDerivedTransform(candidate, candidatePos, candidateOri);
                    Ogre::Real distSq = (candidatePos - boneSkelPos).squaredLength();
                    if (distSq > bestDistSq)
                    {
                        bestDistSq = distSq;
                        childSkeletonBone = candidate;
                    }
                }
            }

            // Compute collision hull offset automatically so the capsule starts at the
            // joint and extends along the bone segment, instead of straddling the joint.
            Ogre::Vector3 collisionOffset = Ogre::Vector3::ZERO;
            if (nullptr != childSkeletonBone && !(partial && parentRagBone == nullptr))
            {
                Ogre::Vector3 bonePos, childPos;
                Ogre::Quaternion boneOri, childOri;
                PhysicsRagDollComponentV2::extractBoneDerivedTransform(bone, bonePos, boneOri);
                PhysicsRagDollComponentV2::extractBoneDerivedTransform(childSkeletonBone, childPos, childOri);

                bonePos *= this->initialScale;
                bonePos = this->initialOrientation * bonePos;
                boneOri = this->initialOrientation * boneOri;
                bonePos += this->initialPosition;

                childPos *= this->initialScale;
                childPos = this->initialOrientation * childPos;
                childPos += this->initialPosition;

                // Half-vector from joint to child joint, expressed in body-local space
                Ogre::Vector3 worldHalf = (childPos - bonePos) * 0.5f;
                collisionOffset = boneOri.Inverse() * worldHalf;
            }

            // Get offset (joint anchor, not collision offset)
            Ogre::Vector3 offset = Ogre::Vector3::ZERO;
            if (auto* offsetAttr2 = boneXmlElement->first_attribute("Offset"))
            {
                offset = Ogre::StringConverter::parseVector3(offsetAttr2->value());
            }

            // CenterOnBone keeps the child bone for the hull DIRECTION and LENGTH, but places the hull
            // ON the bone instead of halfway between bone and child joint. That is what a pelvis or a
            // head needs: the automatic centering is right for limb segments, where the hull should
            // span from one joint to the next, but wrong for a bone that sits in the middle of the
            // volume it represents. Cancelling collisionOffset here (instead of not computing it) keeps
            // the capsule's automatic axis alignment intact.
            if (auto* centerAttr = boneXmlElement->first_attribute("CenterOnBone"))
            {
                if (true == Ogre::StringConverter::parseBool(centerAttr->value()))
                {
                    offset -= collisionOffset;
                }
            }

            // Get display name
            Ogre::String boneNameFromFile;
            auto* nameAttr = boneXmlElement->first_attribute("Name");
            Ogre::String strName = nameAttr ? nameAttr->value() : "";
            if (!strName.empty())
            {
                boneNameFromFile = strName;
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2] Error: Representation name could not be loaded from XML for: " + this->gameObjectPtr->getName());
                return false;
            }

            // Get category
            Ogre::String strCategory;
            if (auto* catAttr = boneXmlElement->first_attribute("Category"))
            {
                strCategory = catAttr->value();
            }

            // Get shape type
            auto* shapeAttr = boneXmlElement->first_attribute("Shape");
            Ogre::String strShape = shapeAttr ? shapeAttr->value() : "";
            PhysicsRagDollComponentV2::RagBone::BoneShape shape = PhysicsRagDollComponentV2::RagBone::BS_BOX;

            if (strShape == "Hull")
            {
                shape = PhysicsRagDollComponentV2::RagBone::BS_CONVEXHULL;
            }
            else if (strShape == "Box")
            {
                shape = PhysicsRagDollComponentV2::RagBone::BS_BOX;
            }
            else if (strShape == "Capsule")
            {
                shape = PhysicsRagDollComponentV2::RagBone::BS_CAPSULE;
            }
            else if (strShape == "Cylinder")
            {
                shape = PhysicsRagDollComponentV2::RagBone::BS_CYLINDER;
            }
            else if (strShape == "Cone")
            {
                shape = PhysicsRagDollComponentV2::RagBone::BS_CONE;
            }
            else if (strShape == "Ellipsoid")
            {
                shape = PhysicsRagDollComponentV2::RagBone::BS_ELLIPSOID;
            }

            // Get mass
            auto* massAttr = boneXmlElement->first_attribute("Mass");
            if (nullptr == massAttr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2] Error: Mass could not be loaded from XML for: " + this->gameObjectPtr->getName());
                return false;
            }
            Ogre::Real mass = Ogre::StringConverter::parseReal(massAttr->value());

            ///////////////////////////////////////////////////////////////////////////////

            // Pass childSkeletonBone into RagBone constructor
#ifdef NOWA_RAGDOLL_TIMING_DIAG
            const auto diagRagBoneStart = std::chrono::steady_clock::now();
#endif
            RagBone* currentRagBone = new RagBone(boneNameFromFile, this, parentRagBone, bone, item, constraintDirection->getVector3(), shape, size, mass, partial, collisionOffset, offset, strCategory);
#ifdef NOWA_RAGDOLL_TIMING_DIAG
            g_ragdollTimingDiag.ragBonesMs += ragdollDiagMs(diagRagBoneStart);
#endif

            PhysicsRagDollComponentV2::RagData ragData;
            ragData.ragBoneName = boneNameFromFile;
            ragData.ragBone = currentRagBone;
            this->ragDataList.emplace_back(ragData);

            boneXmlElement = boneXmlElement->next_sibling("Bone");
            parentRagBone = currentRagBone;

            first = false;
        }

        // ============================================================================
        // Parse Joints section (SAME format as V1)
        // ============================================================================

        // No joints in ANIMATION state: the kinematic hulls follow the bones, and the self collision group (see internalApplyState)
        // keeps the overlapping hulls (upper arm vs lower arm, thigh vs calf) from colliding with each other.
        if (PhysicsRagDollComponentV2::ANIMATION == this->rdState)
        {
            return true;
        }

        rapidxml::xml_node<>* jointsXmlElement = rootXmlElement->first_node("Joints");
        if (nullptr == jointsXmlElement)
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2] Error: cannot find 'Joints' XML element in xml file: " + this->boneConfigFile->getString());
            return false;
        }

        rapidxml::xml_node<>* jointXmlElement = jointsXmlElement->first_node("Joint");
        while (nullptr != jointXmlElement)
        {
            auto* childAttr = jointXmlElement->first_attribute("Child");
            Ogre::String ragBoneChildName = childAttr ? childAttr->value() : "";

            Ogre::String ragBoneParentName;
            if (auto* parentAttr = jointXmlElement->first_attribute("Parent"))
            {
                ragBoneParentName = parentAttr->value();
            }

            RagBone* childRagBone = this->getRagBone(ragBoneChildName);
            RagBone* parentRagBone2 = this->getRagBone(ragBoneParentName);

            if (nullptr == childRagBone)
            {
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2] Warning: There is no child rag bone name: " + ragBoneChildName + " specified for game object " + this->gameObjectPtr->getName());
            }

            Ogre::Real friction = -1.0f;
            if (auto* frictionAttr = jointXmlElement->first_attribute("Friction"))
            {
                friction = Ogre::StringConverter::parseReal(frictionAttr->value());
            }

            auto* typeAttr = jointXmlElement->first_attribute("Type");
            Ogre::String strJointType = typeAttr ? typeAttr->value() : "";
            PhysicsRagDollComponentV2::JointType jointType = PhysicsRagDollComponentV2::JT_BASE;
            Ogre::Vector3 pin = Ogre::Vector3::ZERO;

            if (strJointType == JointComponent::getStaticClassName())
            {
                jointType = PhysicsRagDollComponentV2::JT_BASE;
            }
            else if (strJointType == JointBallAndSocketComponent::getStaticClassName())
            {
                jointType = PhysicsRagDollComponentV2::JT_BALLSOCKET;
            }
            else if (strJointType == JointHingeComponent::getStaticClassName())
            {
                jointType = PhysicsRagDollComponentV2::JT_HINGE;
                auto* pinAttr = jointXmlElement->first_attribute("Pin");
                if (pinAttr)
                {
                    pin = Ogre::StringConverter::parseVector3(pinAttr->value());
                }
                else
                {
                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL,
                        "[PhysicsRagDollComponentV2] Error: Pin for hinge joint is missing in " + this->boneConfigFile->getString() + " for bone: '" + childRagBone->getName() + "' for game object " + this->gameObjectPtr->getName());
                    return false;
                }
            }
            else if (strJointType == JointUniversalComponent::getStaticClassName())
            {
                jointType = PhysicsRagDollComponentV2::JT_DOUBLE_HINGE;
                if (auto* pinAttr = jointXmlElement->first_attribute("Pin"))
                {
                    pin = Ogre::StringConverter::parseVector3(pinAttr->value());
                }
            }
            else if (strJointType == JointHingeActuatorComponent::getStaticClassName())
            {
                jointType = PhysicsRagDollComponentV2::JT_HINGE_ACTUATOR;
                auto* pinAttr = jointXmlElement->first_attribute("Pin");
                if (pinAttr)
                {
                    pin = Ogre::StringConverter::parseVector3(pinAttr->value());
                }
                else
                {
                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL,
                        "[PhysicsRagDollComponentV2] Error: Pin for hinge actuator joint is missing in " + this->boneConfigFile->getString() + " for bone: '" + childRagBone->getName() + "' for game object " + this->gameObjectPtr->getName());
                    return false;
                }
            }
            else if (strJointType == JointUniversalActuatorComponent::getStaticClassName())
            {
                jointType = PhysicsRagDollComponentV2::JT_DOUBLE_HINGE_ACTUATOR;
                auto* pinAttr = jointXmlElement->first_attribute("Pin");
                if (pinAttr)
                {
                    pin = Ogre::StringConverter::parseVector3(pinAttr->value());
                }
                else
                {
                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL,
                        "[PhysicsRagDollComponentV2] Error: Pin for universal actuator joint is missing in " + this->boneConfigFile->getString() + " for bone: '" + childRagBone->getName() + "' for game object " + this->gameObjectPtr->getName());
                    return false;
                }
            }
            else if (strJointType == JointKinematicComponent::getStaticClassName())
            {
                jointType = PhysicsRagDollComponentV2::JT_KINEMATIC;
            }

            Ogre::Degree minTwistAngle = Ogre::Degree(0.0f);
            Ogre::Degree maxTwistAngle = Ogre::Degree(0.0f);

            if (auto* minTwistAttr = jointXmlElement->first_attribute("MinTwistAngle"))
            {
                minTwistAngle = Ogre::Degree(Ogre::StringConverter::parseReal(minTwistAttr->value()));
            }
            if (auto* maxTwistAttr = jointXmlElement->first_attribute("MaxTwistAngle"))
            {
                maxTwistAngle = Ogre::Degree(Ogre::StringConverter::parseReal(maxTwistAttr->value()));
            }

            Ogre::Degree minTwistAngle2 = Ogre::Degree(0.0f);
            Ogre::Degree maxTwistAngle2 = Ogre::Degree(0.0f);
            Ogre::Degree maxConeAngle = Ogre::Degree(0.0f);

            if (auto* maxConeAttr = jointXmlElement->first_attribute("MaxConeAngle"))
            {
                maxConeAngle = Ogre::Degree(Ogre::StringConverter::parseReal(maxConeAttr->value()));
            }
            if (auto* minTwist2Attr = jointXmlElement->first_attribute("MinTwistAngle2"))
            {
                minTwistAngle2 = Ogre::Degree(Ogre::StringConverter::parseReal(minTwist2Attr->value()));
            }
            if (auto* maxTwist2Attr = jointXmlElement->first_attribute("MaxTwistAngle2"))
            {
                maxTwistAngle2 = Ogre::Degree(Ogre::StringConverter::parseReal(maxTwist2Attr->value()));
            }

            if (!(jointXmlElement->first_attribute("Child")) || !*(jointXmlElement->first_attribute("Child")->value()))
            {
                Ogre::LogManager::getSingleton().logMessage("[PhysicsRagDollComponentV2] Error: Cannot find 'Child' XML element in xml file: " + this->boneConfigFile->getString());
                return false;
            }

            bool useSpring = false;
            if (auto* springAttr = jointXmlElement->first_attribute("Spring"))
            {
                useSpring = Ogre::StringConverter::parseBool(springAttr->value());
            }

            Ogre::Vector3 jointOffset = Ogre::Vector3::ZERO;
            if (auto* offsetAttr3 = jointXmlElement->first_attribute("Offset"))
            {
                jointOffset = Ogre::StringConverter::parseVector3(offsetAttr3->value());
            }

            if (nullptr != childRagBone)
            {
#ifdef NOWA_RAGDOLL_TIMING_DIAG
                const auto diagJointStart = std::chrono::steady_clock::now();
#endif
                this->joinBones(jointType, childRagBone, parentRagBone2, pin, minTwistAngle, maxTwistAngle, maxConeAngle, minTwistAngle2, maxTwistAngle2, friction, useSpring, jointOffset);
#ifdef NOWA_RAGDOLL_TIMING_DIAG
                g_ragdollTimingDiag.jointsMs += ragdollDiagMs(diagJointStart);
#endif
            }
            jointXmlElement = jointXmlElement->next_sibling("Joint");
        }

        return true;
    }

    // ============================================================================
    // joinBones - Identical logic to V1
    // ============================================================================

    void PhysicsRagDollComponentV2::joinBones(PhysicsRagDollComponentV2::JointType type, RagBone* childRagBone, RagBone* parentRagBone, const Ogre::Vector3& pin, const Ogre::Degree& minTwistAngle, const Ogre::Degree& maxTwistAngle,
        const Ogre::Degree& maxConeAngle, const Ogre::Degree& minTwistAngle2, const Ogre::Degree& maxTwistAngle2, Ogre::Real friction, bool useSpring, const Ogre::Vector3& offset)
    {
        // Constraint stiffness for ALL ragdoll joints. NOTE: this currently has NO effect - the value
        // only reaches the joint through JointComponent::applyStiffness(), and that call is commented
        // out in every createJoint() in JointComponents.cpp. setStiffness() therefore just sets a
        // variant. Kept here so the value is in one place if applyStiffness() is ever enabled again.
        const Ogre::Real ragDollJointStiffness = 0.9f;

        JointCompPtr parentJointCompPtr;
        JointCompPtr childJointCompPtr;

        if (nullptr == parentRagBone)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2]: Error: Cannot joint bones, because the corresponding rag bone is null for game object: " + this->gameObjectPtr->getName());
            return;
        }

        if (type != PhysicsRagDollComponentV2::JT_KINEMATIC)
        {
            if (nullptr == parentRagBone->getJointComponent())
            {
                parentJointCompPtr = boost::dynamic_pointer_cast<JointComponent>(parentRagBone->createJointComponent(JointComponent::getStaticClassName()));
                parentJointCompPtr->setBody(parentRagBone->getBody());
                AppStateManager::getSingletonPtr()->getGameObjectController()->addJointComponent(parentJointCompPtr);
            }
            else
            {
                parentJointCompPtr = parentRagBone->getJointComponent();
            }
        }

        switch (type)
        {
        case PhysicsRagDollComponentV2::JT_BASE:
        {
            JointCompPtr tempChildCompPtr = boost::dynamic_pointer_cast<JointComponent>(childRagBone->createJointComponent(JointBallAndSocketComponent::getStaticClassName()));

            tempChildCompPtr->setBodyMassScale(Ogre::Vector2(0.1f, 1.0f));
            tempChildCompPtr->setBody(childRagBone->getBody());
            tempChildCompPtr->setStiffness(ragDollJointStiffness);
            tempChildCompPtr->setPredecessorId(parentJointCompPtr->getId());
            tempChildCompPtr->connectPredecessorCompPtr(parentJointCompPtr);
            tempChildCompPtr->setJointRecursiveCollisionEnabled(false);

            childJointCompPtr = tempChildCompPtr;
            AppStateManager::getSingletonPtr()->getGameObjectController()->addJointComponent(tempChildCompPtr);
        }
        break;
        case PhysicsRagDollComponentV2::JT_BALLSOCKET:
        {
            JointBallAndSocketCompPtr tempChildCompPtr = boost::dynamic_pointer_cast<JointBallAndSocketComponent>(childRagBone->createJointComponent(JointBallAndSocketComponent::getStaticClassName()));

            tempChildCompPtr->setBodyMassScale(Ogre::Vector2(0.1f, 1.0f));
            tempChildCompPtr->setBody(childRagBone->getBody());
            tempChildCompPtr->setAnchorPosition(offset);
            tempChildCompPtr->setStiffness(ragDollJointStiffness);
            tempChildCompPtr->setPredecessorId(parentJointCompPtr->getId());
            tempChildCompPtr->connectPredecessorCompPtr(parentJointCompPtr);

            tempChildCompPtr->setConeLimitsEnabled(true);
            tempChildCompPtr->setTwistLimitsEnabled(true);
            tempChildCompPtr->setMinMaxConeAngleLimit(minTwistAngle, maxTwistAngle, maxConeAngle);

            // Set before createJoint() so the joint is built with the right collision state instead of
            // being corrected afterwards. Both orders work - setJointRecursiveCollisionEnabled() also
            // applies to a live joint - this is just the cleaner sequence.
            tempChildCompPtr->setJointRecursiveCollisionEnabled(false);

            tempChildCompPtr->createJoint();

            if (-1.0f != friction)
            {
                tempChildCompPtr->setConeFriction(friction);
                tempChildCompPtr->setTwistFriction(friction);
            }

            childJointCompPtr = tempChildCompPtr;
            AppStateManager::getSingletonPtr()->getGameObjectController()->addJointComponent(tempChildCompPtr);
        }
        break;
        case PhysicsRagDollComponentV2::JT_HINGE:
        {
            JointHingeCompPtr tempChildCompPtr = boost::dynamic_pointer_cast<JointHingeComponent>(childRagBone->createJointComponent(JointHingeComponent::getStaticClassName()));

            tempChildCompPtr->setBodyMassScale(Ogre::Vector2(0.1f, 1.0f));
            tempChildCompPtr->setBody(childRagBone->getBody());
            tempChildCompPtr->setAnchorPosition(offset);
            tempChildCompPtr->setStiffness(ragDollJointStiffness);
            tempChildCompPtr->setPredecessorId(parentJointCompPtr->getId());
            tempChildCompPtr->connectPredecessorCompPtr(parentJointCompPtr);

            tempChildCompPtr->setPin(pin);

            tempChildCompPtr->setLimitsEnabled(true);
            tempChildCompPtr->setMinMaxAngleLimit(minTwistAngle, maxTwistAngle);
            tempChildCompPtr->setStiffness(ragDollJointStiffness);
            // tempChildCompPtr->setSpring(useSpring);
            // tempChildCompPtr->setMinMaxConeAngleLimit(minTwistAngle, maxTwistAngle, maxConeAngle);
            // Set before createJoint(), see the ball and socket case.
            tempChildCompPtr->setJointRecursiveCollisionEnabled(false);

            tempChildCompPtr->createJoint();

            if (-1.0f != friction)
            {
                tempChildCompPtr->setFriction(friction);
            }

            childJointCompPtr = tempChildCompPtr;
            AppStateManager::getSingletonPtr()->getGameObjectController()->addJointComponent(tempChildCompPtr);
        }
        break;
        case PhysicsRagDollComponentV2::JT_HINGE_ACTUATOR:
        {
            JointHingeActuatorCompPtr tempChildCompPtr = boost::dynamic_pointer_cast<JointHingeActuatorComponent>(childRagBone->createJointComponent(JointHingeActuatorComponent::getStaticClassName()));

            tempChildCompPtr->setBodyMassScale(Ogre::Vector2(0.1f, 1.0f));
            tempChildCompPtr->setBody(childRagBone->getBody());
            tempChildCompPtr->setAnchorPosition(offset);
            tempChildCompPtr->setStiffness(ragDollJointStiffness);
            tempChildCompPtr->setPredecessorId(parentJointCompPtr->getId());
            tempChildCompPtr->connectPredecessorCompPtr(parentJointCompPtr);

            tempChildCompPtr->setPin(pin);

            tempChildCompPtr->setMinAngleLimit(minTwistAngle);
            tempChildCompPtr->setMaxAngleLimit(maxTwistAngle);

            // Set before createJoint(), see the ball and socket case.
            tempChildCompPtr->setJointRecursiveCollisionEnabled(false);

            tempChildCompPtr->createJoint();

            childJointCompPtr = tempChildCompPtr;
            AppStateManager::getSingletonPtr()->getGameObjectController()->addJointComponent(tempChildCompPtr);
        }
        break;
        case PhysicsRagDollComponentV2::JT_DOUBLE_HINGE:
        {
            JointUniversalCompPtr tempChildCompPtr = boost::dynamic_pointer_cast<JointUniversalComponent>(childRagBone->createJointComponent(JointUniversalComponent::getStaticClassName()));

            tempChildCompPtr->setBodyMassScale(Ogre::Vector2(0.1f, 1.0f));
            tempChildCompPtr->setBody(childRagBone->getBody());
            tempChildCompPtr->setAnchorPosition(offset);
            tempChildCompPtr->setStiffness(ragDollJointStiffness);
            tempChildCompPtr->setPredecessorId(parentJointCompPtr->getId());
            tempChildCompPtr->connectPredecessorCompPtr(parentJointCompPtr);

            // A universal joint MUST have a pin. JointUniversalComponent::createJoint() only rotates the
            // pin into world space when it is non-zero, so a missing Pin attribute in the .rag produces
            // OgreNewt::Universal(..., Vector3::ZERO) - a degenerate joint frame, which is why such
            // joints behaved as if they had no angular limits at all. The pin is expressed in CHILD
            // BONE LOCAL space, because createJoint() multiplies it by the child body's orientation.
            Ogre::Vector3 universalPin = pin;
            if (Ogre::Vector3::ZERO == universalPin)
            {
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2] Error: Pin for universal joint is missing in " + this->boneConfigFile->getString() + " for bone: '" + childRagBone->getName() +
                                                                                    "' for game object " + this->gameObjectPtr->getName() + ". Falling back to 0 0 1, the joint limits will not behave as configured.");
                universalPin = Ogre::Vector3::UNIT_Z;
            }
            tempChildCompPtr->setPin(universalPin);

            // Axis 0 is the pin, axis 1 is perpendicular to it. MinTwistAngle/MaxTwistAngle therefore
            // belong to limit 0 and MinTwistAngle2/MaxTwistAngle2 to limit 1 - they used to be wired
            // crosswise, so the two ranges from the .rag ended up on the opposite axes.
            tempChildCompPtr->setLimits0Enabled(true);
            tempChildCompPtr->setMinMaxAngleLimit0(minTwistAngle, maxTwistAngle);
            tempChildCompPtr->setLimits1Enabled(true);
            tempChildCompPtr->setMinMaxAngleLimit1(minTwistAngle2, maxTwistAngle2);
            tempChildCompPtr->setSpring0(useSpring, 1024.0f, 512.0f, 0.9f);
            tempChildCompPtr->setSpring1(useSpring, 1024.0f, 512.0f, 0.9f);
            // Set before createJoint(), see the ball and socket case.
            tempChildCompPtr->setJointRecursiveCollisionEnabled(false);

            tempChildCompPtr->createJoint();
            if (-1.0f != friction)
            {
                tempChildCompPtr->setFriction0(friction);
                tempChildCompPtr->setFriction1(friction);
            }

            childJointCompPtr = tempChildCompPtr;
            AppStateManager::getSingletonPtr()->getGameObjectController()->addJointComponent(tempChildCompPtr);
        }
        break;
        case PhysicsRagDollComponentV2::JT_DOUBLE_HINGE_ACTUATOR:
        {
            JointUniversalActuatorCompPtr tempChildCompPtr = boost::dynamic_pointer_cast<JointUniversalActuatorComponent>(childRagBone->createJointComponent(JointUniversalActuatorComponent::getStaticClassName()));

            tempChildCompPtr->setBodyMassScale(Ogre::Vector2(0.1f, 1.0f));
            tempChildCompPtr->setBody(childRagBone->getBody());
            tempChildCompPtr->setAnchorPosition(offset);
            tempChildCompPtr->setStiffness(ragDollJointStiffness);
            tempChildCompPtr->setPredecessorId(parentJointCompPtr->getId());
            tempChildCompPtr->connectPredecessorCompPtr(parentJointCompPtr);

            tempChildCompPtr->setMinAngleLimit0(minTwistAngle);
            tempChildCompPtr->setMaxAngleLimit0(maxTwistAngle);
            tempChildCompPtr->setMinAngleLimit0(minTwistAngle2);
            tempChildCompPtr->setMaxAngleLimit0(maxTwistAngle2);
            tempChildCompPtr->setJointRecursiveCollisionEnabled(false);

            childJointCompPtr = tempChildCompPtr;
            AppStateManager::getSingletonPtr()->getGameObjectController()->addJointComponent(tempChildCompPtr);
        }
        break;
        case PhysicsRagDollComponentV2::JT_KINEMATIC:
        {
            JointKinematicCompPtr tempChildCompPtr = boost::dynamic_pointer_cast<JointKinematicComponent>(childRagBone->createJointComponent(JointKinematicComponent::getStaticClassName()));

            tempChildCompPtr->setMaxLinearAngleFriction(10.0f, 1000.0f);

            childJointCompPtr = tempChildCompPtr;
            AppStateManager::getSingletonPtr()->getGameObjectController()->addJointComponent(tempChildCompPtr);
        }
        break;
        }

        if (nullptr != childJointCompPtr)
        {
            if (nullptr != parentRagBone)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsRagDollComponentV2]: Name: " + this->gameObjectPtr->getName() +
                                                                                       " child, joint pos: " + Ogre::StringConverter::toString(childJointCompPtr->getBody()->getPosition()) +
                                                                                       " child, joint ori: " + Ogre::StringConverter::toString(childJointCompPtr->getBody()->getOrientation()) + " between child: " + childRagBone->getName() +
                                                                                       " and parent: " + parentRagBone->getName() + ", joint pos: " + Ogre::StringConverter::toString(parentJointCompPtr->getBody()->getPosition()) +
                                                                                       ", joint ori: " + Ogre::StringConverter::toString(parentJointCompPtr->getBody()->getOrientation()) + ", joint pin: " + Ogre::StringConverter::toString(pin));
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsRagDollComponentV2]: Name: " + this->gameObjectPtr->getName() +
                                                                                       " child joint pos: " + Ogre::StringConverter::toString(childJointCompPtr->getJointPosition()) + " between child: " + childRagBone->getName() +
                                                                                       ", joint pin: " + Ogre::StringConverter::toString(pin));
            }
        }
    }

    // ============================================================================
    // inheritVelOmega
    // ============================================================================

    void PhysicsRagDollComponentV2::inheritVelOmega(Ogre::Vector3 vel, Ogre::Vector3 omega)
    {
        Ogre::Vector3 mainpos = this->gameObjectPtr->getSceneNode()->_getDerivedPosition();

        size_t offset = 0;
        if (this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
        {
            offset = 1;
        }

        for (auto it = this->ragDataList.cbegin() + offset; it != this->ragDataList.cend(); ++it)
        {
            Ogre::Vector3 pos;
            Ogre::Quaternion orient;

            it->ragBone->getBody()->getPositionOrientation(pos, orient);
            it->ragBone->getBody()->setVelocity(vel + omega.crossProduct(pos - mainpos));
        }
    }

    // ============================================================================
    // setState / getState
    // ============================================================================

    void PhysicsRagDollComponentV2::setState(const Ogre::String& state)
    {
        this->state->setListSelectedValue(state);

        this->rdOldState = this->rdState;

        if (state == "Inactive")
        {
            this->resetForce();
            // Leaving any ragdoll state must explicitly release manual-bone control.
            // This is also required when the state is already Inactive because a
            // previous simulation may have left the bones manually controlled.
            this->rdState = PhysicsRagDollComponentV2::INACTIVE;
            this->setAnimationEnabled(true);

            // Bug: this used to 'return', which skipped internalApplyState() at the very
            // bottom of this function - and with it createInactiveRagdoll(). disconnect()
            // sets rdOldState to INACTIVE, so on the SECOND connect() this condition was
            // always true: the state transition never ran, the skeleton stayed in whatever
            // endRagdolling() had left behind, and the character was stuck in its bind pose.
            // Only the redundant event is skipped now.
            // Attention: clone() sets the state before setOwner, gameObjectPtr is still null then (crash in getId when cloning a brachiosaurus).
            if (this->rdOldState != PhysicsRagDollComponentV2::INACTIVE && nullptr != this->gameObjectPtr)
            {
                boost::shared_ptr<EventDataGameObjectIsInRagDollingState> eventDataGameObjectIsInRagDollingState(new EventDataGameObjectIsInRagDollingState(this->gameObjectPtr->getId(), false));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataGameObjectIsInRagDollingState);
            }
        }
        else if (state == "Animation")
        {
            this->resetForce();
            // Animation mode owns every bone again; do not rely on the old state
            // because manual-bone flags survive a simulation stop.
            this->rdState = PhysicsRagDollComponentV2::ANIMATION;
            this->setAnimationEnabled(true);

            // Same as above: only the event is conditional, not the state transition.
            // Attention: clone() sets the state before setOwner, gameObjectPtr is still null then (crash in getId when cloning a brachiosaurus).
            if (this->rdOldState != PhysicsRagDollComponentV2::ANIMATION && nullptr != this->gameObjectPtr)
            {
                boost::shared_ptr<EventDataGameObjectIsInRagDollingState> eventDataGameObjectIsInRagDollingState(new EventDataGameObjectIsInRagDollingState(this->gameObjectPtr->getId(), false));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataGameObjectIsInRagDollingState);
            }
        }
        else if (state == "Ragdolling")
        {
            if (nullptr == this->gameObjectPtr)
            {
                return;
            }

            this->resetForce();

            if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING)
            {
                return;
            }
            this->rdState = PhysicsRagDollComponentV2::RAGDOLLING;
            this->setAnimationEnabled(false);
            boost::shared_ptr<EventDataGameObjectIsInRagDollingState> eventDataGameObjectIsInRagDollingState(new EventDataGameObjectIsInRagDollingState(this->gameObjectPtr->getId(), true));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataGameObjectIsInRagDollingState);
        }
        else if (state == "PartialRagdolling")
        {
            this->resetForce();

            if (this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING && this->oldPartialRagdollBoneName == this->partialRagdollBoneName)
            {
                return;
            }
            this->rdState = PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING;
            // Partial ragdolling intentionally keeps its ragdoll bones under
            // physics/manual control; the root bone remains animation-driven.
            this->setAnimationEnabled(false);

            if (nullptr != this->gameObjectPtr)
            {
                boost::shared_ptr<EventDataGameObjectIsInRagDollingState> eventDataGameObjectIsInRagDollingState(new EventDataGameObjectIsInRagDollingState(this->gameObjectPtr->getId(), false));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataGameObjectIsInRagDollingState);
            }
        }

        if (true == this->isSimulating)
        {
            this->internalApplyState();
        }
    }

    Ogre::String PhysicsRagDollComponentV2::getState(void) const
    {
        return this->state->getListSelectedValue();
    }

    // ============================================================================
    // getBody
    // ============================================================================

    OgreNewt::Body* PhysicsRagDollComponentV2::getBody(void) const
    {
        return this->physicsBody;
    }

    // ============================================================================
    // getRagDataList / getRagBone
    // ============================================================================

    const std::vector<PhysicsRagDollComponentV2::RagData>& PhysicsRagDollComponentV2::getRagDataList(void)
    {
        return this->ragDataList;
    }

    PhysicsRagDollComponentV2::RagBone* PhysicsRagDollComponentV2::getRagBone(const Ogre::String& name)
    {
        if (true == name.empty())
        {
            return nullptr;
        }
        for (auto it = this->ragDataList.cbegin(); it != this->ragDataList.cend(); ++it)
        {
            if (name == it->ragBoneName)
            {
                return it->ragBone;
            }
        }
        return nullptr;
    }

    // ============================================================================
    // applyModelStateToRagdoll
    // ============================================================================

    void PhysicsRagDollComponentV2::applyModelStateToRagdoll(void)
    {
        if (true == this->ragDataList.empty())
        {
            return;
        }

        const auto node = this->gameObjectPtr->getSceneNode();
        Ogre::Vector3 nodePos = node->_getDerivedPosition();
        Ogre::Quaternion nodeOri = node->_getDerivedOrientation();
        Ogre::Vector3 nodeScale = node->_getDerivedScale();

        const bool animationDriven = (this->rdState == PhysicsRagDollComponentV2::ANIMATION);

        size_t i = 0;

        if (this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
        {
            i = 1;
        }

        for (; i < this->ragDataList.size(); i++)
        {
            auto ragBone = this->ragDataList[i].ragBone;
            if (nullptr == ragBone || nullptr == ragBone->getBody() || nullptr == ragBone->getBone())
            {
                continue;
            }

            // Compute bone's current world position/orientation from the skeleton animation.
            // V2: extractBoneDerivedTransform gives skeleton-space (equivalent of V1's _getDerivedPosition/Orientation)
            Ogre::Vector3 boneSkelPos;
            Ogre::Quaternion boneSkelOri;
            PhysicsRagDollComponentV2::extractBoneDerivedTransform(ragBone->getBone(), boneSkelPos, boneSkelOri);

            Ogre::Vector3 boneWorldPos = nodePos + nodeOri * (nodeScale * boneSkelPos);
            Ogre::Quaternion boneWorldOri = nodeOri * boneSkelOri;

            if (true == animationDriven)
            {
                // Kinematic hull: the solver gets the velocity of this move, else the hull would only teleport and could not push anything.
                OgreNewt::Body* hullBody = ragBone->getBody();
                Ogre::Vector3 velocity = (boneWorldPos - hullBody->getPosition()) * this->ogreNewt->getDesiredFps();
                // A teleport (spawn, respawn, setPosition) must not fire the hull through the level
                if (true == velocity.isNaN() || velocity.squaredLength() > 50.0f * 50.0f)
                {
                    velocity = Ogre::Vector3::ZERO;
                }
                hullBody->setVelocity(velocity);
                hullBody->setOmega(Ogre::Vector3::ZERO);
                // Attention: setPositionOrientation, not setKinematicPositionOrientation: the hull has no scene node (m_node is null, only
                // attached for the debug view, see internalApplyState) and setKinematicPositionOrientation dereferences it (Node::isStatic
                // crash). Without a node this does not wait for the render thread.
                hullBody->setPositionOrientation(boneWorldPos, boneWorldOri);
            }
            else
            {
                ragBone->getBody()->setPositionOrientation(boneWorldPos, boneWorldOri);
            }
        }

        if (false == animationDriven)
        {
            // Set constraint axis for root body
            this->setConstraintAxis(this->constraintAxis->getVector3());

            if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING)
            {
                this->releaseConstraintAxisPin();
            }
            else if (this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
            {
                this->setConstraintDirection(this->constraintDirection->getVector3());
            }
        }
    }

    // ============================================================================
    // applyRagdollStateToModel
    //
    // With inheritOrientation=TRUE (same as bind pose default), the V2 cascade is:
    //   derivedOri = parentDerivedOri * localOri
    //   derivedPos = parentDerivedOri * (parentDerivedScale * localPos) + parentDerivedPos
    //
    // Identical to V1's OldNode::updateFromParentImpl (with inheritOri=true).
    //
    // We want derivedOri = skelOri and derivedPos = skelPos:
    //   localOri = invParentDerivedOri * skelOri
    //   localPos = invParentDerivedOri * (skelPos - parentDerivedPos)
    //   (parentDerivedScale = (1,1,1) for bones, no division needed)
    //
    // FIX (full ragdolling only): the game object scene node is now driven from the
    // ROOT body here, with the root bone's skeleton space transform compensated out.
    // The root body carries the BONE transform (pelvis), not the object transform.
    // Simply syncing the node to the root body (via attachNode, or via the old
    // setPosition/setOrientation calls in the RagBone constructor) rotated and shifted
    // the whole model by the bone axis convention (e.g. quaternion 0.5 0.5 0.5 0.5 =
    // 120 degrees around 1 1 1), which then poisoned every world -> skeleton space
    // conversion below. That was the tearing/flicker seen when connect() was called.
    // ============================================================================

    void PhysicsRagDollComponentV2::applyRagdollStateToModel(void)
    {
        // This function writes the game object node, so it must never run after the simulation has
        // been stopped, else it would undo the node restore done in disconnect().
        if (false == this->isSimulating)
        {
            return;
        }

        if (true == this->ragDataList.empty())
        {
            return;
        }

        // ragDataList[0] = Hips. Master is never in ragDataList.
        size_t i = 0;
        if (this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
        {
            i = 1;
        }

        // Reference frame for the bone conversion below.
        //
        // The node is driven by the ROOT body through attachToNode() - but OgreNewt feeds it the
        // INTERPOLATED transform (Body::updateNode: m_prevPosit + velocity * interpolatParam, and a
        // Slerp for the rotation), while getPosition()/getOrientation() on the bodies return the RAW
        // current transform. Reading the node here and mixing it with raw body transforms produces a
        // small per-frame error in every bone - the root bone no longer resolves to exact identity -
        // and that error is what shows up as jitter. Body::updateNode() warns about reading the
        // SceneNode for the same reason: the render thread may be writing its SIMD data concurrently.
        //
        // So take the reference straight from the ROOT BODY instead. Node and root body describe the
        // same transform (up to that interpolation), so the result is identical when they are in sync
        // and immune to the offset when they are not.
        const auto node = this->gameObjectPtr->getSceneNode();

        Ogre::Quaternion nodeOri = node->_getDerivedOrientation();
        Ogre::Vector3 nodePos = node->_getDerivedPosition();
        Ogre::Vector3 nodeScale = node->_getDerivedScale();

        if (this->rdState == PhysicsRagDollComponentV2::RAGDOLLING && nullptr != this->ragDataList[0].ragBone && nullptr != this->ragDataList[0].ragBone->getBody())
        {
            this->ragDataList[0].ragBone->getBody()->getPositionOrientation(nodePos, nodeOri);
            nodeScale = this->initialScale;
        }

        Ogre::Quaternion invNodeOri = nodeOri.Inverse();

        // Skeleton space transforms of the rag bones processed so far, keyed by Ogre::Bone*.
        //
        // A child bone's LOCAL transform is computed against its parent's DERIVED transform. Reading
        // that from the skeleton cache (extractBoneDerivedTransform) gives the value from the LAST
        // skeleton update - i.e. the parent's OLD transform - while the local we write is cascaded
        // against the parent's NEW one a moment later. One link deep that is a small error, two links
        // deep it is a completely different rotation, and it never converges because every frame starts
        // from the cache again. That is the model tearing itself apart while the hulls are correct.
        std::unordered_map<Ogre::Bone*, std::pair<Ogre::Vector3, Ogre::Quaternion>> ragBoneSkelCache;

        for (; i < this->ragDataList.size(); i++)
        {
            auto ragBone = this->ragDataList[i].ragBone;
            if (nullptr == ragBone || nullptr == ragBone->getBody() || nullptr == ragBone->getBone())
            {
                continue;
            }

            Ogre::Bone* bone = ragBone->getBone();

            Ogre::Vector3 bodyWorldPos = ragBone->getBody()->getPosition();
            Ogre::Quaternion bodyWorldOri = ragBone->getBody()->getOrientation();

            Ogre::Vector3 skelPos = invNodeOri * (bodyWorldPos - nodePos);
            skelPos /= nodeScale;
            Ogre::Quaternion skelOri = invNodeOri * bodyWorldOri;

            // Remember this bone's freshly computed skeleton space transform, so its children below can
            // use it instead of the stale cache.
            ragBoneSkelCache[bone] = std::make_pair(skelPos, skelOri);

            Ogre::Bone* parentBone = bone->getParent();
            Ogre::Vector3 boneLocalPos;
            Ogre::Quaternion boneLocalOri;
            if (parentBone)
            {
                Ogre::Vector3 parentDerivedPos;
                Ogre::Quaternion parentDerivedOri;

                // Walk up until an ancestor is found whose NEW skeleton space transform is already
                // known, then compose back down through the bones in between. Those in-between bones
                // (clavicle, neck, spine1 ...) are not driven by the ragdoll, so their LOCAL transforms
                // are unchanged and valid - only their derived values are stale, and composing them
                // onto a fresh ancestor rebuilds exactly what the skeleton will produce.
                std::vector<Ogre::Bone*> boneChain;
                Ogre::Bone* ancestorBone = parentBone;
                auto ancestorIt = ragBoneSkelCache.find(ancestorBone);

                while (nullptr != ancestorBone && ancestorIt == ragBoneSkelCache.end())
                {
                    boneChain.push_back(ancestorBone);
                    ancestorBone = ancestorBone->getParent();
                    if (nullptr != ancestorBone)
                    {
                        ancestorIt = ragBoneSkelCache.find(ancestorBone);
                    }
                }

                if (nullptr != ancestorBone && ancestorIt != ragBoneSkelCache.end())
                {
                    parentDerivedPos = ancestorIt->second.first;
                    parentDerivedOri = ancestorIt->second.second;

                    for (size_t c = boneChain.size(); c > 0; c--)
                    {
                        Ogre::Bone* chainBone = boneChain[c - 1];

                        parentDerivedPos = parentDerivedPos + parentDerivedOri * chainBone->getPosition();
                        parentDerivedOri = parentDerivedOri * chainBone->getOrientation();
                    }
                }
                else
                {
                    // No driven ancestor: this bone hangs off the animated part of the skeleton, where
                    // the cached derived transform is the correct reference.
                    extractBoneDerivedTransform(parentBone, parentDerivedPos, parentDerivedOri);
                }

                Ogre::Quaternion invParentOri = parentDerivedOri.Inverse();
                boneLocalPos = invParentOri * (skelPos - parentDerivedPos);
                boneLocalOri = invParentOri * skelOri;

                /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[applyRagdollStateToModel] Bone: " + ragBone->getName() + " | parentBone: " + parentBone->getName() +
                                                                                       " | bodyWorldPos: " + Ogre::StringConverter::toString(bodyWorldPos) + " | bodyWorldOri: " + Ogre::StringConverter::toString(bodyWorldOri) +
                                                                                       " | parentDerivedPos: " + Ogre::StringConverter::toString(parentDerivedPos) + " | parentDerivedOri: " + Ogre::StringConverter::toString(parentDerivedOri) +
                                                                                       " | skelPos: " + Ogre::StringConverter::toString(skelPos) + " | skelOri: " + Ogre::StringConverter::toString(skelOri) +
                                                                                       " | boneLocalPos: " + Ogre::StringConverter::toString(boneLocalPos) + " | boneLocalOri: " + Ogre::StringConverter::toString(boneLocalOri));*/
            }
            else
            {
                boneLocalPos = skelPos;
                boneLocalOri = skelOri;

                /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[applyRagdollStateToModel] Bone: " + ragBone->getName() + " | ROOT BONE (no parent)" + " | bodyWorldPos: " + Ogre::StringConverter::toString(bodyWorldPos) +
                                                                                       " | bodyWorldOri: " + Ogre::StringConverter::toString(bodyWorldOri) + " | boneLocalPos: " + Ogre::StringConverter::toString(boneLocalPos) +
                                                                                       " | boneLocalOri: " + Ogre::StringConverter::toString(boneLocalOri));*/
            }

            NOWA::GraphicsModule::getInstance()->updateBoneTransform(bone, boneLocalPos, boneLocalOri);
        }

        // Apply bone corrections
        for (auto& boneCorrectionData : this->boneCorrectionMap)
        {
            Ogre::Vector3 targetPos;
            Ogre::Quaternion targetOrient;
            extractBoneDerivedTransform(boneCorrectionData.second.first, targetPos, targetOrient);

            GraphicsModule::getInstance()->updateBoneTransform(boneCorrectionData.first, targetPos + boneCorrectionData.second.second, targetOrient);
        }
    }

    // ============================================================================
    // startRagdolling
    //
    // KEY CHANGE: Do NOT call bone->setInheritOrientation(false) !
    // Keep it TRUE so the cascade math matches V1's OldNode behavior.
    // ============================================================================

    void PhysicsRagDollComponentV2::startRagdolling(void)
    {
        // Reset all animations
        if (nullptr != this->skeletonInstance)
        {
            Ogre::SkeletonAnimationVec& animations = this->skeletonInstance->getAnimationsNonConst();
            for (auto& anim : animations)
            {
                anim.setEnabled(false);
                anim.mWeight = 0.0f;
                anim.setFrame(0.0f);
            }
        }

        this->applyModelStateToRagdoll();

        if (true == this->ragDataList.empty())
        {
            return;
        }

        if (nullptr == this->skeletonInstance)
        {
            return;
        }

        if (this->rdState == PhysicsRagDollComponentV2::PARTIAL_RAGDOLLING)
        {
            if (false == this->ragDataList.empty())
            {
                this->ragDataList.front().ragBone->attachToNode();
            }

            // Set bones to manually controlled
            for (size_t j = 1; j < this->ragDataList.size(); j++)
            {
                for (size_t i = 1; i < this->skeletonInstance->getNumBones(); i++)
                {
                    Ogre::Bone* bone = this->skeletonInstance->getBone(i);

                    if (bone == this->ragDataList[j].ragBone->getBone())
                    {
                        this->skeletonInstance->setManualBone(bone, true);
                        // Do NOT call bone->setInheritOrientation(false) !
                        // Keep TRUE so V2 cascade math matches V1

                        this->ragDataList[j].ragBone->attachToNode();
                        break;
                    }
                }
            }
        }
        else
        {
            // Full ragdoll: idx=1 to skip Master
            for (size_t idx = 1; idx < this->skeletonInstance->getNumBones(); idx++)
            {
                Ogre::Bone* bone = this->skeletonInstance->getBone(idx);

                this->skeletonInstance->setManualBone(bone, true);
                // Do NOT call bone->setInheritOrientation(false) !
                // Keep TRUE so V2 cascade math matches V1
            }

            // FIX: the loop above starts at index 1 to skip a master bone. If this skeleton has no
            // separate master and the ROOT rag bone's bone happens to BE bone 0, that bone is never set
            // manual - and a non-manual bone is overwritten by skeletonInstance->update() right after
            // applyRagdollStateToModel() wrote it. Result: every bone follows its body except the root
            // one. So flag the driven bones explicitly, by identity instead of by index.
            for (size_t j = 0; j < this->ragDataList.size(); j++)
            {
                if (nullptr != this->ragDataList[j].ragBone && nullptr != this->ragDataList[j].ragBone->getBone())
                {
                    this->skeletonInstance->setManualBone(this->ragDataList[j].ragBone->getBone(), true);
                }
            }

            // Attach ragdoll bones to their scene nodes, the root included.
            for (size_t j = 0; j < this->ragDataList.size(); j++)
            {
                this->ragDataList[j].ragBone->attachToNode();
            }
        }

        // Initial bone pose, written directly and completely - see ragdollWriteBonesDirectly. This runs
        // inside internalApplyState()'s enqueueAndWait render command, so it is a one-time, blocking
        // write on the render thread. From the next frame on, update() takes over with the interpolated
        // path.
        this->applyRagdollStateToModel();

        // With the bones now actually AT their target, updating the skeleton makes the derived
        // transforms correct right away. That matters for the very next frame, because
        // applyRagdollStateToModel() reads the parent's DERIVED transform as its reference - without
        // this it would still be the animation pose for one more frame.
        this->skeletonInstance->update();

        // The node is placed on the root body here - from here on OgreNewt keeps it there via
        // attachToNode(). Doing this in the RagBone constructor (as it used to be) left one frame with a
        // rotated node and unrotated bones.
        if (nullptr != this->ragDataList[0].ragBone && nullptr != this->ragDataList[0].ragBone->getBody())
        {
            Ogre::Vector3 rootBodyPos;
            Ogre::Quaternion rootBodyOri;
            this->ragDataList[0].ragBone->getBody()->getPositionOrientation(rootBodyPos, rootBodyOri);

            this->setPosition(rootBodyPos);
            this->setOrientation(rootBodyOri);
        }
    }

    // ============================================================================
    // endRagdolling
    //
    // V1 does skeleton->unload()/load() which completely resets all bones.
    // V2 has no equivalent. We must:
    //   1. Unset all manual bones (so resetToPose can affect them)
    //   2. Call resetToPose() to restore bind pose positions/orientations/scales
    // ============================================================================

    void PhysicsRagDollComponentV2::endRagdolling(void)
    {
        if (nullptr == this->skeletonInstance)
        {
            this->animationEnabled = true;
            this->oldAnimationId = -1;
            return;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            // Release the manual bone flags BEFORE the ragbones are destroyed. Once the list is
            // cleared the bone pointers are gone, and setAnimationEnabled() / endRagdolling()
            // both iterate exactly this list - so a bone left manual here can never be released
            // again. The skeleton then ignores every animation for that bone and the character
            // stays in its bind pose, which is the T-pose seen after stop/start.
            if (nullptr != this->skeletonInstance)
            {
                for (auto it = this->ragDataList.cbegin(); it != this->ragDataList.cend(); ++it)
                {
                    if (nullptr != it->ragBone && nullptr != it->ragBone->getBone())
                    {
                        this->skeletonInstance->setManualBone(it->ragBone->getBone(), false);
                    }
                }
            }

            // First delete all prior created ragbones
            while (this->ragDataList.size() > 0)
            {
                RagBone* ragBone = this->ragDataList.back().ragBone;
                delete ragBone;
                this->ragDataList.pop_back();
            }
            this->ragDataList.clear();

            if (nullptr != this->rootJointCompPtr)
            {
                this->rootJointCompPtr.reset();
            }

            boost::shared_ptr<TagPointComponent> tagPointCompPtr = nullptr;
            size_t i = 0;
            do
            {
                tagPointCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<TagPointComponent>(i++));
                if (nullptr != tagPointCompPtr)
                {
                    tagPointCompPtr->disconnect();
                }
            } while (nullptr != tagPointCompPtr);

            // V2: Unset all manual bones first, so resetToPose() can reset them.
            // resetToPose() uses manualBones mask: 0.0 = manual (skip), 1.0 = normal (reset).
            // We must set them back to non-manual so the lerp weight becomes 1.0.
            // Starts at idx 0, not 1: startRagdolling() may have flagged bone 0 as well (it flags the
            // driven bones by identity, and the root rag bone's bone can be index 0 on a skeleton
            // without a separate master bone). Setting a non-manual bone to non-manual is harmless.
            for (size_t idx = 0; idx < this->skeletonInstance->getNumBones(); idx++)
            {
                Ogre::Bone* bone = this->skeletonInstance->getBone(idx);
                this->skeletonInstance->setManualBone(bone, false);
            }

            // Now resetToPose() will actually reset all bones to bind pose
            this->skeletonInstance->resetToPose();

            // Reset all animations
            Ogre::SkeletonAnimationVec& animations = this->skeletonInstance->getAnimationsNonConst();
            for (auto& anim : animations)
            {
                anim.setEnabled(false);
                anim.mWeight = 0.0f;
                anim.setTime(0.0f);
            }
        };

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsRagDollComponentV2::endRagdolling");

        // Ragdolling disables animation ownership. Restore that bookkeeping after the render
        // command has released manual bones and reset the skeleton, so a subsequent connect()
        // can safely initialize the animation blender again.
        this->animationEnabled = true;
        this->oldAnimationId = -1;

        /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PhysicsRagDollComponentV2][DIAG] endRagdolling done for '" + this->gameObjectPtr->getName() +
                                                                                "' rdState: " + Ogre::StringConverter::toString(static_cast<int>(this->rdState)) + " ragDataListSize: " + Ogre::StringConverter::toString(this->ragDataList.size()) +
                                                                                " animationEnabled: " + Ogre::StringConverter::toString(this->animationEnabled));*/
    }

    // ============================================================================
    // deleteJointDelegate
    // ============================================================================

    void PhysicsRagDollComponentV2::deleteJointDelegate(EventDataPtr eventData)
    {
        // Reserved for future use
    }

    // Lua registration part

    PhysicsRagDollComponentV2* getPhysicsRagDollComponentV2(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<PhysicsRagDollComponentV2>(gameObject->getComponentWithOccurrence<PhysicsRagDollComponentV2>(occurrenceIndex)).get();
    }

    PhysicsRagDollComponentV2* getPhysicsRagDollComponentV2(GameObject* gameObject)
    {
        return makeStrongPtr<PhysicsRagDollComponentV2>(gameObject->getComponent<PhysicsRagDollComponentV2>()).get();
    }

    PhysicsRagDollComponentV2* getPhysicsRagDollComponentV2FromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<PhysicsRagDollComponentV2>(gameObject->getComponentFromName<PhysicsRagDollComponentV2>(name)).get();
    }

    luabind::object getRagDataListV2(PhysicsRagDollComponentV2* instance)
    {
        luabind::object obj = luabind::newtable(LuaScriptApi::getInstance()->getLua());

        // The RagBone pointers, as documented (Table[RagBone]). Formerly the RagData struct itself was put into the table, which has no Lua binding,
        // so the list could not be used in Lua at all.
        int luaIndex = 0;
        for (size_t i = 0; i < instance->getRagDataList().size(); i++)
        {
            PhysicsRagDollComponentV2::RagBone* ragBone = instance->getRagDataList()[i].ragBone;
            if (nullptr != ragBone)
            {
                obj[luaIndex++] = ragBone;
            }
        }

        return obj;
    }

    Ogre::String getJointId(PhysicsRagDollComponentV2::RagBone* instance)
    {
        return Ogre::StringConverter::toString(instance->getJointId());
    }

    JointComponent* getRagJointComponent(PhysicsRagDollComponentV2::RagBone* ragBone)
    {
        return ragBone->getJointComponent().get();
    }

    JointHingeComponent* getRagJointHingeComponent(PhysicsRagDollComponentV2::RagBone* ragBone)
    {
        return boost::dynamic_pointer_cast<JointHingeComponent>(ragBone->getJointComponent()).get();
    }

    JointUniversalComponent* getRagJointUniversalComponent(PhysicsRagDollComponentV2::RagBone* ragBone)
    {
        return boost::dynamic_pointer_cast<JointUniversalComponent>(ragBone->getJointComponent()).get();
    }

    JointBallAndSocketComponent* getRagJointBallAndSocketComponent(PhysicsRagDollComponentV2::RagBone* ragBone)
    {
        return boost::dynamic_pointer_cast<JointBallAndSocketComponent>(ragBone->getJointComponent()).get();
    }

    JointHingeActuatorComponent* getRagJointHingeActuatorComponent(PhysicsRagDollComponentV2::RagBone* ragBone)
    {
        return boost::dynamic_pointer_cast<JointHingeActuatorComponent>(ragBone->getJointComponent()).get();
    }

    JointUniversalActuatorComponent* getRagJointUniversalActuatorComponent(PhysicsRagDollComponentV2::RagBone* ragBone)
    {
        return boost::dynamic_pointer_cast<JointUniversalActuatorComponent>(ragBone->getJointComponent()).get();
    }

    JointKinematicComponent* getRagJointKinematicComponent(PhysicsRagDollComponentV2::RagBone* ragBone)
    {
        return boost::dynamic_pointer_cast<JointKinematicComponent>(ragBone->getSecondJointComponent()).get();
    }

    void PhysicsRagDollComponentV2::createStaticApiForLua(lua_State* lua, class_<GameObject>& gameObjectClass, class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<PhysicsRagDollComponentV2, PhysicsActiveComponent>("PhysicsRagDollComponentV2")
                .def("inheritVelOmega", &PhysicsRagDollComponentV2::inheritVelOmega)
                .def("setActivated", &PhysicsRagDollComponentV2::setActivated)
                .def("setState", &PhysicsRagDollComponentV2::setState)
                .def("setVelocity", &PhysicsRagDollComponentV2::setVelocity)
                .def("getVelocity", &PhysicsRagDollComponentV2::getVelocity)
                .def("getPosition", &PhysicsRagDollComponentV2::getPosition)
                .def("setOrientation", &PhysicsRagDollComponentV2::setOrientation)
                .def("getOrientation", &PhysicsRagDollComponentV2::getOrientation)
                .def("setInitialState", &PhysicsRagDollComponentV2::setInitialState)
                .def("setAnimationEnabled", &PhysicsRagDollComponentV2::setAnimationEnabled)
                .def("isAnimationEnabled", &PhysicsRagDollComponentV2::isAnimationEnabled)
                .def("setBoneConfigFile", &PhysicsRagDollComponentV2::setBoneConfigFile)
                .def("getBoneConfigFile", &PhysicsRagDollComponentV2::getBoneConfigFile)
                .def("getRagDataList", &getRagDataListV2)
                .def("getRagBone", &PhysicsRagDollComponentV2::getRagBone)
                .def("setBoneRotation", &PhysicsRagDollComponentV2::setBoneRotation)
                .scope[class_<PhysicsRagDollComponentV2::RagBone>("RagBone")
                        .def("getName", &PhysicsRagDollComponentV2::RagBone::getName)
                        .def("getPosition", &PhysicsRagDollComponentV2::RagBone::getPosition)
                        .def("setOrientation", &PhysicsRagDollComponentV2::RagBone::setOrientation)
                        .def("getOrientation", &PhysicsRagDollComponentV2::RagBone::getOrientation)
                        .def("setInitialState", &PhysicsRagDollComponentV2::RagBone::setInitialState)
                        .def("getOgreBone", &PhysicsRagDollComponentV2::RagBone::getBone)
                        .def("getParentRagBone", &PhysicsRagDollComponentV2::RagBone::getParentRagBone)
                        .def("getInitialBonePosition", &PhysicsRagDollComponentV2::RagBone::getInitialBonePosition)
                        .def("getInitialBoneOrientation", &PhysicsRagDollComponentV2::RagBone::getInitialBoneOrientation)
                        .def("getPhysicsRagDollComponentV2", &PhysicsRagDollComponentV2::RagBone::getPhysicsRagDollComponent)
                        .def("getRagPose", &PhysicsRagDollComponentV2::RagBone::getRagPose)
                        .def("applyPose", &PhysicsRagDollComponentV2::RagBone::applyPose)
                        .def("applyRequiredForceForVelocity", &PhysicsRagDollComponentV2::RagBone::applyRequiredForceForVelocity)
                        .def("applyOmegaForce", &PhysicsRagDollComponentV2::RagBone::applyOmegaForce)
                        .def("applyOmegaForceRotateTo", &PhysicsRagDollComponentV2::RagBone::applyOmegaForceRotateTo)
                        .def("getSize", &PhysicsRagDollComponentV2::RagBone::getBodySize)
                        .def("getJointId", &getJointId)
                        .def("getBody", &PhysicsRagDollComponentV2::RagBone::getBody)
                        .def("getJointComponent", &getRagJointComponent)
                        .def("getJointHingeComponent", &getRagJointHingeComponent)
                        .def("getJointUniversalComponent", &getRagJointUniversalComponent)
                        .def("getJointBallAndSocketComponent", &getRagJointBallAndSocketComponent)
                        .def("getJointHingeActuatorComponent", &getRagJointHingeActuatorComponent)
                        .def("getJointUniversalActuatorComponent", &getRagJointUniversalActuatorComponent)
                        .def("getJointKinematicComponent", &getRagJointKinematicComponent)]];

        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "class inherits PhysicsActiveComponent", PhysicsRagDollComponentV2::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "void setState(string state)",
            "The state to set. Possible values are: 'Inactive': No rag dolling, "
            "this component behaves like a physics active component with just one collision body. "
            "'Ragdolling': Changes the state to rag doll mode, using the rag doll configuration file. "
            "'Animation': The collision bodies transform is set to the animated bones");

        /**
         * @brief		Sets the rag doll state.
         * @param[in]	state	The state to set. Possible values are:
         *				'Inactive': No rag dolling, this component behaves like a physics active component with just one collision body.
         * 				'Ragdolling': Changes the state to rag doll mode, using the rag doll configuration file
         * 				'Animation': The collision bodies transform is set to the animated bones
         */
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "void setVelocity(Vector3 velocity)",
            "Sets the global linear velocity on the physics body. Note: This should only be used for initzialisation. Use @applyRequiredForceForVelocity in simualtion instead. Or it may be called if its a physics active kinematic body.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "Vector3 getVelocity()", "Gets currently acting velocity on the body.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "Vector3 getPosition()", "Gets the position of the physics component.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "void setOrientation(Quaternion orientation)",
            "Sets the orientation of the physics component. Attention: Never ever use this function in an update function for physics, as it will mess up parts of physics like ragdolls etc. Only use it for initialization!");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "Quaternion getOrientation()", "Gets the orientation of the physics component.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "void setInitialState()", "If in ragdoll state, resets all bones ot its initial position and orientation.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "void setAnimationEnabled(bool enabled)",
            "Enables animation for the ragdoll. That is, the bones are no more controlled manually, but transform comes from animation state.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "bool isAnimationEnabled()", "Gets whether the ragdoll is being animated.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "void setBoneConfigFile(String boneConfigFile)",
            "Sets the bone configuration file. Which describes in XML, how the ragdoll is configure. The file must be placed in the same folder as the mesh and skeleton file. Note: The file can be exchanged at runtime, if a different ragdoll "
            "configuration is desire.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "String getBoneConfigFile()", "Gets the currently applied bone config file.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "Table[RagBone] getRagDataList()", "Gets List of all configured rag bones.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "RagBone getRagBone(String ragboneName)", "Gets RagBone from the given name or nil, if it does not exist.");
        LuaScriptApi::getInstance()->addClassToCollection("PhysicsRagDollComponentV2", "void setBoneRotation(String ragboneName, Vector3 axis, float degree)", "Rotates the given RagBone around the given axis by degree amount.");

        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "JointComponent getJointComponent()", "Gets the base joint component that connects this rag bone with another one for rag doll constraints or nil, if it does not exist.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "JointHingeComponent getJointHingeComponent()",
            "Gets the joint hinge component that connects this rag bone with another one for rag doll constraints or nil, if it does not exist.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "JointComponent getJointUniversalComponent()",
            "Gets the joint universal (double hinge) component that connects this rag bone with another one for rag doll constraints or nil, if it does not exist.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "JointComponent getJointBallAndSocketComponent()",
            "Gets the joint ball and socket component that connects this rag bone with another one for rag doll constraints or nil, if it does not exist.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "JointComponent getJointHingeActuatorComponent()",
            "Gets the joint hinge actuator component that connects this rag bone with another one for rag doll constraints or nil, if it does not exist.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "JointComponent getJointUniversalActuatorComponent()",
            "Gets the joint universal actuator (double hinge actuator) component that connects this rag bone with another one for rag doll constraints or nil, if it does not exist.");

        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "class", "The inner class RagBone represents one physically controlled rag bone.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "String getName()", "Gets name of this bone, that has been specified in the bone config file.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "Vector3 getPosition()", "Gets the position of this rag bone in global space.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "void setOrientation(Quaternion orientation)",
            "Sets the orientation of this rag bone in global space. Attention: Never ever use this function in an update function for physics, as it will mess up parts of physics like ragdolls etc. Only use it for initialization!");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "Quaternion getOrientation()", "Gets the orientation of this rag bone in global space.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "void setInitialState()", "If in ragdoll state, resets this rag bone ot its initial position and orientation.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "Bone getOgreBone()", "Gets the Ogre v2 bone.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "RagBone getParentRagBone()", "Gets the parent rag bone or nil, if its the root.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "Vector3 getInitialBonePosition()", "Gets the initial position of this rag bone in global space.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "Quaternion getInitialBoneOrientation()", "Gets the initial orientation of this rag bone in global space.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "PhysicsRagDollComponentV2 getPhysicsRagDollComponentV2()", "Gets PhysicsRagDollComponentV2 outer class object from this rag bone.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "Vector3 getPose()",
            "Gets the pose of this rag bone. Note: This is a vector if not ZERO, that is used to constraint a specific axis, so that the rag bone can not be moved along that axis.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "void applyPose(Vector3 pose)",
            "Applies a the pose to this rag bone. Note: This is a vector if not ZERO, that is used to constraint a specific axis, so that the rag bone can not be moved along that axis.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "void applyRequiredForceForVelocity(Vector3 velocity)", "Applies internally as many force, to satisfy the given velocity and move the bone by that force.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "void applyOmegaForce(Vector3 omega)", "Applies omega force in order to rotate the rag bone.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "void applyOmegaForceRotateTo(Quaternion resultOrientation, Vector3 axes, Ogre::Real strength)",
            "Applies omega force in order to rotate the game object to the given orientation. "
            "The axes at which the rotation should occur (Vector3::UNIT_Y for y, Vector3::UNIT_SCALE for all axes, or just Vector3(1, 1, 0) for x,y axis etc.). "
            "The strength at which the rotation should occur. "
            "Note: This should be used during simulation instead of @setOmegaVelocity.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "Vector3 getSize()", "Gets the size of the bone.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "string getJointId()", "Gets the joint id of the given rag bone for direct attachment.");
        LuaScriptApi::getInstance()->addClassToCollection("RagBone", "Body getBody()", "Gets the OgreNewt physics body for direct attachment.");

        gameObjectClass.def("getPhysicsRagDollComponentV2FromName", &getPhysicsRagDollComponentV2FromName);
        gameObjectClass.def("getPhysicsRagDollComponentV2", (PhysicsRagDollComponentV2 * (*)(GameObject*)) & getPhysicsRagDollComponentV2);
        // If its desired to create several of this components for one game object
        gameObjectClass.def("getPhysicsRagDollComponentV22", (PhysicsRagDollComponentV2 * (*)(GameObject*, unsigned int)) & getPhysicsRagDollComponentV2);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PhysicsRagDollComponentV2 getPhysicsRagDollComponentV22(unsigned int occurrenceIndex)",
            "Gets the component by the given occurence index, since a game object may this component maybe several times.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PhysicsRagDollComponentV2 getPhysicsRagDollComponentV2()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PhysicsRagDollComponentV2 getPhysicsRagDollComponentV2FromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castPhysicsRagDollComponentV2", &GameObjectController::cast<PhysicsRagDollComponentV2>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "PhysicsRagDollComponentV2 castPhysicsRagDollComponentV2(PhysicsRagDollComponentV2 other)", "Casts an incoming type from function for lua auto completion.");
    }

    /*********************************Inner bone class*****************************************************************/

    // ============================================================================
    // RagBone constructor
    // ============================================================================

    PhysicsRagDollComponentV2::RagBone::RagBone(const Ogre::String& name, PhysicsRagDollComponentV2* physicsRagDollComponentV2, RagBone* parentRagBone, Ogre::Bone* bone, Ogre::Item* item, const Ogre::Vector3& pose, RagBone::BoneShape shape,
        Ogre::Vector3& size, Ogre::Real mass, bool partial, const Ogre::Vector3& collisionOffset, const Ogre::Vector3& offset, const Ogre::String& category) :
        name(name),
        physicsRagDollComponentV2(physicsRagDollComponentV2),
        parentRagBone(parentRagBone),
        bone(bone),
        body(nullptr),
        upVector(nullptr),
        pose(pose),
        bodySize(size),
        partial(partial),
        offset(offset),
        limit1(0.0f),
        limit2(0.0f),
        sceneNode(nullptr),
        initialBoneOrientation(Ogre::Quaternion::IDENTITY),
        initialBonePosition(Ogre::Vector3::ZERO)
    {
        this->requiredVelocityForForceCommand.vectorValue = Ogre::Vector3::ZERO;
        this->requiredVelocityForForceCommand.pending.store(false);
        this->requiredVelocityForForceCommand.inProgress.store(false);
        this->omegaForceCommand.vectorValue = Ogre::Vector3::ZERO;
        this->omegaForceCommand.pending.store(false);
        this->omegaForceCommand.inProgress.store(false);

        OgreNewt::CollisionPtr collisionPtr;
        Ogre::Vector3 inertia;
        Ogre::Vector3 massOrigin;

        // Store the initial orientation and position
        if (true == partial && nullptr == parentRagBone)
        {
            this->initialBoneOrientation = this->physicsRagDollComponentV2->initialOrientation;
            this->initialBonePosition = this->physicsRagDollComponentV2->initialPosition;
        }
        else
        {
            Ogre::Vector3 globalPos;
            Ogre::Quaternion globalOrient;
            PhysicsRagDollComponentV2::extractBoneDerivedTransform(bone, globalPos, globalOrient);

            globalPos *= this->physicsRagDollComponentV2->initialScale;
            globalPos = this->physicsRagDollComponentV2->initialOrientation * globalPos;
            globalOrient = this->physicsRagDollComponentV2->initialOrientation * globalOrient;
            globalPos += this->physicsRagDollComponentV2->initialPosition;

            this->initialBoneOrientation = globalOrient;
            this->initialBonePosition = globalPos;

            if (this->physicsRagDollComponentV2->ragdollPositionOffset != Ogre::Vector3::ZERO)
            {
                Ogre::Vector3 worldOffset = this->physicsRagDollComponentV2->initialOrientation * (this->physicsRagDollComponentV2->initialScale * this->physicsRagDollComponentV2->ragdollPositionOffset);
                this->initialBonePosition -= worldOffset;
            }
        }

        // Truncate near-zero values
        if (Ogre::Math::RealEqual(this->initialBonePosition.x, 0.0f, 0.001f))
        {
            this->initialBonePosition.x = 0.0f;
        }
        if (Ogre::Math::RealEqual(this->initialBonePosition.y, 0.0f, 0.001f))
        {
            this->initialBonePosition.y = 0.0f;
        }
        if (Ogre::Math::RealEqual(this->initialBonePosition.z, 0.0f, 0.001f))
        {
            this->initialBonePosition.z = 0.0f;
        }

        if (Ogre::Math::RealEqual(this->initialBoneOrientation.x, 0.0f, 0.001f))
        {
            this->initialBoneOrientation.x = 0.0f;
        }
        if (Ogre::Math::RealEqual(this->initialBoneOrientation.y, 0.0f, 0.001f))
        {
            this->initialBoneOrientation.y = 0.0f;
        }
        if (Ogre::Math::RealEqual(this->initialBoneOrientation.z, 0.0f, 0.001f))
        {
            this->initialBoneOrientation.z = 0.0f;
        }
        if (Ogre::Math::RealEqual(this->initialBoneOrientation.w, 0.0f, 0.001f))
        {
            this->initialBoneOrientation.w = 0.0f;
        }

        // FIX: the per-bone Offset from the .rag was parsed and stored, but never applied to anything -
        // it is now the fine-tuning knob for the hull placement, on top of the automatic
        // joint-to-child-joint centering. It is expressed in BONE LOCAL space (the same space the
        // capsule offset is computed in), not in world space.
        Ogre::Vector3 collisionPosition = this->physicsRagDollComponentV2->ragdollPositionOffset + collisionOffset + offset;
        Ogre::Quaternion collisionOrientation = this->physicsRagDollComponentV2->ragdollOrientationOffset;

        // If collisionOffset is non-zero, its direction IS the bone segment direction
        // in body-local space. Auto-align the capsule long axis (Newton X) with it.
        // This makes capsules correctly follow any bone direction (vertical, sideways, diagonal)
        // without relying on a fixed global OrientationOffset.
        // Bones with no auto-detected child (Root, leaf bones) keep collisionOffset=ZERO
        // and fall back to the global OrientationOffset as before.
        if ((shape == RagBone::BS_CAPSULE || shape == RagBone::BS_CYLINDER || shape == RagBone::BS_CONE) && collisionOffset.squaredLength() > 0.0001f)
        {
            Ogre::Vector3 boneDir = collisionOffset;
            boneDir.normalise();
            // UNIT_Y as fallback prevents undefined rotation when boneDir is anti-parallel to UNIT_X.
            // Without this, arm bones pointing in -X direction produce a random capsule spin.
            collisionOrientation = Ogre::Vector3::UNIT_X.getRotationTo(boneDir, Ogre::Vector3::UNIT_Y);
        }

        // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
        //     "[PhysicsRagDollComponentV2] Name: " + name + " initialBonePosition: " + Ogre::StringConverter::toString(this->initialBonePosition) + " initialBoneOrientation: " + Ogre::StringConverter::toString(this->initialBoneOrientation));

        switch (shape)
        {
        case PhysicsRagDollComponentV2::RagBone::BS_BOX:
        {
            OgreNewt::CollisionPrimitives::Box* col = new OgreNewt::CollisionPrimitives::Box(this->physicsRagDollComponentV2->ogreNewt, size, this->physicsRagDollComponentV2->gameObjectPtr->getCategoryId(), collisionOrientation, collisionPosition);
            col->calculateInertialMatrix(inertia, massOrigin);
            collisionPtr = OgreNewt::CollisionPtr(col);
            break;
        }
        case PhysicsRagDollComponentV2::RagBone::BS_CAPSULE:
        {
            OgreNewt::CollisionPrimitives::Capsule* col =
                new OgreNewt::CollisionPrimitives::Capsule(this->physicsRagDollComponentV2->ogreNewt, size.y, size.x, this->physicsRagDollComponentV2->gameObjectPtr->getCategoryId(), collisionOrientation, collisionPosition);
            col->calculateInertialMatrix(inertia, massOrigin);
            collisionPtr = OgreNewt::CollisionPtr(col);
            break;
        }
        case PhysicsRagDollComponentV2::RagBone::BS_CONE:
        {
            OgreNewt::CollisionPrimitives::Cone* col =
                new OgreNewt::CollisionPrimitives::Cone(this->physicsRagDollComponentV2->ogreNewt, size.y, size.x, this->physicsRagDollComponentV2->gameObjectPtr->getCategoryId(), collisionOrientation, collisionPosition);
            col->calculateInertialMatrix(inertia, massOrigin);
            collisionPtr = OgreNewt::CollisionPtr(col);
            break;
        }
        case PhysicsRagDollComponentV2::RagBone::BS_CYLINDER:
        {
            OgreNewt::CollisionPrimitives::Cylinder* col =
                new OgreNewt::CollisionPrimitives::Cylinder(this->physicsRagDollComponentV2->ogreNewt, size.y, size.x, this->physicsRagDollComponentV2->gameObjectPtr->getCategoryId(), collisionOrientation, collisionPosition);
            col->calculateInertialMatrix(inertia, massOrigin);
            collisionPtr = OgreNewt::CollisionPtr(col);
            break;
        }
        case PhysicsRagDollComponentV2::RagBone::BS_ELLIPSOID:
        {
            OgreNewt::CollisionPrimitives::Ellipsoid* col =
                new OgreNewt::CollisionPrimitives::Ellipsoid(this->physicsRagDollComponentV2->ogreNewt, size, this->physicsRagDollComponentV2->gameObjectPtr->getCategoryId(), collisionOrientation, collisionPosition);
            col->calculateInertialMatrix(inertia, massOrigin);
            collisionPtr = OgreNewt::CollisionPtr(col);
            break;
        }
        case PhysicsRagDollComponentV2::RagBone::BS_CONVEXHULL:
        {
            if (nullptr != this->bone)
            {
                // getWeightedBoneConvexHullV2 reads vertex data from the mesh VAO via
                // mapAsyncTickets -- must run on the render thread so all pending
                // immutable buffer uploads are committed before createAsyncTicket fires.
                NOWA::GraphicsModule::RenderCommand renderCommand = [this, item, size, &inertia, &massOrigin, collisionPosition, collisionOrientation, &collisionPtr]()
                {
#ifdef NOWA_RAGDOLL_TIMING_DIAG
                    const auto diagHullStart = std::chrono::steady_clock::now();
#endif
                    collisionPtr = this->physicsRagDollComponentV2->getWeightedBoneConvexHullV2(this->bone, item, size.x, inertia, massOrigin, this->physicsRagDollComponentV2->gameObjectPtr->getCategoryId(), collisionPosition, collisionOrientation,
                        this->physicsRagDollComponentV2->initialScale);
#ifdef NOWA_RAGDOLL_TIMING_DIAG
                    g_ragdollTimingDiag.hullsMs += ragdollDiagMs(diagHullStart);
#endif
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsRagDollComponentV2::RagBone::BS_CONVEXHULL");
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[PhysicsRagDollComponentV2] Error: Cannot create a convex hull for partial ragdoll with no bone for game object: " + this->physicsRagDollComponentV2->getOwner()->getName());
                throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE,
                    "[PhysicsRagDollComponentV2] Error: Cannot create a convex hull for partial ragdoll with no bone for game object: " + this->physicsRagDollComponentV2->getOwner()->getName() + "\n", "NOWA");
            }
            break;
        }
        }

        // NOTE: an ndBodyKinematic WITHOUT mass has invMass == 0, and Newton cannot build a contact in which BOTH bodies have invMass == 0
        // (ndContact::SetBodies asserts), e.g. against the static terrain. So the kinematic hulls below get a mass too.
        // ANIMATION state (see internalApplyState): KINEMATIC hulls with a mass. A kinematic body with a mass keeps a non zero inverse mass, so
        // a contact with the static terrain stays solvable (the same as the kinematic weapon of the player), but the solver never moves it.
        const bool animationDriven = (PhysicsRagDollComponentV2::ANIMATION == this->physicsRagDollComponentV2->rdState);
        if (true == animationDriven)
        {
            this->body = new OgreNewt::KinematicBody(this->physicsRagDollComponentV2->ogreNewt, this->physicsRagDollComponentV2->gameObjectPtr->getSceneManager(), collisionPtr);
        }
        else
        {
            this->body = new OgreNewt::Body(this->physicsRagDollComponentV2->ogreNewt, this->physicsRagDollComponentV2->gameObjectPtr->getSceneManager(), collisionPtr);
        }

        NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->registerRenderCallbackForBody(this->body);

        if (true == animationDriven)
        {
            this->body->setGravity(Ogre::Vector3::ZERO);
            // Attention: no scene node here, setKinematicPositionOrientation would dereference the null m_node.
            this->body->setPositionOrientation(this->initialBonePosition, this->initialBoneOrientation);
            this->body->setSelfCollisionGroup(this->physicsRagDollComponentV2->getAnimationCollisionGroup());
        }
        else
        {
            this->body->setGravity(this->physicsRagDollComponentV2->gravity->getVector3());

            // Set the body position and orientation to bone transform
            this->body->setPositionOrientation(this->initialBonePosition, this->initialBoneOrientation);
        }

        if (this->physicsRagDollComponentV2->linearDamping->getReal() != 0.0f)
        {
            this->body->setLinearDamping(this->physicsRagDollComponentV2->linearDamping->getReal());
        }

        if (this->physicsRagDollComponentV2->angularDamping->getVector3() != Ogre::Vector3::ZERO)
        {
            this->body->setAngularDamping(this->physicsRagDollComponentV2->angularDamping->getVector3());
        }

        this->body->setType(this->physicsRagDollComponentV2->gameObjectPtr->getCategoryId());

        inertia *= mass;

        if (Ogre::Math::RealEqual(massOrigin.x, 0.0f))
        {
            massOrigin.x = 0.0f;
        }
        if (Ogre::Math::RealEqual(massOrigin.y, 0.0f))
        {
            massOrigin.y = 0.0f;
        }
        if (Ogre::Math::RealEqual(massOrigin.z, 0.0f))
        {
            massOrigin.z = 0.0f;
        }

        this->body->setMassMatrix(mass, inertia);
        this->body->setCenterOfMass(massOrigin);

        // Set material group ID (with optional custom category)
        unsigned int categoryId = this->physicsRagDollComponentV2->getOwner()->getCategoryId();
        if (false == category.empty())
        {
            categoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->registerCategory(category);

            const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialIDFromCategory(category, this->physicsRagDollComponentV2->ogreNewt);
            this->body->setMaterialGroupID(materialId);
        }
        else
        {
            const auto materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->physicsRagDollComponentV2->getOwner().get(), this->physicsRagDollComponentV2->ogreNewt);
            this->body->setMaterialGroupID(materialId);
        }

        this->body->setType(categoryId);
        this->body->setUserData(OgreNewt::Any(dynamic_cast<PhysicsComponent*>(this->physicsRagDollComponentV2)));

        // In ANIMATION state the bodies are driven kinematically from the bones, so they must not
        // receive gravity or any other force - otherwise the solver would fight the transforms that
        // applyModelStateToRagdoll() writes every frame.
        if (nullptr != this->parentRagBone && true == this->physicsRagDollComponentV2->activated->getBool() && PhysicsRagDollComponentV2::ANIMATION != this->physicsRagDollComponentV2->rdState)
        {
            this->body->setCustomForceAndTorqueCallback<PhysicsRagDollComponentV2::RagBone>(&PhysicsRagDollComponentV2::RagBone::moveCallback, this);
        }
        else
        {
            this->body->removeForceAndTorqueCallback();
        }

        if (false == this->physicsRagDollComponentV2->activated->getBool())
        {
            this->body->freeze();
        }
        else
        {
            this->body->unFreeze();
        }

        this->body->setCollidable(this->physicsRagDollComponentV2->collidable->getBool());

        // Every rag bone needs its OWN scene node to be able to show its debug collision, because
        // Body::showDebugCollision() attaches the manual object to the body's node and returns
        // immediately when there is none. The only exception is the root of a ragdoll/partial ragdoll:
        // there the node IS the game object node, and attaching the root body to it would drive the
        // whole model from the pelvis bone transform.
        const bool ownSceneNode = (nullptr != this->parentRagBone) || (PhysicsRagDollComponentV2::ANIMATION == this->physicsRagDollComponentV2->rdState);

        if (nullptr == this->parentRagBone && false == animationDriven)
        {
            this->physicsRagDollComponentV2->physicsBody = this->body;

            // The ROOT body drives the game object node: attachToNode() hands the node to OgreNewt, so
            // the node carries the pelvis body transform and node * boneSkel reproduces the body
            // orientation - the rotation lives in the NODE, not in the pelvis bone.
            //
            // The initial placement of the node used to happen HERE, which cost one frame: the node was
            // already on the pelvis transform (rotated by the bone axis convention) while the bones were
            // still in their animation pose, so the model was rendered tipped over for exactly one
            // frame before the bones caught up. It now happens at the end of startRagdolling(), right
            // next to the bone write, so both become visible in the same frame.
        }

        if (false == ownSceneNode)
        {
            this->sceneNode = this->physicsRagDollComponentV2->gameObjectPtr->getSceneNode();
        }
        else
        {
            // These nodes are attached to the OgreNewt body, and OgreNewt writes the body's WORLD
            // transform into them. Creating them below the game object scene node would apply the game
            // object transform a second time (double transform), which pushed the debug collision
            // visuals far away from the character. They must be children of the root scene node so that
            // node local == world.
            //
            // ATTENTION: do NOT put a GameObject into the user object bindings here. These nodes are
            // now direct children of the root scene node, and the scene serializer walks those children
            // and exports every node that claims to be a game object. With the user any set, saving the
            // scene wrote one full <node> entry per rag bone (all carrying the character's item and
            // userData), which on reload produced a phantom duplicate of the character that was neither
            // selectable nor present in the game object tree. The node name is prefixed with the game
            // object name for the same reason: several ragdolls in one scene would otherwise all create
            // nodes called "LeftFoot", "Head" and so on.
            this->sceneNode = this->physicsRagDollComponentV2->gameObjectPtr->getSceneManager()->getRootSceneNode(Ogre::SCENE_DYNAMIC)->createChildSceneNode(Ogre::SCENE_DYNAMIC);
            this->sceneNode->setName(this->physicsRagDollComponentV2->gameObjectPtr->getName() + "_RagBone_" + name);
        }

        if (nullptr == this->parentRagBone && false == animationDriven)
        {
            this->physicsRagDollComponentV2->setGyroscopicTorqueEnabled(this->physicsRagDollComponentV2->gyroscopicTorque->getBool());

            // FIX: the inner condition used to be "nullptr != this->parentRagBone", which is ALWAYS
            // false inside this branch - the root rag bone therefore never got a force and torque
            // callback at all. Two consequences: the pelvis had no gravity (it only fell because the
            // limbs dragged it), and PhysicsActiveComponent::moveCallback never ran for it, so the
            // force observers it dispatches - the Picker's PickForceObserver among them - were never
            // called. ANIMATION state is excluded on purpose: there the bodies are pinned to the bones
            // and must not receive any force.
            if (true == this->physicsRagDollComponentV2->activated->getBool() && PhysicsRagDollComponentV2::ANIMATION != this->physicsRagDollComponentV2->rdState)
            {
                this->body->setCustomForceAndTorqueCallback<PhysicsRagDollComponentV2>(&PhysicsActiveComponent::moveCallback, this->physicsRagDollComponentV2);
            }
            else
            {
                this->body->removeForceAndTorqueCallback();
            }
        }
    }

    // ============================================================================
    // RagBone destructor
    // ============================================================================
    // ============================================================================

    PhysicsRagDollComponentV2::RagBone::~RagBone()
    {
        this->deleteRagBone();
    }

    // ============================================================================
    // RagBone::deleteRagBone
    // ============================================================================

    void PhysicsRagDollComponentV2::RagBone::deleteRagBone(void)
    {
        if (nullptr != this->bone)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PhysicsRagDollComponentV2::RagBone] Deleting ragbone: " + this->bone->getName());

            NOWA::GraphicsModule::getInstance()->removeTrackedBone(this->bone);
        }
        if (nullptr != this->body)
        {
            this->physicsRagDollComponentV2->ogreNewt->Sync();
            if (this->jointCompPtr)
            {
                AppStateManager::getSingletonPtr()->getGameObjectController()->removeJointComponent(this->jointCompPtr->getId());
                jointCompPtr->releaseJoint(false);
                jointCompPtr.reset();
            }

            // Do not delete the root body, because it will be deleted automatically when this component will be deleted.
            // Attention: decided by identity, not by the parent: in ANIMATION state the root hull is NOT the component body.
            if (this->body != this->physicsRagDollComponentV2->physicsBody)
            {
                this->body->detachNode();
                this->body->removeForceAndTorqueCallback();
                this->body->removeNodeUpdateNotify();
                this->body->removeDestructorCallback();
                this->body->setUserData(OgreNewt::Any(nullptr));
                delete this->body;
                this->body = nullptr;
            }
            else
            {
                this->body = nullptr;
            }
        }
        if (nullptr != this->sceneNode)
        {
            NOWA::GraphicsModule::getInstance()->removeTrackedNode(this->sceneNode);

            // Destroy only nodes this rag bone created itself. The root of a ragdoll/partial ragdoll
            // uses the game object node, which must obviously survive - but in ANIMATION state even the
            // root owns a separate node, so the ownership test is "is it the game object node", not
            // "is there a parent rag bone".
            if (this->sceneNode != this->physicsRagDollComponentV2->gameObjectPtr->getSceneNode())
            {
                Ogre::SceneNode* parentSceneNode = this->sceneNode->getParentSceneNode();
                if (nullptr != parentSceneNode)
                {
                    parentSceneNode->removeAndDestroyChild(this->sceneNode);
                }
            }
            this->sceneNode = nullptr;
        }
    }

    // ============================================================================
    // RagBone::update
    // ============================================================================

    void PhysicsRagDollComponentV2::RagBone::update(Ogre::Real dt, bool notSimulating)
    {
        if (nullptr != this->jointCompPtr && false == notSimulating)
        {
            this->jointCompPtr->update(dt);
        }
    }

    // ============================================================================
    // RagBone::moveCallback
    // ============================================================================

    void PhysicsRagDollComponentV2::RagBone::moveCallback(OgreNewt::Body* body, Ogre::Real timeStep, int threadIndex)
    {
        Ogre::Real nearestPlanetDistance = std::numeric_limits<Ogre::Real>::max();
        GameObjectPtr nearestGravitySourceObject;

        Ogre::Vector3 wholeForce = body->getGravity();
        Ogre::Real mass = 0.0f;
        Ogre::Vector3 inertia = Ogre::Vector3::ZERO;

        body->getMassMatrix(mass, inertia);
        wholeForce *= mass;

        if (false == this->physicsRagDollComponentV2->gravitySourceCategory->getString().empty())
        {
            auto gravitySourceGameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromCategory(this->physicsRagDollComponentV2->gravitySourceCategory->getString());
            for (size_t i = 0; i < gravitySourceGameObjects.size(); i++)
            {
                wholeForce = this->getPosition() - gravitySourceGameObjects[i]->getPosition();
                Ogre::Real squaredDistanceToGravitySource = wholeForce.squaredLength();
                if (squaredDistanceToGravitySource < nearestPlanetDistance)
                {
                    nearestPlanetDistance = squaredDistanceToGravitySource;
                    nearestGravitySourceObject = gravitySourceGameObjects[i];
                }
            }

            if (nullptr != nearestGravitySourceObject)
            {
                auto gravitySourcePhysicsComponentPtr = NOWA::makeStrongPtr(nearestGravitySourceObject->getComponent<PhysicsComponent>());
                if (nullptr != gravitySourcePhysicsComponentPtr)
                {
                    Ogre::Vector3 directionToPlanet = this->getPosition() - gravitySourcePhysicsComponentPtr->getPosition();
                    directionToPlanet.normalise();

                    Ogre::Real gravityAcceleration = -this->physicsRagDollComponentV2->gravity->getVector3().length();

                    wholeForce = directionToPlanet * (mass * gravityAcceleration);
                }
            }
        }

        body->addForce(wholeForce);

        // Handle required velocity force command
        if (this->requiredVelocityForForceCommand.pending.load())
        {
            bool expected = false;
            if (this->requiredVelocityForForceCommand.inProgress.compare_exchange_strong(expected, true))
            {
                Ogre::Vector3 velocityToApply = this->requiredVelocityForForceCommand.vectorValue;

                Ogre::Vector3 moveForce = (velocityToApply - body->getVelocity()) * mass / timeStep;
                body->addForce(moveForce);

                this->requiredVelocityForForceCommand.pending.store(false);
                this->requiredVelocityForForceCommand.inProgress.store(false);
            }
        }

        // Handle omega force command
        if (this->omegaForceCommand.pending.load())
        {
            bool expected = false;
            if (this->omegaForceCommand.inProgress.compare_exchange_strong(expected, true))
            {
                Ogre::Vector3 omegaForceToApply = this->omegaForceCommand.vectorValue;

                body->setBodyAngularVelocity(omegaForceToApply, timeStep);

                this->omegaForceCommand.pending.store(false);
                this->omegaForceCommand.inProgress.store(false);
            }
        }
    }

    // ============================================================================
    // RagBone getters
    // ============================================================================

    const Ogre::String& PhysicsRagDollComponentV2::RagBone::getName(void) const
    {
        return this->name;
    }

    OgreNewt::Body* PhysicsRagDollComponentV2::RagBone::getBody(void)
    {
        return this->body;
    }

    Ogre::Bone* PhysicsRagDollComponentV2::RagBone::getBone(void) const
    {
        return this->bone;
    }

    PhysicsRagDollComponentV2::RagBone* PhysicsRagDollComponentV2::RagBone::getParentRagBone(void) const
    {
        return this->parentRagBone;
    }

    Ogre::Quaternion PhysicsRagDollComponentV2::RagBone::getInitialBoneOrientation(void)
    {
        return this->initialBoneOrientation;
    }

    Ogre::Vector3 PhysicsRagDollComponentV2::RagBone::getInitialBonePosition(void)
    {
        return this->initialBonePosition;
    }

    // V2: Extract skeleton-local position from bone's local space transform
    Ogre::Vector3 PhysicsRagDollComponentV2::RagBone::getWorldPosition(void)
    {
        Ogre::Vector3 pos;
        Ogre::Quaternion orient;
        PhysicsRagDollComponentV2::extractBoneDerivedTransform(this->bone, pos, orient);
        return pos;
    }

    // V2: Extract skeleton-local orientation from bone's local space transform
    Ogre::Quaternion PhysicsRagDollComponentV2::RagBone::getWorldOrientation(void)
    {
        Ogre::Vector3 pos;
        Ogre::Quaternion orient;
        PhysicsRagDollComponentV2::extractBoneDerivedTransform(this->bone, pos, orient);
        return orient;
    }

    Ogre::Vector3 PhysicsRagDollComponentV2::RagBone::getPosition(void) const
    {
        if (nullptr != this->body)
        {
            return this->body->getPosition();
        }
        else
        {
            return Ogre::Vector3::ZERO;
        }
    }

    Ogre::Quaternion PhysicsRagDollComponentV2::RagBone::getOrientation(void) const
    {
        if (nullptr != this->body)
        {
            return this->body->getOrientation();
        }
        else
        {
            return Ogre::Quaternion::IDENTITY;
        }
    }

    Ogre::Vector3 PhysicsRagDollComponentV2::RagBone::getOffset(void) const
    {
        return this->offset;
    }

    Ogre::SceneNode* PhysicsRagDollComponentV2::RagBone::getSceneNode(void) const
    {
        return this->sceneNode;
    }

    // ============================================================================
    // RagBone::attachToNode / detachFromNode
    // ============================================================================

    void PhysicsRagDollComponentV2::RagBone::attachToNode(void)
    {
        // Every rag bone is attached, the root included - as in the original version.
        this->body->attachNode(this->sceneNode);
    }

    void PhysicsRagDollComponentV2::RagBone::detachFromNode(void)
    {
        this->body->detachNode();
    }

    // ============================================================================
    // RagBone::setOrientation / rotate / setInitialState
    // ============================================================================

    void PhysicsRagDollComponentV2::RagBone::setOrientation(const Ogre::Quaternion& orientation)
    {
        Ogre::Vector3 center = this->physicsRagDollComponentV2->ragDataList.cbegin()->ragBone->getBody()->getPosition();

        this->body->setPositionOrientation(center + orientation * this->initialBonePosition, orientation * this->initialBoneOrientation);
    }

    void PhysicsRagDollComponentV2::RagBone::rotate(const Ogre::Quaternion& rotation)
    {
        Ogre::Quaternion localOrient;
        Ogre::Vector3 localPos;
        this->body->getPositionOrientation(localPos, localOrient);

        Ogre::Vector3 center = this->physicsRagDollComponentV2->ragDataList.cbegin()->ragBone->getBody()->getPosition();
        Ogre::Vector3 offsetPos = (localPos - center);

        // Attention: rag bone bodies have no scene node, setKinematicPositionOrientation would dereference the null m_node.
        this->body->setPositionOrientation(center + rotation * offsetPos, rotation * localOrient);
    }

    void PhysicsRagDollComponentV2::RagBone::setInitialState(void)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            Ogre::Vector3 center = this->physicsRagDollComponentV2->ragDataList.cbegin()->ragBone->getBody()->getPosition();
            if (nullptr != this->body)
            {
                this->body->setPositionOrientation(center + this->initialBonePosition, this->initialBoneOrientation);
            }

            this->bone->setPosition(this->initialBonePosition);
            this->bone->setOrientation(this->initialBoneOrientation);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PhysicsRagDollComponentV2::RagBone::setInitialState");
    }

    void PhysicsRagDollComponentV2::RagBone::resetBody(void)
    {
        this->body = nullptr;
    }

    // ============================================================================
    // RagBone component / pose / joint accessors
    // ============================================================================

    PhysicsRagDollComponentV2* PhysicsRagDollComponentV2::RagBone::getPhysicsRagDollComponent(void) const
    {
        return this->physicsRagDollComponentV2;
    }

    const Ogre::Vector3 PhysicsRagDollComponentV2::RagBone::getRagPose(void)
    {
        return this->pose;
    }

    void PhysicsRagDollComponentV2::RagBone::applyPose(const Ogre::Vector3& pose)
    {
        this->pose = pose;

        if (this->pose != Ogre::Vector3::ZERO)
        {
            if (!this->upVector)
            {
                this->upVector = new OgreNewt::UpVector(this->body, pose);
            }
            else
            {
                this->upVector->setPin(this->body, pose);
            }
        }
        else
        {
            if (this->upVector)
            {
                delete this->upVector;
                this->upVector = nullptr;
            }
        }
    }

    JointCompPtr PhysicsRagDollComponentV2::RagBone::createJointComponent(const Ogre::String& type)
    {
        if (JointHingeComponent::getStaticClassName() == type)
        {
            this->jointCompPtr = boost::make_shared<JointHingeComponent>();
        }
        else if (JointBallAndSocketComponent::getStaticClassName() == type)
        {
            this->jointCompPtr = boost::make_shared<JointBallAndSocketComponent>();
        }
        else if (JointUniversalComponent::getStaticClassName() == type)
        {
            this->jointCompPtr = boost::make_shared<JointUniversalComponent>();
        }
        else if (JointHingeActuatorComponent::getStaticClassName() == type)
        {
            this->jointCompPtr = boost::make_shared<JointHingeActuatorComponent>();
        }
        else if (JointUniversalActuatorComponent::getStaticClassName() == type)
        {
            this->jointCompPtr = boost::make_shared<JointUniversalActuatorComponent>();
        }
        else if (JointKinematicComponent::getStaticClassName() == type)
        {
            this->jointCompPtr2 = boost::make_shared<JointKinematicComponent>();
            this->jointCompPtr2->setType(type);
            this->jointCompPtr2->setSceneManager(this->physicsRagDollComponentV2->getOwner()->getSceneManager());
            this->jointCompPtr2->setOwner(this->physicsRagDollComponentV2->getOwner());
            return this->jointCompPtr2;
        }
        else
        {
            this->jointCompPtr = boost::make_shared<JointComponent>();
        }
        this->jointCompPtr->setType(type);
        this->jointCompPtr->setSceneManager(this->physicsRagDollComponentV2->getOwner()->getSceneManager());
        this->jointCompPtr->setOwner(this->physicsRagDollComponentV2->getOwner());
        return this->jointCompPtr;
    }

    JointCompPtr PhysicsRagDollComponentV2::RagBone::getJointComponent(void) const
    {
        return this->jointCompPtr;
    }

    JointCompPtr PhysicsRagDollComponentV2::RagBone::getSecondJointComponent(void) const
    {
        return this->jointCompPtr2;
    }

    Ogre::Vector3 PhysicsRagDollComponentV2::RagBone::getBodySize(void) const
    {
        return this->bodySize;
    }

    // ============================================================================
    // RagBone force application
    // ============================================================================

    void PhysicsRagDollComponentV2::RagBone::applyRequiredForceForVelocity(const Ogre::Vector3& velocity)
    {
        if (velocity != Ogre::Vector3::ZERO)
        {
            this->requiredVelocityForForceCommand.vectorValue = velocity;
            this->requiredVelocityForForceCommand.pending.store(true);
        }
    }

    void PhysicsRagDollComponentV2::RagBone::applyOmegaForce(const Ogre::Vector3& omegaForce)
    {
        if (omegaForce != Ogre::Vector3::ZERO)
        {
            this->omegaForceCommand.vectorValue = omegaForce;
            this->omegaForceCommand.pending.store(true);
        }
    }

    void PhysicsRagDollComponentV2::RagBone::applyOmegaForceRotateTo(const Ogre::Quaternion& resultOrientation, const Ogre::Vector3& axes, Ogre::Real strength)
    {
        if (nullptr == this->body)
        {
            return;
        }

        Ogre::Quaternion diffOrientation = this->body->getOrientation().Inverse() * resultOrientation;
        Ogre::Vector3 resultVector = Ogre::Vector3::ZERO;

        if (axes.x == 1.0f)
        {
            resultVector.x = diffOrientation.getPitch().valueRadians() * strength;
        }
        if (axes.y == 1.0f)
        {
            resultVector.y = diffOrientation.getYaw().valueRadians() * strength;
        }
        if (axes.z == 1.0f)
        {
            resultVector.z = diffOrientation.getRoll().valueRadians() * strength;
        }

        this->applyOmegaForce(resultVector);
    }

    void PhysicsRagDollComponentV2::RagBone::applyOmegaForceRotateToDirection(const Ogre::Vector3& resultDirection, Ogre::Real strength)
    {
    }

    unsigned long PhysicsRagDollComponentV2::RagBone::getJointId(void)
    {
        if (nullptr != this->jointCompPtr)
        {
            return this->jointCompPtr->getId();
        }
        return 0;
    }

}; // namespace end