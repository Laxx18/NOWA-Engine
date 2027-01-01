#include "NOWAPrecompiled.h"
#include "PlayerControllerComponents.h"
#include "GameObjectController.h"
#include "InputDeviceComponent.h"
#include "LuaScriptComponent.h"
#include "NodeComponent.h"
#include "PhysicsActiveComponent.h"
#include "PhysicsActiveKinematicComponent.h"
#include "PhysicsMaterialComponent.h"
#include "PhysicsPlayerControllerComponent.h"
#include "PhysicsRagDollComponentV2.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "modules/GameProgressModule.h"
#include "modules/InputDeviceModule.h"
#include "modules/OgreALModule.h"

#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

#include "CameraBehaviorComponents.h"
#include "camera/BasePhysicsCamera.h"
#include "camera/CameraManager.h"
#include "camera/FirstPersonCamera.h"
#include "camera/FollowCamera2D.h"
#include "camera/ThirdPersonCamera.h"

#include "AiComponents.h"
#include "AnimationComponentV2.h"
#include "modules/LuaScriptApi.h"
#include "modules/OgreRecastModule.h"

#include "utilities/AnimationBlenderV2.h"

#include "Animation/OgreSkeletonInstance.h"

namespace NOWA
{
    namespace
    {
        // Name of the render closure, which moves the OpenAL listener with the player (see PlayerControllerComponent::update).
        const Ogre::String SOUND_LISTENER_CLOSURE_NAME = "PlayerControllerComponent_SoundListener";

        // [PlayerDIAG] TEMPORARY. The contact callback knows which game object reported the wall
        // normal, the walking state does not - it only ever receives the normal itself. Keeping
        // the name here rather than on the component avoids a header change for something that
        // is going to be deleted again.
        Ogre::String diagLastWallObjectName = "none";
        Ogre::Vector3 diagLastWallContactPosition = Ogre::Vector3::ZERO;
    }

    using namespace rapidxml;
    using namespace luabind;

    PlayerControllerComponent::AnimationBlenderObserver::AnimationBlenderObserver(luabind::object closureFunction, bool oneTime) : AnimationBlenderV2::IAnimationBlenderObserver(), closureFunction(closureFunction), oneTime(oneTime)
    {
    }

    PlayerControllerComponent::AnimationBlenderObserver::~AnimationBlenderObserver()
    {
    }

    void PlayerControllerComponent::AnimationBlenderObserver::onAnimationFinished(void)
    {
        if (false == this->closureFunction.is_valid())
        {
            return;
        }

        // The closure is COPIED into the command instead of capturing 'this'. The command runs
        // later on the logic thread, and this observer may already be gone by then - an
        // animation finishing is precisely the moment a state change tends to remove it, so a
        // raw 'this' capture would dereference freed memory. Same fix as in
        // PathGoalObserver::onPathGoalReached().
        luabind::object callback = this->closureFunction;

        NOWA::AppStateManager::LogicCommand logicCommand = [callback]()
        {
            try
            {
                luabind::call_function<void>(callback);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;

                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PlayerControllerComponent::AnimationBlenderObserver] Caught error in 'reactOnAnimationFinished' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    bool PlayerControllerComponent::AnimationBlenderObserver::shouldReactOneTime(void) const
    {
        return this->oneTime;
    }

    void PlayerControllerComponent::AnimationBlenderObserver::setNewFunctionName(luabind::object closureFunction, bool oneTime)
    {
        this->closureFunction = closureFunction;
        this->oneTime = oneTime;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////

    PlayerControllerComponent::PlayerControllerComponent() :
        GameObjectComponent(),
        activated(new Variant(PlayerControllerComponent::AttrActivated(), false, this->attributes)),
        rotationSpeed(new Variant(PlayerControllerComponent::AttrRotationSpeed(), 10.0f, this->attributes)),
        goalRadius(new Variant(PlayerControllerComponent::AttrGoalRadius(), 0.5f, this->attributes)),
        animationSpeed(new Variant(PlayerControllerComponent::AttrAnimationSpeed(), 1.0f, this->attributes)),
        acceleration(new Variant(PlayerControllerComponent::AttrAcceleration(), 0.0f, this->attributes)),
        categories(new Variant(PlayerControllerComponent::AttrCategories(), Ogre::String("All"), this->attributes)),
        useStandUp(new Variant(PlayerControllerComponent::AttrUseStandUp(), false, this->attributes)),
        useWallSeparationMode(new Variant(PlayerControllerComponent::AttrWallSeparationMode(), true, this->attributes)),
        pushCategories(new Variant(PlayerControllerComponent::AttrPushCategories(), Ogre::String(""), this->attributes)),
        physicsActiveComponent(nullptr),
        cameraBehaviorComponent(nullptr),
        inputDeviceComponent(nullptr),
        animationBlender(nullptr),
        moveWeight(1.0f),
        jumpWeight(1.0f),
        height(500.0f),
        slope(0.0f),
        priorValidHeight(500.0f),
        normal(Ogre::Vector3::UNIT_SCALE * 100.0f),
        priorValidNormal(Ogre::Vector3::UNIT_SCALE * 100.0f),
        categoriesId(GameObjectController::ALL_CATEGORIES_ID),
        pushCategoriesId(0),
        pushNormal(Ogre::Vector3::ZERO),
        pushTimer(0.0f),
        supportContactTimer(0.0f),
        supportContact(false),
        idle(true),
        canMove(true),
        canJump(false),
        hitGameObjectBelow(nullptr),
        hitGameObjectFront(nullptr),
        hitGameObjectUp(nullptr),
        frontNormal(Ogre::Vector3::ZERO),
        timeFallen(0.0f),
        isFallen(false),
        fallThreshold(0.7f),
        recoveryTime(2.0f),
        actionId(-1),
        actionKeyWasDown(false),
        interactionGameObjectId(0),
        debugWaypointNode(nullptr)
    {
        this->acceleration->setDescription("The acceleration rate, if set to 0, acceleration is disabled and player moves with full speed.");
        this->useStandUp->setDescription("Sets whether to use stand up feature for a player, so that if he fell down, after 2 seconds, he will stand up again.");
        this->useWallSeparationMode->setDescription("Controls how the player is pushed away from walls/obstacles to prevent sticking. The mode casts probes in a full ring around the player (best for free 3D movement/planet worlds).");
        this->pushCategories->setDescription("Categories of bodies the player pushes instead of being blocked by them, e.g. 'Object' for crates. Only bodies with a PhysicsActiveComponent can be pushed. "
                                             "The jump n run controller plays 'Anim Push' meanwhile. Empty: nothing is pushed.");
    }

    PlayerControllerComponent::~PlayerControllerComponent()
    {
        AppStateManager::getSingletonPtr()->getGameObjectController()->removePlayerController(this->gameObjectPtr->getId());

        if (nullptr != this->animationBlender)
        {
            this->animationBlender->deleteAllObservers();
            delete this->animationBlender;
            this->animationBlender = nullptr;
        }
        this->physicsActiveComponent = nullptr;
        this->cameraBehaviorComponent = nullptr;
    }

    void PlayerControllerComponent::deleteDebugData(void)
    {
        if (nullptr != this->debugWaypointNode)
        {
            this->debugWaypointNode->detachAllObjects();

            for (auto it = this->debugWaypointNode->getAttachedObjectIterator().begin(); it != this->debugWaypointNode->getAttachedObjectIterator().end(); ++it)
            {
                this->gameObjectPtr->getSceneManager()->destroyMovableObject(*it);
            }

            NOWA::GraphicsModule::getInstance()->removeTrackedNode(this->debugWaypointNode);
            this->gameObjectPtr->getSceneManager()->destroySceneNode(this->debugWaypointNode);
            this->debugWaypointNode = nullptr;
        }
    }

    void PlayerControllerComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->deleteDebugData();
    }

    void PlayerControllerComponent::onOtherComponentRemoved(unsigned int index)
    {
        auto gameObjectCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponentByIndex(index));
        if (nullptr != gameObjectCompPtr)
        {
            auto inputDeviceCompPtr = boost::dynamic_pointer_cast<InputDeviceComponent>(gameObjectCompPtr);
            if (nullptr != inputDeviceCompPtr)
            {
                this->inputDeviceComponent = nullptr;
            }
        }
    }

    bool PlayerControllerComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RotationSpeed")
        {
            this->setRotationSpeed(XMLConverter::getAttribReal(propertyElement, "data", 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "GoalRadius")
        {
            this->setGoalRadius(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimationSpeed")
        {
            this->setAnimationSpeed(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Acceleration")
        {
            this->setAcceleration(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Categories")
        {
            this->categories->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UseStandUp")
        {
            this->useStandUp->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlayerControllerComponent::AttrWallSeparationMode())
        {
            this->useWallSeparationMode->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Old scenes: the attribute was a string list "Wall Separation Mode" (e.g. "None"). Read it, so it is not reported as unknown
        // and the PushCategories etc. after it are still found. "None" means off, every other mode on.
        else if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Wall Separation Mode")
        {
            this->useWallSeparationMode->setValue("None" != XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PushCategories")
        {
            this->pushCategories->setValue(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    bool PlayerControllerComponent::postInit(void)
    {
        Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr != item)
        {
            this->animationBlender = new NOWA::AnimationBlenderV2(item);
        }
        else
        {
            return false;
        }

        // Component must be dynamic, because it will be moved
        this->gameObjectPtr->setDynamic(true);
        this->gameObjectPtr->getAttribute(GameObject::AttrDynamic())->setVisible(false);

        this->setAnimationSpeed(this->animationSpeed->getReal());

        return true;
    }

    Ogre::Vector3 PlayerControllerComponent::getBlockedWallNormal(void) const
    {
        return this->blockedWallNormal;
    }

    void PlayerControllerComponent::reactOnWallContact(luabind::object closureFunction)
    {
        // Replacing, not appending: calling this repeatedly leaves exactly one reaction.
        this->wallContactClosureFunction = closureFunction;
    }

    bool PlayerControllerComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->blockedWallNormal = Ogre::Vector3::ZERO;
        this->blockedWallTimer = 0.0f;
        this->pushNormal = Ogre::Vector3::ZERO;
        this->pushTimer = 0.0f;
        this->supportContactTimer = 0.0f;
        this->supportContact = false;

        this->setActivated(this->activated->getBool());

        return true;
    }

    bool PlayerControllerComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        if (nullptr != this->animationBlender)
        {
            this->animationBlender->init("", false);
        }

        AppStateManager::getSingletonPtr()->getGameObjectController()->removePlayerController(this->gameObjectPtr->getId());

        // The listener closure of the player (see update). The listener keeps its last position.
        if (this->gameObjectPtr->getName() == AppStateManager::getSingletonPtr()->getGameProgressModule()->getPlayerName())
        {
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(SOUND_LISTENER_CLOSURE_NAME);
        }

        // Removed BEFORE the pointer is cleared: the lambda captures 'this', so it must not
        // outlive this component on a still living physics component.
        if (nullptr != this->physicsActiveComponent)
        {
            this->physicsActiveComponent->removeCppContactCallback();
        }
        this->blockedWallNormal = Ogre::Vector3::ZERO;
        this->blockedWallTimer = 0.0f;
        this->pushNormal = Ogre::Vector3::ZERO;
        this->pushTimer = 0.0f;
        this->supportContactTimer = 0.0f;
        this->supportContact = false;

        // The lua environment is torn down after this, so every closure held here must go
        // with it - a luabind object outliving its lua_State is a crash waiting for the next
        // call.
        this->actionPressedClosureFunction = luabind::object();
        this->actionKeyWasDown = false;
        this->interactionGameObjectId = 0;

        this->cameraBehaviorComponent = nullptr;
        this->physicsActiveComponent = nullptr;
        // Will cause crash in state, input device component shall be existing!
        // this->inputDeviceComponent = nullptr;
        this->moveLockOwner.clear();
        this->jumpWeightOwner.clear();

        this->height = 0.0f;
        this->normal = Ogre::Vector3::ZERO;
        this->frontNormal = Ogre::Vector3::ZERO;
        this->priorValidHeight = 0.0f;
        this->priorValidNormal = Ogre::Vector3::ZERO;
        this->timeFallen = 0.0f;

        AppStateManager::getSingletonPtr()->getOgreRecastModule()->removeDrawnPath();

        this->internalShowDebugData();
        return true;
    }

    void PlayerControllerComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // The recorded wall normal is valid for exactly ONE frame and has to be re-reported
        // by a fresh contact to survive. blockedWallTimer is used as a "was refreshed" FLAG
        // here, not as a duration.
        //
        // It used to be a real countdown, but every arriving contact reloaded it - and a
        // capsule against a wall produces several contact points per physics step, each
        // delivered as its own deferred command. The countdown was therefore refreshed
        // faster than it could run down and effectively never expired: the movement input
        // stayed cancelled long after leaving the wall, and the building could not be
        // approached closer than about a metre until the backlog had drained.
        //
        // The order in the game loop is what makes the flag work: processAll() delivers the
        // contacts BEFORE update() runs, so a contact from this frame is already in when it
        // is consumed here.
        //
        //   frame 1: processAll -> contact sets the flag
        //            update     -> flag is consumed, the normal counts for this frame
        //   frame 2: no contact
        //            update     -> flag is gone, so the normal is cleared
        if (this->blockedWallTimer > 0.0f)
        {
            this->blockedWallTimer = 0.0f;
        }
        else
        {
            this->blockedWallNormal = Ogre::Vector3::ZERO;
        }

        // The same one frame flag for the pushable body.
        if (this->pushTimer > 0.0f)
        {
            this->pushTimer = 0.0f;
        }
        else
        {
            this->pushNormal = Ogre::Vector3::ZERO;
        }

        // The same one frame flag for the floor contact at the feet.
        this->supportContact = this->supportContactTimer > 0.0f;
        this->supportContactTimer = 0.0f;

        // The OpenAL listener stands at the player and looks like the active camera. Otherwise it stays at 0 0 0 for every level: OgreAL
        // attenuates mono sounds by their distance to the listener (reference distance 150, inverse distance), so far from the origin
        // (Level42 at x 550) the short mono speech blips got so quiet that they could not be heard anymore, while stereo sounds (e.g.
        // construct.wav, music) are never attenuated by OpenAL. Registered again every frame, because clearAllClosures (scene load, stall)
        // removes tracked closures. The position is copied into the closure, so the render thread never touches this game object.
        if (false == notSimulating && this->gameObjectPtr->getName() == AppStateManager::getSingletonPtr()->getGameProgressModule()->getPlayerName())
        {
            const Ogre::Vector3 listenerPosition = this->gameObjectPtr->getPosition();
            auto listenerClosure = [listenerPosition](Ogre::Real renderDt)
            {
                OgreAL::Listener* listener = OgreAL::Listener::getSingletonPtr();
                if (nullptr == listener)
                {
                    return;
                }
                listener->setPosition(listenerPosition);

                Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
                if (nullptr != camera)
                {
                    // OgreAL takes -direction as forward (like the z axis of a scene node), the camera looks along its -z axis
                    listener->setDirection(camera->getDerivedOrientation() * Ogre::Vector3::UNIT_Z);
                }
            };
            NOWA::GraphicsModule::getInstance()->updateTrackedClosure(SOUND_LISTENER_CLOSURE_NAME, listenerClosure, false);
        }

        if (false == notSimulating && nullptr != this->physicsActiveComponent /* && true == this->activated->getBool()*/)
        {
            this->setMoveWeight(1.0f);
            this->setJumpWeight(1.0f);

            Ogre::Vector3 playerSize = this->gameObjectPtr->getSize();
            Ogre::Vector3 bottomOffset = this->gameObjectPtr->getBottomOffset();
            Ogre::Vector3 centerOffset = this->gameObjectPtr->getCenterOffset();
            Ogre::Vector3 middleOfPlayer = this->gameObjectPtr->getMiddle();

            // Note on ogrenewt raycast, the startpoint is always the absolute game object position.
            // The root is in the middle of the game object, so we need to move the ray start down to the FEET.
            const Ogre::Real halfHeight = bottomOffset.y;                        // e.g. ~1.0 for a 2m player
            Ogre::Vector3 centerBottom = Ogre::Vector3(0.0f, -halfHeight, 0.0f); // local feet position
            const Ogre::Real fraction = 0.4f;

            bool showDebugData = false;

            // 1. Check objects that are below the player
            // Use feetY + small epsilon, so the ray starts slightly above the feet
            PhysicsActiveComponent::ContactData contactsDataBelow1 = this->physicsActiveComponent->getContactBelow(0, Ogre::Vector3(-playerSize.z * fraction, centerBottom.y + 0.1f, 0.0f), showDebugData, this->categoriesId, true); // y is near feet
            PhysicsActiveComponent::ContactData contactsDataBelow2 = this->physicsActiveComponent->getContactBelow(1, Ogre::Vector3(0.0f, centerBottom.y + 0.1f, playerSize.z * fraction), showDebugData, this->categoriesId, true);  // y is near feet
            PhysicsActiveComponent::ContactData contactsDataBelow3 = this->physicsActiveComponent->getContactBelow(2, Ogre::Vector3(playerSize.z * fraction, centerBottom.y + 0.1f, 0.0f), showDebugData, this->categoriesId, true);  // y is near feet

            // The game object below and the ground normal come from the ray that hit the NEAREST ground (the smallest height), the first ray
            // wins a tie. Level41: landing on the edge of a platform after a jump over a pit, the first ray passed the edge and hit the ICE RAMP
            // down in the pit, while another ray stood on the platform. The height (the smallest of the three) said 'on the ground', but the
            // object and the normal were those of the ramp below: the walking state took the slippery slope as his ground and the ice slide
            // shot him over the platform.
            PhysicsActiveComponent::ContactData* contactsDataBelow[3] = {&contactsDataBelow1, &contactsDataBelow2, &contactsDataBelow3};
            PhysicsActiveComponent::ContactData* nearestContactBelow = nullptr;
            for (PhysicsActiveComponent::ContactData* contactData : contactsDataBelow)
            {
                if (nullptr == contactData->getHitGameObject())
                {
                    continue;
                }
                if (nullptr == nearestContactBelow || contactData->getHeight() < nearestContactBelow->getHeight())
                {
                    nearestContactBelow = contactData;
                }
            }

            this->hitGameObjectBelow = (nullptr != nearestContactBelow) ? nearestContactBelow->getHitGameObject() : nullptr;

            if (500.0f != this->height)
            {
                this->priorValidHeight = this->height;
            }

            if (Ogre::Vector3::UNIT_SCALE * 100.0f != this->normal)
            {
                this->priorValidNormal = this->normal;
            }

            this->height = std::min(contactsDataBelow2.getHeight(), std::min(contactsDataBelow1.getHeight(), contactsDataBelow3.getHeight()));
            this->slope = std::min(contactsDataBelow2.getSlope(), std::min(contactsDataBelow1.getSlope(), contactsDataBelow3.getSlope()));

            // The ground normal is picked from a ray that ACTUALLY HIT something.
            //
            // std::min on Ogre::Vector3 does not do what it looks like: Vector3::operator<
            // only returns true when ALL three components are smaller, which is almost never
            // the case for two surface normals - so std::min simply returned its first
            // argument. A ray that missed reports Vector3::ZERO, and that zero won just as
            // often as a real normal. The slope handling in WalkingStateJumpNRun reads this
            // value, so a wrong normal there sends the player flying off a ramp.
            this->normal = Ogre::Vector3::ZERO;
            if (nullptr != nearestContactBelow)
            {
                this->normal = nearestContactBelow->getNormal();
            }

            // Nothing found below, player must be in air!
            // Attention: the third test was missing its 'nullptr ==', so this branch fired
            // whenever rays 1 and 2 missed but ray 3 HIT - it then threw away the perfectly
            // valid height and normal of ray 3 and replaced them with the previous frame's.
            if (nullptr == contactsDataBelow1.getHitGameObject() && nullptr == contactsDataBelow2.getHitGameObject() && nullptr == contactsDataBelow3.getHitGameObject())
            {
                this->height = this->priorValidHeight; // in in air in any case!
                this->normal = this->priorValidNormal;
            }

            if (nullptr == this->hitGameObjectBelow)
            {
                this->height = this->priorValidHeight;
                this->normal = this->priorValidNormal;
            }

            if (this->height >= 500.0f)
            {
                this->height = 0.0f;
            }

            Ogre::Vector3 gravityDirLocal = this->physicsActiveComponent->getGravityDirection();
            if (gravityDirLocal.isZeroLength())
            {
                gravityDirLocal = Ogre::Vector3::NEGATIVE_UNIT_Y;
            }
            Ogre::Vector3 upDirLocal = -gravityDirLocal.normalisedCopy();

            // Attention: standing on the edge of a block, the three rays below can all pass the block and hit the floor far below (or nothing),
            // so the height said "in the air" while the player was standing on the edge. The walking state then never saw a landing: a salto
            // started in the short flight onto the edge kept playing, upside down on the block, and jumping again was not possible either.
            // The contact callback knows better, it reports the real contact at the feet. When it is there and the player neither rises nor
            // falls, he stands, whatever the rays say. The speed check keeps a flight past an edge (the capsule brushing over the corner) in the air.
            const Ogre::Real groundedHeight = 0.4f;
            if (true == this->supportContact && this->height - bottomOffset.y > groundedHeight)
            {
                const Ogre::Real maxStandingSpeed = 1.0f;
                const Ogre::Real verticalSpeed = this->physicsActiveComponent->getVelocity().dotProduct(upDirLocal);
                if (Ogre::Math::Abs(verticalSpeed) < maxStandingSpeed)
                {
                    this->height = bottomOffset.y;

                    // Level41, the 1 m shaft at x 14 next to the high wall: walking off the edge into the shaft, Lax was pushed
                    // back onto the platform again and again, only a jump got him in. The rays passed the edge and hit the ICE RAMP at the bottom
                    // of the shaft, while this contact said he still stands on the edge. The walking state took the normal of that ramp as his
                    // ground: on a slippery slope the uphill movement (into the shaft) is dropped and he slides downhill (back onto the platform),
                    // and the slope projection rebuilt his vertical speed from a slope he does not stand on. He stands on the edge: flat ground.
                    // Only for this case, where the rays found nothing near the feet. A jump is too fast for it, which is why it worked.
                    this->normal = upDirLocal;
                }
            }

            // Falling through a one way platform (ducked and jumped, see WalkingStateJumpNRun): the rays below still hit the platform while the player sinks
            // through it, so he would count as standing in it and the walking state would hold his vertical speed. That platform is ignored meanwhile.
            if (nullptr != this->hitGameObjectBelow && true == this->physicsActiveComponent->isDroppingThrough() && this->hitGameObjectBelow->getId() == this->physicsActiveComponent->getDropThroughPlatformId())
            {
                this->hitGameObjectBelow = nullptr;
                this->height = bottomOffset.y + 1.0f;
            }

            const Ogre::Vector3 upDir = Ogre::Vector3::UNIT_Y;
            const Ogre::Real minWallAngleDegrees = 75.0f;

            const auto isWallLikeNormal = [minWallAngleDegrees](Ogre::Vector3 normal) -> bool
            {
                if (normal.squaredLength() <= Ogre::Real(0.0001f))
                {
                    return false;
                }

                normal.normalise();
                const Ogre::Real angleFromUp = Ogre::Math::ACos(Ogre::Math::Clamp(normal.dotProduct(Ogre::Vector3::UNIT_Y), -1.0f, 1.0f)).valueDegrees();

                return angleFromUp > minWallAngleDegrees;
            };

            Ogre::Vector3 direction = this->physicsActiveComponent->getOrientation() * this->gameObjectPtr->getDefaultDirection();

            PhysicsActiveComponent::ContactData contactDataFront[3];

            /*contactDataFront[0] = this->physicsActiveComponent->getContactToDirection(1, direction, Ogre::Vector3(0.0f, centerBottom.y + playerSize.y, playerSize.z - 0.2f), 0.0f, 0.1f, showDebugData, this->categoriesId);
            contactDataFront[1] = this->physicsActiveComponent->getContactToDirection(2, direction, Ogre::Vector3(0.0f, 0.2f, playerSize.z - 0.2f), 0.0f, 0.1f, showDebugData, this->categoriesId);
            contactDataFront[2] = this->physicsActiveComponent->getContactToDirection(3, direction, Ogre::Vector3(0.0f, centerBottom.y + (playerSize.y * 0.5f), playerSize.z - 0.2f), 0.0f, 0.1f, showDebugData, this->categoriesId);*/

            const Ogre::Real actionRayLength = 0.5f;

            contactDataFront[0] = this->physicsActiveComponent->getContactToDirection(1, direction, Ogre::Vector3(0.0f, centerBottom.y + playerSize.y, playerSize.z - 0.2f), 0.0f, actionRayLength, showDebugData, this->categoriesId);
            contactDataFront[1] = this->physicsActiveComponent->getContactToDirection(2, direction, Ogre::Vector3(0.0f, 0.2f, playerSize.z - 0.2f), 0.0f, actionRayLength, showDebugData, this->categoriesId);
            contactDataFront[2] = this->physicsActiveComponent->getContactToDirection(3, direction, Ogre::Vector3(0.0f, centerBottom.y + (playerSize.y * 0.5f), playerSize.z - 0.2f), 0.0f, actionRayLength, showDebugData, this->categoriesId);

            this->hitGameObjectFront = nullptr;
            this->frontNormal = Ogre::Vector3::ZERO;

            if (nullptr != contactDataFront[0].getHitGameObject())
            {
                this->hitGameObjectFront = contactDataFront[0].getHitGameObject();
                this->frontNormal = contactDataFront[0].getNormal();
            }
            else if (nullptr != contactDataFront[1].getHitGameObject())
            {
                this->hitGameObjectFront = contactDataFront[1].getHitGameObject();
                this->frontNormal = contactDataFront[1].getNormal();
            }
            else if (nullptr != contactDataFront[2].getHitGameObject())
            {
                this->hitGameObjectFront = contactDataFront[2].getHitGameObject();
                this->frontNormal = contactDataFront[2].getNormal();
            }
            // Wall separation is no longer done with rays.
            //
            // The former Ring3D cast six probes around the player every frame plus a ledge
            // test and a facing fallback, and then fought the wall with push forces - which
            // alternated between the player sticking to walls and being flung away from them.
            // Walls are now reported by the physics CONTACT callback registered in connect(),
            // which is both exact and free: the solver has computed those contacts anyway.
            //
            // What happens with that information is decided there: useWallSeparationMode
            // switches the built-in input blocking on or off, while the lua closure is always
            // fired so a script can react on its own - a ledge grab animation, for instance.

            if (true == this->bShowDebugData)
            {
                /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlayerController-DEBUG] front hit: " + (nullptr != this->hitGameObjectFront ? this->hitGameObjectFront->getName() : Ogre::String("NONE")) +
                                                                                        " normal: " + Ogre::StringConverter::toString(this->frontNormal) + " rayDir: " + Ogre::StringConverter::toString(direction) +
                                                                                        " f0: " + (nullptr != contactDataFront[0].getHitGameObject() ? "HIT" : "miss") + " f1: " + (nullptr != contactDataFront[1].getHitGameObject() ? "HIT" : "miss") +
                                                                                        " f2: " + (nullptr != contactDataFront[2].getHitGameObject() ? "HIT" : "miss"));*/
            }

            this->hitGameObjectUp = nullptr;
            this->hitGameObjectUp = this->physicsActiveComponent->getContactAbove(5, Ogre::Vector3(0.0f, playerSize.y + 0.1f, 0.0f), showDebugData, this->categoriesId, true).getHitGameObject();

            // Deliberately here in the BASE and right after the front rays, so every state
            // and every player controller variant gets the action key for free and always
            // sees this frame's front hit. A state that does not care simply has no closure.
            this->internalHandleActionKey();

            if (true == this->useStandUp->getBool())
            {
                // 90° * threshold (0.7 = 63°)
                Ogre::Real fallThresholdAngle = Ogre::Degree(90.0f * 0.7f).valueDegrees();

                // Gravity up direction (should always be stable)
                Ogre::Vector3 gravityUp = -this->physicsActiveComponent->getGravityDirection();

                // Player's current up vector based on orientation
                Ogre::Vector3 currentPlayerUp = this->physicsActiveComponent->getOrientation() * Ogre::Vector3::UNIT_Y;

                // Compute angle deviation between player's up and gravity up
                Ogre::Real angleDeviation = Ogre::Math::ACos(currentPlayerUp.dotProduct(gravityUp)).valueDegrees();

                // Player is tilted significantly
                if (angleDeviation > fallThresholdAngle)
                {
                    if (false == this->isFallen) // Start counting time
                    {
                        this->timeFallen = 0.0f;
                        this->isFallen = true;
                    }
                    else
                    {
                        timeFallen += dt;               // Accumulate time
                        if (timeFallen >= recoveryTime) // If fallen for 2 seconds
                        {
                            this->standUp();
                            this->isFallen = false; // Reset state
                        }
                    }
                }
                else
                {
                    this->isFallen = false; // Reset if player recovers naturally
                    this->timeFallen = 0.0f;
                }
            }
        }
    }

    void PlayerControllerComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (PlayerControllerComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (PlayerControllerComponent::AttrRotationSpeed() == attribute->getName())
        {
            this->setRotationSpeed(attribute->getReal());
        }
        else if (PlayerControllerComponent::AttrGoalRadius() == attribute->getName())
        {
            this->setGoalRadius(attribute->getReal());
        }
        else if (PlayerControllerComponent::AttrAnimationSpeed() == attribute->getName())
        {
            this->setAnimationSpeed(attribute->getReal());
        }
        else if (PlayerControllerComponent::AttrAcceleration() == attribute->getName())
        {
            this->setAcceleration(attribute->getReal());
        }
        else if (PlayerControllerComponent::AttrCategories() == attribute->getName())
        {
            this->setCategories(attribute->getString());
        }
        else if (PlayerControllerComponent::AttrUseStandUp() == attribute->getName())
        {
            this->setUseStandUp(attribute->getBool());
        }
        else if (PlayerControllerComponent::AttrWallSeparationMode() == attribute->getName())
        {
            this->setUseWallSeparationMode(attribute->getBool());
        }
        else if (PlayerControllerComponent::AttrPushCategories() == attribute->getName())
        {
            this->setPushCategories(attribute->getString());
        }
    }

    void PlayerControllerComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RotationSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->rotationSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "GoalRadius"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->goalRadius->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimationSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animationSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Acceleration"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->acceleration->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Categories"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->categories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseStandUp"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useStandUp->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(PlayerControllerComponent::AttrWallSeparationMode().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useWallSeparationMode->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "PushCategories"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->pushCategories->getString())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String PlayerControllerComponent::getClassName(void) const
    {
        return "PlayerControllerComponent";
    }

    Ogre::String PlayerControllerComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    GameObjectCompPtr PlayerControllerComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PlayerControllerCompPtr clonedCompPtr(boost::make_shared<PlayerControllerComponent>());

        // Do not clone activated, since its no visible and switched manually in game object controller
        // clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setRotationSpeed(this->rotationSpeed->getReal());
        clonedCompPtr->setGoalRadius(this->goalRadius->getReal());
        clonedCompPtr->setAnimationSpeed(this->animationSpeed->getReal());
        clonedCompPtr->setAcceleration(this->acceleration->getReal());
        clonedCompPtr->setCategories(this->categories->getString());
        clonedCompPtr->setUseStandUp(this->useStandUp->getBool());
        clonedCompPtr->setUseWallSeparationMode(this->useWallSeparationMode->getBool());
        clonedCompPtr->setPushCategories(this->pushCategories->getString());

        for (unsigned int i = 0; i < static_cast<unsigned int>(this->animations.size()); i++)
        {
            clonedCompPtr->setAnimationName(this->animations[i]->getListSelectedValue(), i);
        }

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    void PlayerControllerComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);

        // Add the player controller to the player controller component map, but as weak ptr, because game object controller should not hold the life cycle of this components, because the game objects already do, which are
        // also hold shared by the game object controller
        AppStateManager::getSingletonPtr()->getGameObjectController()->addPlayerController(boost::dynamic_pointer_cast<PlayerControllerComponent>(shared_from_this()));

        // Must be done here, because in post init, it may be, that a component does not yet exist, if its added after this component!
        auto physicsPlayerControllerCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsPlayerControllerComponent>());
        if (nullptr == physicsPlayerControllerCompPtr)
        {
            auto physicsActiveCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsActiveComponent>());
            if (nullptr == physicsActiveCompPtr)
            {
                auto physicsActiveKinematicCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsActiveKinematicComponent>());
                if (nullptr == physicsActiveKinematicCompPtr)
                {
                    return;
                }
                else
                {
                    this->physicsActiveComponent = dynamic_cast<PhysicsActiveKinematicComponent*>(physicsActiveKinematicCompPtr.get());
                }
            }
            else
            {
                this->physicsActiveComponent = physicsActiveCompPtr.get();
            }
        }
        else
        {
            this->physicsActiveComponent = dynamic_cast<PhysicsActiveComponent*>(physicsPlayerControllerCompPtr.get());
        }

        // Get optional camera behavior component, for activation in game object controller
        auto cameraBehaviorCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<CameraBehaviorComponent>());
        if (nullptr != cameraBehaviorCompPtr)
        {
            this->cameraBehaviorComponent = cameraBehaviorCompPtr.get();
        }
        else
        {
            this->cameraBehaviorComponent = nullptr;
        }

        if (true == activated)
        {
            // In post init not all game objects are known, and so there are maybe no categories yet, so set the categories here
            this->setCategories(this->categories->getString());
            this->setPushCategories(this->pushCategories->getString());

            this->internalShowDebugData();

            auto inputDeviceCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<InputDeviceComponent>());
            if (nullptr != inputDeviceCompPtr)
            {
                this->inputDeviceComponent = inputDeviceCompPtr.get();

                if (false == this->inputDeviceComponent->hasValidDevice())
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlayerControllerComponent] Cannot use any state, because the InputDeviceComponent has not valid input device set.");
                }
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlayerControllerComponent] Player controller will not work, because an input device component is missing for this game object: " + this->gameObjectPtr->getName());
            }

            if (nullptr != this->physicsActiveComponent)
            {
                // Wall detection through the physics CONTACT callback rather than through rays.
                //
                // Rays can only ever sample a handful of directions, and covering a character
                // properly would need far too many of them to stay cheap. The contact callback on
                // the other hand reports exactly what the solver already computed - every real
                // touch, with its true normal, at no extra cost.
                //
                // The walking state uses the recorded normal to drop the movement input that
                // points into the wall, so running into a wall produces no force at all instead
                // of being fought with an opposing push force.
                this->physicsActiveComponent->setCppContactCallback(
                    [this](GameObjectPtr otherGameObject, const OgreNewt::ContactSnapshot& contactSnapshot)
                    {
                        // Stale contacts are rejected by comparing the CONTACT POINT with
                        // where the player is right now.
                        //
                        // PhysicsActiveComponent::contactCallback() enqueues one deferred
                        // logic command per contact POINT, and a capsule against a building
                        // wall produces many of them per physics step - measured around 30
                        // per logic frame. That backlog keeps arriving for about a second
                        // after the player has already walked away, and every one of those
                        // old reports refreshed the wall normal again. Which is exactly why
                        // backing off and walking forward again left the movement blocked
                        // "for a while": the normal was never stale by the clock, it was
                        // refreshed by a queue that had not drained yet.
                        //
                        // A contact that genuinely touches the player is within roughly his
                        // own size of him; anything further away comes from a position he
                        // has long since left.
                        const Ogre::Real maxContactDistance = this->gameObjectPtr->getSize().length();
                        if (contactSnapshot.position.squaredDistance(this->gameObjectPtr->getPosition()) > maxContactDistance * maxContactDistance)
                        {
                            return;
                        }

                        Ogre::Vector3 contactNormal = contactSnapshot.normal;
                        if (contactNormal.squaredLength() < 0.0001f)
                        {
                            return;
                        }
                        contactNormal.normalise();

                        // The up axis comes from the PHYSICS component, not from world Y.
                        //
                        // On a planet "up" is the radial direction, and a player standing on the side
                        // of the sphere has an up axis that has little to do with world Y. Projecting
                        // out the world Y component then leaves the LOCAL up component inside the
                        // normal - and since the movement input is corrected with
                        // 'directionMove += blockedWallNormal * intoWall', that leftover component is
                        // added straight to the movement and flings the player upwards along the
                        // planet's surface normal.
                        Ogre::Vector3 upAxis = this->physicsActiveComponent->getUp();
                        if (upAxis.squaredLength() < 0.0001f)
                        {
                            upAxis = Ogre::Vector3::UNIT_Y;
                        }
                        else
                        {
                            upAxis.normalise();
                        }

                        // Where the contact lies on the player's capsule, measured in the player's OWN frame.
                        //
                        // The checks below used the world axis aligned box of the body. On a planet the player is tilted (in Minerva standing
                        // on Eri by about 90 degrees against world Y): the box then grows, the half height read from it came out about 0.3 m
                        // too large, and contacts at the lower round end of the capsule (floor seams between the ship parts, door sills, small
                        // edges) passed as walls. Every one of them dropped the movement input towards it: the player got stuck everywhere.
                        // For a capsule the exact geometry is known: segment end0 -> end1 along the rotated local X axis of the shape with
                        // radius0 / radius1 (custom capsule, size z != 0) or one radius (size.x, total length size.y).
                        // outInside: the point touches the capsule (with tolerance); outAboveBottom: height above the centre of the lower
                        // round end (negative = on the lower cap); outBottomRadius: radius of that end.
                        auto capsuleContact = [this, &upAxis](const Ogre::Vector3& worldPoint, bool& outInside, Ogre::Real& outAboveBottom, Ogre::Real& outBottomRadius) -> bool
                        {
                            if ("Capsule" != this->physicsActiveComponent->getCollisionType())
                            {
                                return false;
                            }
                            const Ogre::Vector3 size = this->physicsActiveComponent->getCollisionSize();
                            Ogre::Real radius0 = size.x;
                            Ogre::Real radius1 = size.x;
                            Ogre::Real cylinder = size.y - 2.0f * size.x;
                            if (0.0f != size.z)
                            {
                                radius1 = size.z;
                                cylinder = size.y;
                            }
                            cylinder = std::max(0.0f, cylinder);

                            const Ogre::Quaternion bodyInverse = this->gameObjectPtr->getOrientation().Inverse();
                            const Ogre::Vector3 localPoint = bodyInverse * (worldPoint - this->gameObjectPtr->getPosition());
                            const Ogre::Vector3 localUp = bodyInverse * upAxis;
                            const Ogre::Vector3 axis = MathHelper::getInstance()->degreesToQuat(this->physicsActiveComponent->getCollisionDirection()) * Ogre::Vector3::UNIT_X;
                            const Ogre::Vector3 centre = this->physicsActiveComponent->getCollisionPosition();
                            const Ogre::Vector3 end0 = centre - axis * (cylinder * 0.5f);
                            const Ogre::Vector3 end1 = centre + axis * (cylinder * 0.5f);

                            // Distance to the segment, radius interpolated along it
                            const Ogre::Vector3 segment = end1 - end0;
                            const Ogre::Real segmentLengthSquared = segment.squaredLength();
                            const Ogre::Real t = segmentLengthSquared > 1e-8f ? Ogre::Math::Clamp((localPoint - end0).dotProduct(segment) / segmentLengthSquared, 0.0f, 1.0f) : 0.0f;
                            const Ogre::Vector3 closest = end0 + segment * t;
                            const Ogre::Real radiusAt = radius0 + (radius1 - radius0) * t;
                            const Ogre::Real contactTolerance = 0.05f + 1.0f / 16.0f;
                            outInside = localPoint.distance(closest) <= radiusAt + contactTolerance;

                            const bool end0IsBottom = end0.dotProduct(localUp) <= end1.dotProduct(localUp);
                            const Ogre::Vector3 bottom = true == end0IsBottom ? end0 : end1;
                            outBottomRadius = true == end0IsBottom ? radius0 : radius1;
                            outAboveBottom = (localPoint - bottom).dotProduct(localUp);
                            return true;
                        };

                        // Only steep surfaces count. A floor or a walkable ramp must never block the
                        // movement input, otherwise the player would stop dead on every slope.
                        const Ogre::Real upComponent = contactNormal.dotProduct(upAxis);
                        if (Ogre::Math::Abs(upComponent) > 0.5f)
                        {
                            // But a floor contact at the feet says that the player stands, also where the rays below miss the ground (on an
                            // edge), see update(). The same checks as for a wall below: inside the current collision box (the deferred backlog
                            // still delivers contacts of the take off), at the lower round end of the capsule, and only bodies of the
                            // 'Categories' the rays below use (not e.g. the own weapon).
                            OgreNewt::Body* supportBody = this->physicsActiveComponent->getBody();
                            if (nullptr != supportBody && nullptr != otherGameObject)
                            {
                                const unsigned int otherCategoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->getCategoryId(otherGameObject->getCategory());
                                bool capsuleInside = false;
                                Ogre::Real capsuleAboveBottom = 0.0f;
                                Ogre::Real capsuleBottomRadius = 0.0f;
                                if (0 != (otherCategoryId & this->categoriesId) && true == capsuleContact(contactSnapshot.position, capsuleInside, capsuleAboveBottom, capsuleBottomRadius))
                                {
                                    // At the lower round end: below the centre of its sphere
                                    if (true == capsuleInside && capsuleAboveBottom < 0.0f)
                                    {
                                        this->supportContactTimer = 1.0f;
                                    }
                                }
                                else if (0 != (otherCategoryId & this->categoriesId))
                                {
                                    const Ogre::AxisAlignedBox bodyBox = supportBody->getAABB();
                                    const Ogre::Real boxPadding = 1.0f / 16.0f;
                                    const Ogre::Real contactTolerance = 0.05f;
                                    const Ogre::Vector3 boxHalfSize = bodyBox.getHalfSize();
                                    const Ogre::Vector3 fromCenter = contactSnapshot.position - bodyBox.getCenter();
                                    if (Ogre::Math::Abs(fromCenter.x) <= boxHalfSize.x + contactTolerance && Ogre::Math::Abs(fromCenter.y) <= boxHalfSize.y + contactTolerance && Ogre::Math::Abs(fromCenter.z) <= boxHalfSize.z + contactTolerance)
                                    {
                                        const Ogre::Real capsuleRadius = std::max(0.0f, std::min(boxHalfSize.x, std::min(boxHalfSize.y, boxHalfSize.z)) - boxPadding);
                                        const Ogre::Real halfHeight = Ogre::Math::Abs(upAxis.x) * boxHalfSize.x + Ogre::Math::Abs(upAxis.y) * boxHalfSize.y + Ogre::Math::Abs(upAxis.z) * boxHalfSize.z - boxPadding;
                                        if (fromCenter.dotProduct(upAxis) < -halfHeight + capsuleRadius)
                                        {
                                            this->supportContactTimer = 1.0f;
                                        }
                                    }
                                }
                            }
                            return;
                        }

                        // Only a contact that touches the player NOW and at the side of his body counts as a wall.
                        //
                        // 1) Inside the current collision box. The deferred backlog (see above) still delivers contacts from where the
                        //    player was up to a second ago, and the size check above lets everything within about two meters through. A
                        //    wall the player only passed close by kept blocking the input towards it, so he could not get near it any more.
                        // 2) Not at the lower round end of the capsule. Walking or jumping off the edge of a block, the bottom of the
                        //    capsule rolls over the block's corner: that contact normal tilts from up to sideways and counted as a wall
                        //    as soon as it was steeper than 60 degrees. It blocked the input back towards the block, e.g. jumping up next
                        //    to it and steering onto the platform above. A real wall touches the straight part of the capsule.
                        OgreNewt::Body* playerBody = this->physicsActiveComponent->getBody();
                        bool capsuleInside = false;
                        Ogre::Real capsuleAboveBottom = 0.0f;
                        Ogre::Real capsuleBottomRadius = 0.0f;
                        if (true == capsuleContact(contactSnapshot.position, capsuleInside, capsuleAboveBottom, capsuleBottomRadius))
                        {
                            // Same rule as below in the player's own frame: the straight part only, not the lower cap
                            // (-halfHeight + radius * 0.8 there = 0.2 radius below the centre of the bottom sphere)
                            if (false == capsuleInside || capsuleAboveBottom < -capsuleBottomRadius * 0.2f)
                            {
                                return;
                            }
                        }
                        else if (nullptr != playerBody)
                        {
                            const Ogre::AxisAlignedBox bodyBox = playerBody->getAABB();
                            // Newton pads the box by 1/16 m on every side.
                            const Ogre::Real boxPadding = 1.0f / 16.0f;
                            const Ogre::Real contactTolerance = 0.05f;

                            const Ogre::Vector3 boxCenter = bodyBox.getCenter();
                            const Ogre::Vector3 boxHalfSize = bodyBox.getHalfSize();
                            const Ogre::Vector3 fromCenter = contactSnapshot.position - boxCenter;
                            if (Ogre::Math::Abs(fromCenter.x) > boxHalfSize.x + contactTolerance || Ogre::Math::Abs(fromCenter.y) > boxHalfSize.y + contactTolerance || Ogre::Math::Abs(fromCenter.z) > boxHalfSize.z + contactTolerance)
                            {
                                return;
                            }

                            // The capsule radius is the smallest half extent, its half height the extent along the up axis.
                            const Ogre::Real capsuleRadius = std::max(0.0f, std::min(boxHalfSize.x, std::min(boxHalfSize.y, boxHalfSize.z)) - boxPadding);
                            const Ogre::Real halfHeight = Ogre::Math::Abs(upAxis.x) * boxHalfSize.x + Ogre::Math::Abs(upAxis.y) * boxHalfSize.y + Ogre::Math::Abs(upAxis.z) * boxHalfSize.z - boxPadding;
                            const Ogre::Real contactHeight = fromCenter.dotProduct(upAxis);
                            if (contactHeight < -halfHeight + capsuleRadius * 0.8f)
                            {
                                return;
                            }
                        }

                        Ogre::Vector3 horizontalWallNormal = contactNormal - upAxis * upComponent;
                        if (horizontalWallNormal.squaredLength() < 0.0001f)
                        {
                            return;
                        }
                        horizontalWallNormal.normalise();

                        // Attention: the SIGN of a reported contact normal must not be trusted.
                        //
                        // Newton hands out the normal for the pair (body0, body1), and WHICH of the two ends
                        // up as body0 is decided by the engine, not by us - ndContact::SetBodies swaps them
                        // depending on the inverse masses. Against the static walls and platform blocks
                        // (PhysicsArtifactComponent) the order always came out the same way, so the normal
                        // always pointed from the wall towards the player and everything worked. A DYNAMIC
                        // obstacle like the boss area door (PhysicsActiveComponent, mass 1000 plus a slider
                        // joint) can land in the other order, and then the normal points INTO the door.
                        //
                        // 'intoWall' in WalkingStateJumpNRun is computed against the INVERTED normal, so a
                        // flipped normal cancels exactly the wrong half of the movement: walking into the
                        // door stays allowed and walking AWAY from it is dropped. That is the player gluing
                        // himself to the gate and not getting off it again.
                        //
                        // The geometry settles it without asking the engine: the normal has to point from
                        // the contact point towards the player.
                        Ogre::Vector3 contactToPlayer = this->gameObjectPtr->getPosition() - contactSnapshot.position;
                        contactToPlayer -= upAxis * contactToPlayer.dotProduct(upAxis);
                        if (contactToPlayer.squaredLength() > 0.0001f && horizontalWallNormal.dotProduct(contactToPlayer) < 0.0f)
                        {
                            horizontalWallNormal = -horizontalWallNormal;
                        }

                        // A body of the 'Push Categories' (e.g. a crate) is no wall: the input into it stays, so the player pushes it, and the
                        // walking state plays the push animation. Only a body that can move (PhysicsActiveComponent), a static one stays a wall.
                        bool isPushable = false;
                        if (0 != this->pushCategoriesId && nullptr != otherGameObject)
                        {
                            const unsigned int otherCategoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->getCategoryId(otherGameObject->getCategory());
                            isPushable = 0 != (otherCategoryId & this->pushCategoriesId) && nullptr != NOWA::makeStrongPtr(otherGameObject->getComponent<PhysicsActiveComponent>());
                        }

                        if (true == isPushable)
                        {
                            this->pushNormal = horizontalWallNormal;
                            // Flags the normal as freshly reported, see update().
                            this->pushTimer = 1.0f;
                        }
                        // The BUILT-IN reaction, gated by the attribute: remember the normal so the
                        // walking state drops the movement input pointing into the wall. Switched
                        // off, the player keeps his input and lua decides what happens - which is
                        // what a ledge grab needs, where he should stay put and push off again.
                        else if (true == this->useWallSeparationMode->getBool())
                        {
                            this->blockedWallNormal = horizontalWallNormal;

                            // Flags the normal as freshly reported; update() consumes it and
                            // keeps the normal for exactly one frame, see the comment there.
                            this->blockedWallTimer = 1.0f;
                        }

                        // Always fired, regardless of the attribute.
                        if (true == this->wallContactClosureFunction.is_valid())
                        {
                            try
                            {
                                luabind::call_function<void>(this->wallContactClosureFunction, otherGameObject.get(), horizontalWallNormal);
                            }
                            catch (luabind::error& error)
                            {
                                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                                std::stringstream msg;
                                msg << errorMsg;

                                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PlayerControllerComponent] Caught error in 'reactOnWallContact' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                            }
                        }
                    });
            }
        }

        // Sent event, that this player controller has been activated or deactivated
        boost::shared_ptr<EventDataActivatePlayerController> eventDataActivePlayerController(new EventDataActivatePlayerController(this->activated->getBool()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataActivePlayerController);
    }

    bool PlayerControllerComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void PlayerControllerComponent::internalShowDebugData(void)
    {
        if (nullptr != this->animationBlender)
        {
            // this->animationBlender->setDebugLog(this->bShowDebugData);
        }
        if (false == this->bShowDebugData)
        {
            this->deleteDebugData();
        }
    }

    void PlayerControllerComponent::setRotationSpeed(Ogre::Real rotationSpeed)
    {
        if (rotationSpeed < 5.0f)
        {
            rotationSpeed = 5.0f;
        }
        else if (rotationSpeed > 15.0f)
        {
            rotationSpeed = 15.0f;
        }
        this->rotationSpeed->setValue(rotationSpeed);
    }

    Ogre::Real PlayerControllerComponent::getRotationSpeed(void) const
    {
        return this->rotationSpeed->getReal();
    }

    void PlayerControllerComponent::setGoalRadius(Ogre::Real goalRadius)
    {
        if (goalRadius < 0.2f)
        {
            goalRadius = 0.2f;
        }
        this->goalRadius->setValue(goalRadius);
    }

    Ogre::Real PlayerControllerComponent::getGoalRadius(void) const
    {
        return this->goalRadius->getReal();
    }

    AnimationBlenderV2* PlayerControllerComponent::getAnimationBlender(void) const
    {
        return this->animationBlender;
    }

    PhysicsActiveComponent* PlayerControllerComponent::getPhysicsComponent(void) const
    {
        return this->physicsActiveComponent;
    }

    PhysicsRagDollComponentV2* PlayerControllerComponent::getPhysicsRagDollComponent(void) const
    {
        return dynamic_cast<PhysicsRagDollComponentV2*>(this->physicsActiveComponent);
    }

    void PlayerControllerComponent::lockMovement(const Ogre::String& ownerName, bool lock)
    {
        if (true == lock)
        {
            if (true == this->moveLockOwner.empty())
            {
                this->moveLockOwner = ownerName;
                this->moveWeight = 0.0f;
                this->jumpWeight = 0.0f;
            }
            /*else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlayerControllerComponent] Could not request move weight because there is already an owner: '"
                    + this->moveLockOwner + "'. Please call first lockMovement with false for that owner!");
            }*/
        }
        else
        {
            if (this->moveLockOwner == ownerName)
            {
                this->moveLockOwner.clear();
            }
            /*else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlayerControllerComponent] Could not release move weight because there no such owner name: '"
                    + ownerName + "'.");
            }*/
        }
    }

    void PlayerControllerComponent::setMoveWeight(Ogre::Real moveWeight)
    {
        if (true == this->moveLockOwner.empty())
        {
            this->moveWeight = moveWeight;
            this->jumpWeight = moveWeight;
        }
    }

    Ogre::Real PlayerControllerComponent::getMoveWeight(void) const
    {
        return this->moveWeight;
    }

    void PlayerControllerComponent::setJumpWeight(Ogre::Real jumpWeight)
    {
        if (true == this->moveLockOwner.empty())
        {
            this->jumpWeight = jumpWeight;
        }
    }

    Ogre::Real PlayerControllerComponent::getJumpWeight(void) const
    {
        return this->jumpWeight;
    }

    void PlayerControllerComponent::setIdle(bool idle)
    {
        this->idle = idle;
    }

    bool PlayerControllerComponent::isIdle(void) const
    {
        return this->idle;
    }

    void PlayerControllerComponent::setAnimationSpeed(Ogre::Real animationSpeed)
    {
        if (animationSpeed < 0.0f)
        {
            animationSpeed = 1.0f;
        }
        this->animationSpeed->setValue(animationSpeed);

        if (nullptr != this->gameObjectPtr)
        {
            auto animationCompPtrV2 = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<AnimationComponentV2>());
            if (nullptr != animationCompPtrV2)
            {
                animationCompPtrV2->setSpeed(animationSpeed);
            }

            if (nullptr != this->animationBlender)
            {
                this->animationBlender->setAnimationSpeed(animationSpeed);
            }
        }
    }

    Ogre::Real PlayerControllerComponent::getAnimationSpeed(void) const
    {
        return this->animationSpeed->getReal();
    }

    void PlayerControllerComponent::setAcceleration(Ogre::Real acceleration)
    {
        if (acceleration < 0.0f)
        {
            acceleration = 0.0f;
        }
        this->acceleration->setValue(acceleration);
    }

    Ogre::Real PlayerControllerComponent::getAcceleration(void) const
    {
        return this->acceleration->getReal();
    }

    void PlayerControllerComponent::setCategories(const Ogre::String& categories)
    {
        this->categories->setValue(categories);
        this->categoriesId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(categories);
    }

    Ogre::String PlayerControllerComponent::getCategories(void) const
    {
        return this->categories->getString();
    }

    void PlayerControllerComponent::setUseStandUp(bool useStandUp)
    {
        this->useStandUp->setValue(useStandUp);
    }

    bool PlayerControllerComponent::getUseStandUp(void) const
    {
        return this->useStandUp->getBool();
    }

    void PlayerControllerComponent::setAnimationName(const Ogre::String& name, unsigned int index)
    {
        if (index >= this->animations.size())
        {
            return;
        }
        this->animations[index]->setListSelectedValue(name);
    }

    Ogre::String PlayerControllerComponent::getAnimationName(unsigned int index)
    {
        if (index >= this->animations.size())
        {
            return "";
        }
        return this->animations[index]->getListSelectedValue();
    }

    CameraBehaviorComponent* PlayerControllerComponent::getCameraBehaviorComponent(void) const
    {
        return this->cameraBehaviorComponent;
    }

    InputDeviceComponent* PlayerControllerComponent::getInputDeviceComponent(void) const
    {
        return this->inputDeviceComponent;
    }

    Ogre::Real PlayerControllerComponent::getHeight(void) const
    {
        return this->height;
    }

    Ogre::Vector3 PlayerControllerComponent::getNormal(void) const
    {
        return this->normal;
    }

    Ogre::Real PlayerControllerComponent::getSlope(void) const
    {
        return this->slope;
    }

    GameObject* PlayerControllerComponent::getHitGameObjectBelow(void) const
    {
        return this->hitGameObjectBelow;
    }

    GameObject* PlayerControllerComponent::getHitGameObjectFront(void) const
    {
        return this->hitGameObjectFront;
    }

    GameObject* PlayerControllerComponent::getHitGameObjectUp(void) const
    {
        return this->hitGameObjectUp;
    }

    Ogre::Vector3 PlayerControllerComponent::getFrontNormal(void) const
    {
        return this->frontNormal;
    }

    bool PlayerControllerComponent::getIsFallen(void) const
    {
        return this->isFallen;
    }

    void PlayerControllerComponent::standUp(void)
    {
#if 1
        // Hacks the physics, to let the player stand up
        Ogre::Quaternion uprightRotation = Ogre::Vector3::UNIT_Y.getRotationTo(-this->physicsActiveComponent->getGravityDirection());
        this->physicsActiveComponent->setOrientation(uprightRotation);
#else
        // Hacks the physics, to let the player stand up
        Ogre::Quaternion currentOrientation = this->physicsActiveComponent->getOrientation();
        Ogre::Quaternion targetOrientation = Ogre::Vector3::UNIT_Y.getRotationTo(-this->physicsActiveComponent->getGravityDirection());

        // Interpolate with Slerp (0.1 is the interpolation factor, adjust as needed)
        Ogre::Quaternion smoothOrientation = Ogre::Quaternion::Slerp(0.1f, currentOrientation, targetOrientation, true);

        this->physicsActiveComponent->setOrientation(smoothOrientation);
#endif
    }

    void PlayerControllerComponent::setUseWallSeparationMode(bool useWallSeparationMode)
    {
        this->useWallSeparationMode->setValue(useWallSeparationMode);
    }

    bool PlayerControllerComponent::getUseWallSeparationMode(void) const
    {
        return this->useWallSeparationMode->getBool();
    }

    Ogre::Vector3 PlayerControllerComponent::getPushNormal(void) const
    {
        return this->pushNormal;
    }

    bool PlayerControllerComponent::hasSupportContact(void) const
    {
        return this->supportContact;
    }

    void PlayerControllerComponent::setPushCategories(const Ogre::String& pushCategories)
    {
        this->pushCategories->setValue(pushCategories);
        this->pushCategoriesId = 0;
        if (false == pushCategories.empty())
        {
            this->pushCategoriesId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(pushCategories);
        }
    }

    Ogre::String PlayerControllerComponent::getPushCategories(void) const
    {
        return this->pushCategories->getString();
    }

    void PlayerControllerComponent::reactOnAnimationFinished(luabind::object closureFunction, bool oneTime)
    {
        if (nullptr == this->animationBlender)
        {
            return;
        }

        AnimationBlenderObserver* newObserver = new AnimationBlenderObserver(closureFunction, oneTime);
        this->animationBlender->addAnimationBlenderObserver(newObserver);
    }

    void PlayerControllerComponent::setActionKey(int actionId)
    {
        this->actionId = actionId;
        this->actionKeyWasDown = false;
    }

    int PlayerControllerComponent::getActionKey(void) const
    {
        return this->actionId;
    }

    void PlayerControllerComponent::reactOnActionPressed(luabind::object closureFunction)
    {
        this->actionPressedClosureFunction = closureFunction;
    }

    void PlayerControllerComponent::setInteractionGameObject(GameObject* gameObject)
    {
        this->interactionGameObjectId = (nullptr != gameObject) ? gameObject->getId() : 0;
    }

    GameObject* PlayerControllerComponent::getInteractionGameObject(void) const
    {
        if (0 == this->interactionGameObjectId)
        {
            return nullptr;
        }

        // Resolved on every call instead of caching the pointer: the object can be deleted
        // while a state is still running, and this way the state just sees nil.
        GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->interactionGameObjectId);
        if (nullptr == gameObjectPtr)
        {
            return nullptr;
        }

        return gameObjectPtr.get();
    }

    bool PlayerControllerComponent::isMovementLocked(void) const
    {
        return false == this->moveLockOwner.empty();
    }

    void PlayerControllerComponent::internalHandleActionKey(void)
    {
        // Nothing assigned from lua, or nobody listening: no work at all.
        if (this->actionId < 0 || false == this->actionPressedClosureFunction.is_valid())
        {
            this->actionKeyWasDown = false;
            return;
        }

        if (nullptr == this->inputDeviceComponent || true == this->inputDeviceComponent->isDeviceLocked())
        {
            this->actionKeyWasDown = false;
            return;
        }

        InputDeviceModule* inputDeviceModule = this->inputDeviceComponent->getInputDeviceModule();
        if (nullptr == inputDeviceModule)
        {
            this->actionKeyWasDown = false;
            return;
        }

        // decltype instead of a hard coded enum name, so the action id can be handed in as a
        // plain integer from lua without this file having to know the enum's spelling.
        const bool actionIsDown = inputDeviceModule->isActionDown(static_cast<decltype(NOWA_A_JUMP)>(this->actionId));

        // RISING EDGE only. Holding the key must not fire once per frame - that is the same
        // trap the jump had, where a held key made the player fly.
        if (true == actionIsDown && false == this->actionKeyWasDown)
        {
            // Called directly rather than enqueued: update() already runs on the logic
            // thread, which is the only thread allowed to touch lua. A requestState() from
            // inside this closure is queued anyway, so re-entrancy is not an issue.
            try
            {
                luabind::call_function<void>(this->actionPressedClosureFunction, this->hitGameObjectFront);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;

                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PlayerControllerComponent] Caught error in 'reactOnActionPressed' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        }

        this->actionKeyWasDown = actionIsDown;
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    PlayerControllerJumpNRunComponent::PlayerControllerJumpNRunComponent() :
        PlayerControllerComponent(),
        stateMachine(nullptr),
        animationsCount(16),
        jumpForce(new Variant(PlayerControllerJumpNRunComponent::AttrJumpForce(), 15.0f, this->attributes)),
        doubleJump(new Variant(PlayerControllerJumpNRunComponent::AttrDoubleJump(), false, this->attributes)),
        runAfterWalkTime(new Variant(PlayerControllerJumpNRunComponent::AttrRunAfterWalkTime(), 0.0f, this->attributes)),
        for2D(new Variant(PlayerControllerJumpNRunComponent::AttrFor2D(), false, this->attributes)),
        xJump(new Variant(PlayerControllerJumpNRunComponent::AttrXJump(), false, this->attributes)),
        useAcceleration(new Variant(PlayerControllerJumpNRunComponent::AttrUseAcceleration(), false, this->attributes)),
        accelerationDuration(new Variant(PlayerControllerJumpNRunComponent::AttrAccelerationDuration(), 10.0f, this->attributes)),
        fallSaltoTime(new Variant(PlayerControllerJumpNRunComponent::AttrFallSaltoTime(), 0.0f, this->attributes)),
        canSlide(new Variant(PlayerControllerJumpNRunComponent::AttrCanSlide(), false, this->attributes)),
        useSonic(new Variant(PlayerControllerJumpNRunComponent::AttrUseSonic(), false, this->attributes)),
        slipperyCategories(new Variant(PlayerControllerJumpNRunComponent::AttrSlipperyCategories(), Ogre::String(""), this->attributes)),
        duckWalkSpeed(new Variant(PlayerControllerJumpNRunComponent::AttrDuckWalkSpeed(), 1.5f, this->attributes)),
        duckWalkBone(new Variant(PlayerControllerJumpNRunComponent::AttrDuckWalkBone(), Ogre::String(""), this->attributes)),
        duckWalkWeight(new Variant(PlayerControllerJumpNRunComponent::AttrDuckWalkWeight(), 0.35f, this->attributes)),
        externallyDriven(false),
        accelerationRampResetRequested(false),
        hasStateRequest(false),
        hasChildStateRequest(false),
        moveReleasePending(false)
    {
        this->animations.resize(this->animationsCount);
        this->animations[0] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimIdle1(), std::vector<Ogre::String>(), this->attributes);
        this->animations[0]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[1] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimIdle2(), std::vector<Ogre::String>(), this->attributes);
        this->animations[1]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[2] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimIdle3(), std::vector<Ogre::String>(), this->attributes);
        this->animations[2]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[3] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimWalkNorth(), std::vector<Ogre::String>(), this->attributes);
        this->animations[3]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[4] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimWalkSouth(), std::vector<Ogre::String>(), this->attributes);
        this->animations[4]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[5] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimWalkWest(), std::vector<Ogre::String>(), this->attributes);
        this->animations[5]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[6] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimWalkEast(), std::vector<Ogre::String>(), this->attributes);
        this->animations[6]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[7] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimJumpStart(), std::vector<Ogre::String>(), this->attributes);
        this->animations[7]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[8] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimJumpWalk(), std::vector<Ogre::String>(), this->attributes);
        this->animations[8]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[9] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimHighJumpEnd(), std::vector<Ogre::String>(), this->attributes);
        this->animations[9]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[10] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimJumpEnd(), std::vector<Ogre::String>(), this->attributes);
        this->animations[10]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[11] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimRun(), std::vector<Ogre::String>(), this->attributes);
        this->animations[11]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[12] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimSneak(), std::vector<Ogre::String>(), this->attributes);
        this->animations[12]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[13] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimDuck(), std::vector<Ogre::String>(), this->attributes);
        this->animations[13]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[14] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimSalto(), std::vector<Ogre::String>(), this->attributes);
        this->animations[14]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[15] = new Variant(PlayerControllerJumpNRunComponent::AttrAnimPush(), std::vector<Ogre::String>(), this->attributes);
        this->animations[15]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[15]->setDescription("Played while the player pushes a body of the 'Push Categories', e.g. a crate. 'None': the walk animation is played.");

        this->runAfterWalkTime->setDescription("Specifies the time in seconds at which the player will start to run, after walking without interruption. If set to 0, the player will never run.");
        this->for2D->setDescription("If set to true, in the PhysicsActiveComponent the 'ConstraintAxis' attribute should be set to '0 0 1'. So that the player only can move on x and y axis.");
        this->xJump->setDescription("If set to true, the player may jump an unlimited number of times while in the air (metroid style). Overrides 'Double Jump'. Every air jump does a salto ('Anim Salto').");
        this->useAcceleration->setDescription("If set to true, the player accelerates from the physics component's speed up to its max speed while running without interruption.");
        this->canSlide->setDescription("If set to true, the player slides down a slope while ducking. Can be switched on at runtime, e.g. when the ability has been unlocked.");
        this->useSonic->setDescription("If set to true, the player keeps his full walking speed on slopes and can be carried up steep slopes very fast. "
                                       "If set to false (default), the speed along a slope is the walking speed and an uphill slope makes him slower the steeper it is. Can be switched on at runtime.");
        this->slipperyCategories->setDescription("Categories of slippery ground (ice), separated by spaces, e.g. 'Ice'. On such a slope the player can not walk uphill and slides down, "
                                                 "standing or ducked (ducked faster). Works without 'Can Slide'. Empty switches it off.");
        this->duckWalkSpeed->setConstraints(0.0f, 10.0f);
        this->duckWalkSpeed->setDescription("Speed in m/s of the crouched walk: ducked plus left or right keeps the player ducked (small collision hull) and he walks slowly. "
                                            "The up key or a jump stand him up again. 0 switches it off, then a sideways key ends the duck. Only for 2D.");
        this->duckWalkBone->setDescription("First bone of the chain that mixes the walk clip into the held duck pose during the crouched walk, e.g. the pelvis 'Boy 1 Pelvis' (that bone and all its children). "
                                           "Empty: the walk clip takes all its bones, the player walks upright. Not used, when 'Anim Sneak' is set: that clip is played instead.");
        this->duckWalkWeight->setConstraints(0.0f, 1.0f);
        this->duckWalkWeight->setDescription("How much of the walk clip is mixed into the duck pose during the crouched walk. 0 = only the duck pose, 1 = only the walk. Around 0.35 the knees stay bent and the legs step.");
        this->fallSaltoTime->setDescription("Seconds a flight must last at least (time in the air so far plus the predicted rest), so that the player does a salto. 0 switches the salto off. "
                                            "Only for flights the player did not start with his own jump (spring, being thrown, falling off an edge). The salto starts shortly before the highest point and only with as many whole flips "
                                            "as fit into the rest of the flight, so it is never cut off before the landing. The second jump of 'Double Jump' does a salto when the player is high enough above the ground, "
                                            "every 'XJump' air jump does one. Needs 'Anim Salto' to be set.");
        this->accelerationDuration->setDescription("Seconds of uninterrupted running needed to reach max speed. The ramp is reset by a direction change or by hitting something in front, but deliberately NOT by jumping.");
    }

    PlayerControllerJumpNRunComponent::~PlayerControllerJumpNRunComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlayerControllerJumpNRunComponent] Destructor player controller 3D component for game object: " + this->gameObjectPtr->getName());

        // The state machine deletes the states IT created via registerState. The lua states
        // were created here and handed in as raw pointers, so they are deleted here - and
        // only here, never in disconnect(), because the machine may still point at one.
        if (this->stateMachine)
        {
            delete this->stateMachine;
            this->stateMachine = nullptr;
        }

        for (auto it = this->luaStates.begin(); it != this->luaStates.end(); ++it)
        {
            delete it->second;
            it->second = nullptr;
        }
        this->luaStates.clear();
    }

    bool PlayerControllerJumpNRunComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = PlayerControllerComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "JumpForce")
        {
            this->jumpForce->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DoubleJump")
        {
            this->doubleJump->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RunAfterWalkTime")
        {
            this->runAfterWalkTime->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "For2D")
        {
            this->for2D->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "XJump")
        {
            this->xJump->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UseAcceleration")
        {
            this->useAcceleration->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AccelerationDuration")
        {
            this->accelerationDuration->setValue(XMLConverter::getAttribReal(propertyElement, "data", 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FallSaltoTime")
        {
            this->fallSaltoTime->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CanSlide")
        {
            this->canSlide->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UseSonic")
        {
            this->useSonic->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SlipperyCategories")
        {
            this->setSlipperyCategories(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional: scenes from before the crouched walk do not have these three.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DuckWalkSpeed")
        {
            this->setDuckWalkSpeed(XMLConverter::getAttribReal(propertyElement, "data", 1.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DuckWalkBone")
        {
            this->setDuckWalkBone(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DuckWalkWeight")
        {
            this->setDuckWalkWeight(XMLConverter::getAttribReal(propertyElement, "data", 0.35f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimIdle1")
        {
            this->animations[0]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimIdle2")
        {
            this->animations[1]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimIdle3")
        {
            this->animations[2]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimWalkNorth")
        {
            this->animations[3]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimWalkSouth")
        {
            this->animations[4]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimWalkWest")
        {
            this->animations[5]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimWalkEast")
        {
            this->animations[6]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimJumpStart")
        {
            this->animations[7]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimJumpWalk")
        {
            this->animations[8]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimHighJumpEnd")
        {
            this->animations[9]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimJumpEnd")
        {
            this->animations[10]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimRun")
        {
            this->animations[11]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimSneak")
        {
            this->animations[12]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimDuck")
        {
            this->animations[13]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimSalto")
        {
            this->animations[14]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimPush")
        {
            this->animations[15]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return success;
    }

    GameObjectCompPtr PlayerControllerJumpNRunComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PlayerControllerJumpNRunCompPtr clonedCompPtr(boost::make_shared<PlayerControllerJumpNRunComponent>());

        // Do not clone activated, since its no visible and switched manually in game object controller
        // clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setRotationSpeed(this->rotationSpeed->getReal());
        clonedCompPtr->setGoalRadius(this->goalRadius->getReal());
        clonedCompPtr->setJumpForce(this->jumpForce->getReal());
        clonedCompPtr->setDoubleJump(this->doubleJump->getReal());
        clonedCompPtr->setRunAfterWalkTime(this->runAfterWalkTime->getReal());
        clonedCompPtr->setFor2D(this->for2D->getBool());
        clonedCompPtr->setXJump(this->xJump->getBool());
        clonedCompPtr->setUseAcceleration(this->useAcceleration->getBool());
        clonedCompPtr->setAccelerationDuration(this->accelerationDuration->getReal());
        clonedCompPtr->setFallSaltoTime(this->fallSaltoTime->getReal());
        clonedCompPtr->setCanSlide(this->canSlide->getBool());
        clonedCompPtr->setUseSonic(this->useSonic->getBool());
        clonedCompPtr->setSlipperyCategories(this->slipperyCategories->getString());
        clonedCompPtr->setDuckWalkSpeed(this->duckWalkSpeed->getReal());
        clonedCompPtr->setDuckWalkBone(this->duckWalkBone->getString());
        clonedCompPtr->setDuckWalkWeight(this->duckWalkWeight->getReal());
        clonedCompPtr->setAnimationSpeed(this->animationSpeed->getReal());
        clonedCompPtr->setAcceleration(this->acceleration->getReal());
        clonedCompPtr->setCategories(this->categories->getString());
        clonedCompPtr->setUseStandUp(this->useStandUp->getBool());

        for (unsigned int i = 0; i < static_cast<unsigned int>(this->animations.size()); i++)
        {
            clonedCompPtr->setAnimationName(this->animations[i]->getListSelectedValue(), i);
        }

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool PlayerControllerJumpNRunComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlayerControllerJumpNRunComponent] Init player controller 3D component for game object: " + this->gameObjectPtr->getName());

        Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr != item)
        {
            std::vector<Ogre::String> animationNames;
            // Add also none, so that when choosen, no animation will be done, because it does not exist
            animationNames.emplace_back("None");

            Ogre::SkeletonInstance* skeleton = item->getSkeletonInstance();
            if (nullptr != skeleton)
            {
                for (auto& anim : skeleton->getAnimationsNonConst())
                {
                    animationNames.emplace_back(anim.getName().getFriendlyText());
                }
                // Add all available animation names to list
                for (unsigned short i = 0; i < this->animationsCount; i++)
                {
                    this->animations[i]->setValue(animationNames);
                }
            }
        }

        this->stateMachine = new NOWA::KI::StateMachine<GameObject>(this->gameObjectPtr.get());
        // Both walking states are registered, each under its own key. Which one runs is decided by 'For 2D' when the machine is seeded (setActivated)
        // and when 'For 2D' is changed while it runs (setFor2D). To the outside there is only the one name WalkingStateJumpNRunBase::getName().
        this->stateMachine->registerState<WalkingStateJumpNRun2D>(WalkingStateJumpNRun2D::getStateKey());
        this->stateMachine->registerState<WalkingStateJumpNRun3D>(WalkingStateJumpNRun3D::getStateKey());
        // Mirrored here, because StateMachine has no way to ask whether a name is known:
        // changeState() asserts on an unknown one, and an assert is a poor error message for
        // a typo in a lua script.
        this->cppStateNames.insert(WalkingStateJumpNRunBase::getName());

        return PlayerControllerComponent::postInit();
    }

    bool PlayerControllerJumpNRunComponent::connect(void)
    {
        bool success = PlayerControllerComponent::connect();

        PhysicsPlayerControllerComponent* physicsPlayerControllerComponent = dynamic_cast<PhysicsPlayerControllerComponent*>(this->physicsActiveComponent);
        if (nullptr != physicsPlayerControllerComponent)
        {
            // Deactivates the movement, because internally newtons player body update would run and let the player fall, even he is not active yet via the walking state on a planet
            physicsPlayerControllerComponent->setActivated(false);
        }

        // WalkingStateJumpNRun now drives addTime() itself with movement-derived
        // speed. Tell AnimationComponentV2 to stop self-driving with its default
        // constant speed while this state machine is active.
        auto animationCompPtrV2 = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<AnimationComponentV2>());
        if (nullptr != animationCompPtrV2)
        {
            animationCompPtrV2->setExternallyDriven(true);
        }

        return success;
    }

    bool PlayerControllerJumpNRunComponent::disconnect(void)
    {
        bool success = PlayerControllerComponent::disconnect();

        if (nullptr != this->animationBlender)
        {
            // Attention: resetBlendState() calls setEnabled(false) on the skeleton animations, which erases them from the active animation list of the
            // Ogre::SkeletonInstance. Done here on the logic thread, it raced with SceneManager::updateAllAnimationsThread on the render thread's
            // worker threads: they walked a list that was just changed and crashed in SkeletonAnimation::_applyAnimation (this = 0xFFFFFFFFFFFFFFFF),
            // mostly when stopping the simulation. So it runs on the render thread, between two frames, like AnimationComponentV2::resetAnimation.
            AnimationBlenderV2* animationBlender = this->animationBlender;
            NOWA::GraphicsModule::RenderCommand renderCommand = [animationBlender]()
            {
                // animationBlender->clearAnimations();
                animationBlender->resetBlendState();
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlayerControllerJumpNRunComponent::disconnect::resetBlendState");
            // Reset animation to T-Pose (does its own render command)
            this->animationBlender->setSourceEnabled(false);
        }

        // Hand control of addTime() back to AnimationComponentV2's default drive.
        auto animationCompPtrV2 = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<AnimationComponentV2>());
        if (nullptr != animationCompPtrV2)
        {
            animationCompPtrV2->setExternallyDriven(false);
        }

        if (nullptr != this->stateMachine->getCurrentState())
        {
            this->stateMachine->getCurrentState()->exit(this->gameObjectPtr.get());
        }

        // The lua states are NOT deleted here, only emptied. The state machine still holds
        // whatever it had as current and previous state, and deleting those would leave it
        // with dangling pointers until the next activation. An empty table simply makes the
        // state a no-op, and a reconnecting script fills it again via registerLuaState().
        for (auto it = this->luaStates.begin(); it != this->luaStates.end(); ++it)
        {
            if (nullptr != it->second)
            {
                it->second->setStateTable(luabind::object());
            }
        }

        this->stateChangedClosureFunction = luabind::object();
        this->hasStateRequest = false;
        this->requestedStateName.clear();
        this->currentStateName.clear();
        this->previousStateName.clear();
        this->hasChildStateRequest = false;
        this->requestedChildStateName.clear();
        this->currentChildStateName.clear();

        PhysicsPlayerControllerComponent* physicsPlayerControllerComponent = dynamic_cast<PhysicsPlayerControllerComponent*>(this->physicsActiveComponent);
        if (nullptr != physicsPlayerControllerComponent)
        {
            // Deactivates the movement, because internally newtons player body update would run and let the player fall, even he is not active yet via the walking state on a planet
            physicsPlayerControllerComponent->setActivated(false);
        }

        return success;
    }

    void PlayerControllerJumpNRunComponent::update(Ogre::Real dt, bool notSimulating)
    {
        PlayerControllerComponent::update(dt, notSimulating);
        if (false == notSimulating /* && true == this->activated->getBool()*/)
        {
            // Applied BEFORE the state runs, never from inside it. A state change requested
            // from a lua closure can arrive while the current state is halfway through its
            // own update, and switching right there would call exit() on a state that is
            // still running.
            this->internalApplyStateRequest();
            this->internalApplyChildStateRequest();

            this->stateMachine->update(dt);
        }
    }

    void PlayerControllerJumpNRunComponent::actualizeValue(Variant* attribute)
    {
        PlayerControllerComponent::actualizeValue(attribute);

        if (PlayerControllerJumpNRunComponent::AttrJumpForce() == attribute->getName())
        {
            this->setJumpForce(attribute->getReal());
        }
        else if (PlayerControllerJumpNRunComponent::AttrDoubleJump() == attribute->getName())
        {
            this->setDoubleJump(attribute->getBool());
        }
        else if (PlayerControllerJumpNRunComponent::AttrRunAfterWalkTime() == attribute->getName())
        {
            this->setRunAfterWalkTime(attribute->getReal());
        }
        else if (PlayerControllerJumpNRunComponent::AttrFor2D() == attribute->getName())
        {
            this->setFor2D(attribute->getBool());
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimIdle1() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 0);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimIdle2() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 1);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimIdle3() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 2);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimWalkNorth() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 3);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimWalkSouth() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 4);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimWalkWest() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 5);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimWalkEast() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 6);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimJumpStart() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 7);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimJumpWalk() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 8);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimHighJumpEnd() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 9);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimJumpEnd() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 10);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimRun() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 11);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimSneak() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 12);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimDuck() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 13);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimSalto() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 14);
        }
        else if (PlayerControllerJumpNRunComponent::AttrAnimPush() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 15);
        }
        else if (PlayerControllerJumpNRunComponent::AttrFallSaltoTime() == attribute->getName())
        {
            this->setFallSaltoTime(attribute->getReal());
        }
        else if (PlayerControllerJumpNRunComponent::AttrCanSlide() == attribute->getName())
        {
            this->setCanSlide(attribute->getBool());
        }
        else if (PlayerControllerJumpNRunComponent::AttrUseSonic() == attribute->getName())
        {
            this->setUseSonic(attribute->getBool());
        }
        else if (PlayerControllerJumpNRunComponent::AttrSlipperyCategories() == attribute->getName())
        {
            this->setSlipperyCategories(attribute->getString());
        }
        else if (PlayerControllerJumpNRunComponent::AttrDuckWalkSpeed() == attribute->getName())
        {
            this->setDuckWalkSpeed(attribute->getReal());
        }
        else if (PlayerControllerJumpNRunComponent::AttrDuckWalkBone() == attribute->getName())
        {
            this->setDuckWalkBone(attribute->getString());
        }
        else if (PlayerControllerJumpNRunComponent::AttrDuckWalkWeight() == attribute->getName())
        {
            this->setDuckWalkWeight(attribute->getReal());
        }
    }

    void PlayerControllerJumpNRunComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        PlayerControllerComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "JumpForce"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->jumpForce->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DoubleJump"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->doubleJump->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RunAfterWalkTime"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->runAfterWalkTime->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "For2D"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->for2D->getBool())));
        propertiesXML->append_node(propertyXML);

        // Written right after For2D, matching the order init() parses them in - that parser
        // walks the properties sequentially, so the two have to agree.
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "XJump"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->xJump->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseAcceleration"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useAcceleration->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AccelerationDuration"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->accelerationDuration->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FallSaltoTime"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fallSaltoTime->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CanSlide"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->canSlide->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseSonic"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useSonic->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SlipperyCategories"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->slipperyCategories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DuckWalkSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->duckWalkSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DuckWalkBone"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->duckWalkBone->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DuckWalkWeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->duckWalkWeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimIdle1"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[0]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimIdle2"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[1]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimIdle3"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[2]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimWalkNorth"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[3]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimWalkSouth"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[4]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimWalkWest"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[5]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimWalkEast"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[6]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimJumpStart"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[7]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimJumpWalk"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[8]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimHighJumpEnd"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[9]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimJumpEnd"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[10]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimRun"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[11]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimSneak"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[12]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimDuck"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[13]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimSalto"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[14]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimPush"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[15]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);
    }

    void PlayerControllerJumpNRunComponent::setActivated(bool activated)
    {
        PlayerControllerComponent::setActivated(activated);

        if (true == activated)
        {
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_IDLE_1, this->animations[0]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_IDLE_2, this->animations[1]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_IDLE_3, this->animations[2]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_WALK_NORTH, this->animations[3]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_WALK_SOUTH, this->animations[4]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_WALK_WEST, this->animations[5]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_WALK_EAST, this->animations[6]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_JUMP_START, this->animations[7]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_JUMP_WALK, this->animations[8]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_HIGH_JUMP_END, this->animations[9]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_JUMP_END, this->animations[10]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_RUN, this->animations[11]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_SNEAK, this->animations[12]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_DUCK, this->animations[13]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_SALTO, this->animations[14]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_PUSH, this->animations[15]->getListSelectedValue());

            this->animationBlender->init(NOWA::AnimationBlenderV2::ANIM_IDLE_1);

            // setCurrentState() only enters, it never exits - that is exactly what is wanted
            // for seeding the machine. Every later switch goes through requestState(), which
            // uses changeState() and therefore gets a proper exit / enter pair.
            this->stateMachine->setCurrentState(this->getWalkingStateKey());
            this->currentStateName = WalkingStateJumpNRunBase::getName();
            this->previousStateName.clear();

            // Activated = the scene (re)starts, e.g. after a level change. A left/right still held from the previous scene must be
            // released once before it moves the player again.
            this->moveReleasePending = true;
            this->hasStateRequest = false;
        }
    }

    KI::StateMachine<GameObject>* PlayerControllerJumpNRunComponent::getStateMaschine(void) const
    {
        return this->stateMachine;
    }

    bool PlayerControllerJumpNRunComponent::isMoveReleasePending(void) const
    {
        return this->moveReleasePending;
    }

    void PlayerControllerJumpNRunComponent::setMoveReleasePending(bool moveReleasePending)
    {
        this->moveReleasePending = moveReleasePending;
    }

    void PlayerControllerJumpNRunComponent::setJumpForce(Ogre::Real jumpForce)
    {
        this->jumpForce->setValue(jumpForce);
    }

    Ogre::Real PlayerControllerJumpNRunComponent::getJumpForce(void) const
    {
        return this->jumpForce->getReal();
    }

    void PlayerControllerJumpNRunComponent::setDoubleJump(bool doubleJump)
    {
        this->doubleJump->setValue(doubleJump);
    }

    bool PlayerControllerJumpNRunComponent::getDoubleJump(void) const
    {
        return this->doubleJump->getBool();
    }

    void PlayerControllerJumpNRunComponent::setRunAfterWalkTime(Ogre::Real runAfterWalkTime)
    {
        this->runAfterWalkTime->setValue(runAfterWalkTime);
    }

    Ogre::Real PlayerControllerJumpNRunComponent::getRunAfterWalkTime(void) const
    {
        return this->runAfterWalkTime->getReal();
    }

    void PlayerControllerJumpNRunComponent::setFor2D(bool for2D)
    {
        const bool changed = for2D != this->for2D->getBool();
        this->for2D->setValue(for2D);

        // Switched while the player walks: the other walking state takes over at once (exit / enter), the name stays WalkingStateJumpNRun.
        if (true == changed && nullptr != this->stateMachine && nullptr != this->stateMachine->getCurrentState() && WalkingStateJumpNRunBase::getName() == this->currentStateName)
        {
            this->stateMachine->changeState(this->getWalkingStateKey());
        }
    }

    Ogre::String PlayerControllerJumpNRunComponent::getWalkingStateKey(void) const
    {
        return (true == this->for2D->getBool()) ? WalkingStateJumpNRun2D::getStateKey() : WalkingStateJumpNRun3D::getStateKey();
    }

    Ogre::String PlayerControllerJumpNRunComponent::toMachineStateName(const Ogre::String& stateName) const
    {
        if (WalkingStateJumpNRunBase::getName() == stateName)
        {
            return this->getWalkingStateKey();
        }
        return stateName;
    }

    bool PlayerControllerJumpNRunComponent::getIsFor2D(void) const
    {
        return this->for2D->getBool();
    }

    void PlayerControllerJumpNRunComponent::setXJump(bool xJump)
    {
        this->xJump->setValue(xJump);
    }

    bool PlayerControllerJumpNRunComponent::getXJump(void) const
    {
        return this->xJump->getBool();
    }

    void PlayerControllerJumpNRunComponent::setUseAcceleration(bool useAcceleration)
    {
        this->useAcceleration->setValue(useAcceleration);
    }

    bool PlayerControllerJumpNRunComponent::getUseAcceleration(void) const
    {
        return this->useAcceleration->getBool();
    }

    void PlayerControllerJumpNRunComponent::setAccelerationDuration(Ogre::Real accelerationDuration)
    {
        if (accelerationDuration < 0.1f)
        {
            // Guards the division in the ramp below and keeps a value of zero from meaning
            // "instantly at max speed", which would make the attribute pointless.
            accelerationDuration = 0.1f;
        }
        this->accelerationDuration->setValue(accelerationDuration);
    }

    Ogre::Real PlayerControllerJumpNRunComponent::getAccelerationDuration(void) const
    {
        return this->accelerationDuration->getReal();
    }

    void PlayerControllerJumpNRunComponent::resetAccelerationRamp(void)
    {
        this->accelerationRampResetRequested = true;
    }

    bool PlayerControllerJumpNRunComponent::consumeAccelerationRampReset(void)
    {
        const bool requested = this->accelerationRampResetRequested;
        this->accelerationRampResetRequested = false;
        return requested;
    }

    void PlayerControllerJumpNRunComponent::setFallSaltoTime(Ogre::Real fallSaltoTime)
    {
        if (fallSaltoTime < 0.0f)
        {
            fallSaltoTime = 0.0f;
        }
        this->fallSaltoTime->setValue(fallSaltoTime);
    }

    Ogre::Real PlayerControllerJumpNRunComponent::getFallSaltoTime(void) const
    {
        return this->fallSaltoTime->getReal();
    }

    void PlayerControllerJumpNRunComponent::setCanSlide(bool canSlide)
    {
        this->canSlide->setValue(canSlide);
    }

    bool PlayerControllerJumpNRunComponent::getCanSlide(void) const
    {
        return this->canSlide->getBool();
    }

    void PlayerControllerJumpNRunComponent::setUseSonic(bool useSonic)
    {
        this->useSonic->setValue(useSonic);
    }

    bool PlayerControllerJumpNRunComponent::getUseSonic(void) const
    {
        return this->useSonic->getBool();
    }

    void PlayerControllerJumpNRunComponent::setSlipperyCategories(const Ogre::String& slipperyCategories)
    {
        this->slipperyCategories->setValue(slipperyCategories);
        this->slipperyCategoryNames = Ogre::StringUtil::split(slipperyCategories, " ,;");
    }

    Ogre::String PlayerControllerJumpNRunComponent::getSlipperyCategories(void) const
    {
        return this->slipperyCategories->getString();
    }

    void PlayerControllerJumpNRunComponent::setDuckWalkSpeed(Ogre::Real duckWalkSpeed)
    {
        if (duckWalkSpeed < 0.0f)
        {
            duckWalkSpeed = 0.0f;
        }
        this->duckWalkSpeed->setValue(duckWalkSpeed);
    }

    Ogre::Real PlayerControllerJumpNRunComponent::getDuckWalkSpeed(void) const
    {
        return this->duckWalkSpeed->getReal();
    }

    void PlayerControllerJumpNRunComponent::setDuckWalkBone(const Ogre::String& duckWalkBone)
    {
        this->duckWalkBone->setValue(duckWalkBone);
    }

    Ogre::String PlayerControllerJumpNRunComponent::getDuckWalkBone(void) const
    {
        return this->duckWalkBone->getString();
    }

    void PlayerControllerJumpNRunComponent::setDuckWalkWeight(Ogre::Real duckWalkWeight)
    {
        this->duckWalkWeight->setValue(Ogre::Math::Clamp(duckWalkWeight, 0.0f, 1.0f));
    }

    Ogre::Real PlayerControllerJumpNRunComponent::getDuckWalkWeight(void) const
    {
        return this->duckWalkWeight->getReal();
    }

    bool PlayerControllerJumpNRunComponent::isSlipperyGround(GameObject* gameObject) const
    {
        if (nullptr == gameObject || true == this->slipperyCategoryNames.empty())
        {
            return false;
        }

        const Ogre::String category = gameObject->getCategory();
        for (const Ogre::String& slipperyCategory : this->slipperyCategoryNames)
        {
            if (slipperyCategory == category)
            {
                return true;
            }
        }
        return false;
    }

    void PlayerControllerJumpNRunComponent::setExternallyDriven(bool externallyDriven)
    {
        this->externallyDriven = externallyDriven;
    }

    bool PlayerControllerJumpNRunComponent::getExternallyDriven(void) const
    {
        return this->externallyDriven;
    }

    void PlayerControllerJumpNRunComponent::reactOnDirectionChanged(luabind::object closureFunction)
    {
        // Replacing, not appending: calling this repeatedly leaves exactly one reaction.
        this->directionChangedClosureFunction = closureFunction;
    }

    void PlayerControllerJumpNRunComponent::reactOnJump(luabind::object closureFunction)
    {
        this->jumpClosureFunction = closureFunction;
    }

    void PlayerControllerJumpNRunComponent::reactOnLand(luabind::object closureFunction)
    {
        this->landClosureFunction = closureFunction;
    }

    void PlayerControllerJumpNRunComponent::reactOnAccelerationChanged(luabind::object closureFunction)
    {
        this->accelerationChangedClosureFunction = closureFunction;
    }

    luabind::object PlayerControllerJumpNRunComponent::getDirectionChangedClosure(void) const
    {
        return this->directionChangedClosureFunction;
    }

    luabind::object PlayerControllerJumpNRunComponent::getJumpClosure(void) const
    {
        return this->jumpClosureFunction;
    }

    luabind::object PlayerControllerJumpNRunComponent::getLandClosure(void) const
    {
        return this->landClosureFunction;
    }

    luabind::object PlayerControllerJumpNRunComponent::getAccelerationChangedClosure(void) const
    {
        return this->accelerationChangedClosureFunction;
    }

    void PlayerControllerJumpNRunComponent::registerLuaState(const Ogre::String& stateName, luabind::object stateTable)
    {
        if (true == stateName.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlayerControllerJumpNRunComponent] 'registerLuaState' called with an empty name for game object: " + this->gameObjectPtr->getName());
            return;
        }

        if (this->cppStateNames.find(stateName) != this->cppStateNames.cend())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[PlayerControllerJumpNRunComponent] 'registerLuaState' cannot use the name '" + stateName + "', it already belongs to a C++ state. Game object: " + this->gameObjectPtr->getName());
            return;
        }

        auto it = this->luaStates.find(stateName);
        if (it != this->luaStates.cend())
        {
            // Only the table is swapped. The instance itself must survive, because the state
            // machine may be pointing at it right now - and a script reload registers the
            // very same names again.
            it->second->setStateTable(stateTable);
            return;
        }

        LuaPlayerState* luaPlayerState = new LuaPlayerState();
        luaPlayerState->setStateName(stateName);
        luaPlayerState->setStateTable(stateTable);

        this->luaStates.emplace(stateName, luaPlayerState);
    }

    void PlayerControllerJumpNRunComponent::requestState(const Ogre::String& stateName)
    {
        if (true == stateName.empty())
        {
            return;
        }

        // Validated HERE and not when the request is applied, so the error appears while the
        // calling lua function is still on the stack and the script line is obvious.
        const bool isLuaState = (this->luaStates.find(stateName) != this->luaStates.cend());
        const bool isCppState = (this->cppStateNames.find(stateName) != this->cppStateNames.cend());

        if (false == isLuaState && false == isCppState)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[PlayerControllerJumpNRunComponent] 'requestState' got the unknown state name '" + stateName + "'. Register a lua state with 'registerLuaState' first. Game object: " + this->gameObjectPtr->getName());
            return;
        }

        this->requestedStateName = stateName;
        this->hasStateRequest = true;
    }

    void PlayerControllerJumpNRunComponent::requestPreviousState(void)
    {
        if (true == this->previousStateName.empty())
        {
            return;
        }

        // Deliberately not StateMachine::revertToPreviousState(): that one forwards to the
        // pointer overload of changeState() and dereferences the previous state without a
        // null check, so it crashes on the very first call after activation.
        this->requestState(this->previousStateName);
    }

    Ogre::String PlayerControllerJumpNRunComponent::getCurrentStateName(void) const
    {
        return this->currentStateName;
    }

    Ogre::String PlayerControllerJumpNRunComponent::getPreviousStateName(void) const
    {
        return this->previousStateName;
    }

    bool PlayerControllerJumpNRunComponent::isInState(const Ogre::String& stateName) const
    {
        return this->currentStateName == stateName;
    }

    void PlayerControllerJumpNRunComponent::reactOnStateChanged(luabind::object closureFunction)
    {
        this->stateChangedClosureFunction = closureFunction;
    }

    void PlayerControllerJumpNRunComponent::requestChildState(const Ogre::String& stateName)
    {
        if (true == stateName.empty())
        {
            return;
        }

        const bool isLuaState = (this->luaStates.find(stateName) != this->luaStates.cend());
        const bool isCppState = (this->cppStateNames.find(stateName) != this->cppStateNames.cend());

        if (false == isLuaState && false == isCppState)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[PlayerControllerJumpNRunComponent] 'requestChildState' got the unknown state name '" + stateName + "'. Register a lua state with 'registerLuaState' first. Game object: " + this->gameObjectPtr->getName());
            return;
        }

        this->requestedChildStateName = stateName;
        this->hasChildStateRequest = true;
    }

    void PlayerControllerJumpNRunComponent::requestEndChildState(void)
    {
        // An empty name is the request to end it, which keeps this on the same queued path as
        // everything else instead of touching the state machine from wherever this was called.
        this->requestedChildStateName.clear();
        this->hasChildStateRequest = true;
    }

    Ogre::String PlayerControllerJumpNRunComponent::getCurrentChildStateName(void) const
    {
        return this->currentChildStateName;
    }

    void PlayerControllerJumpNRunComponent::internalApplyChildStateRequest(void)
    {
        if (false == this->hasChildStateRequest)
        {
            return;
        }

        this->hasChildStateRequest = false;

        if (nullptr == this->stateMachine)
        {
            return;
        }

        const Ogre::String newChildStateName = this->requestedChildStateName;

        // Attention: requesting the state that is ALREADY running is deliberately not skipped
        // here, unlike in internalApplyStateRequest().
        //
        // A child state is a one shot by nature - a swing, a gesture - and re-requesting it
        // means "do it again", not "nothing to do". It is restarted properly, so exit() runs
        // before enter() and whatever the state locked or announced is released first.
        //
        // This is only reached through an explicit requestChildState() call, so nothing
        // restarts the state behind the caller's back.
        if (true == newChildStateName.empty())
        {
            this->stateMachine->endChildState();
            this->currentChildStateName.clear();
            return;
        }

        auto luaIt = this->luaStates.find(newChildStateName);
        if (luaIt != this->luaStates.cend())
        {
            this->stateMachine->setChildState(luaIt->second);
        }
        else
        {
            this->stateMachine->setChildState(this->toMachineStateName(newChildStateName));
        }

        this->currentChildStateName = newChildStateName;
    }

    void PlayerControllerJumpNRunComponent::internalApplyStateRequest(void)
    {
        if (false == this->hasStateRequest)
        {
            return;
        }

        this->hasStateRequest = false;

        if (nullptr == this->stateMachine)
        {
            return;
        }

        const Ogre::String newStateName = this->requestedStateName;
        if (newStateName == this->currentStateName)
        {
            return;
        }

        // StateMachine::changeState() calls exit() on the current state without checking it
        // for null, so the machine has to be running before anything can be switched. It
        // normally is - setActivated() seeds it - but a request that arrives before that
        // would otherwise take the whole game down.
        if (nullptr == this->stateMachine->getCurrentState())
        {
            this->stateMachine->setCurrentState(this->getWalkingStateKey());
            this->currentStateName = WalkingStateJumpNRunBase::getName();

            if (newStateName == this->currentStateName)
            {
                return;
            }
        }

        const Ogre::String oldStateName = this->currentStateName;

        auto luaIt = this->luaStates.find(newStateName);
        if (luaIt != this->luaStates.cend())
        {
            // The pointer overload: this is what lets a lua backed state live in the same
            // machine as the C++ ones, even though registerState() can only ever default
            // construct its instances.
            this->stateMachine->changeState(luaIt->second);
        }
        else
        {
            this->stateMachine->changeState(this->toMachineStateName(newStateName));
        }

        this->previousStateName = oldStateName;
        this->currentStateName = newStateName;

        if (true == this->stateChangedClosureFunction.is_valid())
        {
            // Called directly: update() is already on the logic thread. A requestState() from
            // inside this closure is queued for the next frame, so it cannot re-enter here.
            try
            {
                luabind::call_function<void>(this->stateChangedClosureFunction, oldStateName, newStateName);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;

                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PlayerControllerJumpNRunComponent] Caught error in 'reactOnStateChanged' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        }
    }

    Ogre::String PlayerControllerJumpNRunComponent::getClassName(void) const
    {
        return "PlayerControllerJumpNRunComponent";
    }

    Ogre::String PlayerControllerJumpNRunComponent::getParentClassName(void) const
    {
        return "PlayerControllerComponent";
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////////

    PlayerControllerJumpNRunLuaComponent::PlayerControllerJumpNRunLuaComponent() :
        PlayerControllerComponent(),
        luaStateMachine(nullptr),
        startStateName(new Variant(PlayerControllerJumpNRunLuaComponent::AttrStartStateName(), "MyState", this->attributes))
    {
    }

    PlayerControllerJumpNRunLuaComponent::~PlayerControllerJumpNRunLuaComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlayerControllerJumpNRunLuaComponent] Destructor player controller 3D Lua component for game object: " + this->gameObjectPtr->getName());

        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &PlayerControllerJumpNRunLuaComponent::handleLuaScriptConnected), EventDataLuaScriptConnected::getStaticEventType());

        if (this->luaStateMachine)
        {
            delete this->luaStateMachine;
            this->luaStateMachine = nullptr;
        }
    }

    bool PlayerControllerJumpNRunLuaComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = PlayerControllerComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "StartStateName")
        {
            this->startStateName->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &PlayerControllerJumpNRunLuaComponent::handleLuaScriptConnected), EventDataLuaScriptConnected::getStaticEventType());

        return success;
    }

    GameObjectCompPtr PlayerControllerJumpNRunLuaComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PlayerControllerJumpNRunLuaCompPtr clonedCompPtr(boost::make_shared<PlayerControllerJumpNRunLuaComponent>());

        // Do not clone activated, since its no visible and switched manually in game object controller
        // clonedCompPtr->setActivated(this->activated->getBool());

        clonedCompPtr->setRotationSpeed(this->rotationSpeed->getReal());
        clonedCompPtr->setGoalRadius(this->goalRadius->getReal());
        clonedCompPtr->setAnimationSpeed(this->animationSpeed->getReal());
        clonedCompPtr->setAcceleration(this->acceleration->getReal());
        clonedCompPtr->setCategories(this->categories->getString());
        clonedCompPtr->setUseStandUp(this->useStandUp->getBool());

        clonedCompPtr->setStartStateName(this->startStateName->getString());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool PlayerControllerJumpNRunLuaComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlayerControllerJumpNRunLuaComponent] Init player controller 3D Lua component for game object: " + this->gameObjectPtr->getName());

        this->luaStateMachine = new LuaStateMachine<GameObject>(this->gameObjectPtr.get());

        return PlayerControllerComponent::postInit();
    }

    bool PlayerControllerJumpNRunLuaComponent::connect(void)
    {
        bool success = PlayerControllerComponent::connect();

        return success;
    }

    void PlayerControllerJumpNRunLuaComponent::handleLuaScriptConnected(NOWA::EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataLuaScriptConnected> castEventData = boost::static_pointer_cast<EventDataLuaScriptConnected>(eventData);
        // Found the game object
        if (this->gameObjectPtr->getId() == castEventData->getGameObjectId())
        {
            // Call enter on the start state
            if (nullptr != this->gameObjectPtr->getLuaScript())
            {
                // http://www.allacrost.org/wiki/index.php?title=Scripting_Engine

                this->gameObjectPtr->getLuaScript()->setInterfaceFunctionsTemplate("\n" + this->startStateName->getString() +
                                                                                   " = { };\n"
                                                                                   "aiLuaComponent = nil;\n\n" +
                                                                                   this->startStateName->getString() +
                                                                                   "[\"enter\"] = function(gameObject)\n"
                                                                                   "\taiLuaComponent = gameObject:getAiLuaComponent();\nend\n\n" +
                                                                                   this->startStateName->getString() + "[\"execute\"] = function(gameObject, dt)\n\nend\n\n" + this->startStateName->getString() +
                                                                                   "[\"exit\"] = function(gameObject)\n\nend");

                if (true == this->gameObjectPtr->getLuaScript()->createLuaEnvironmentForStateTable(this->startStateName->getString()))
                {
                    const luabind::object& compiledStateScriptReference = this->gameObjectPtr->getLuaScript()->getCompiledStateScriptReference();

                    // Call the start state name to start the lua file with that state
                    this->luaStateMachine->setCurrentState(compiledStateScriptReference);
                }
            }
        }
    }

    bool PlayerControllerJumpNRunLuaComponent::disconnect(void)
    {
        bool success = PlayerControllerComponent::disconnect();

        return success;
    }

    void PlayerControllerJumpNRunLuaComponent::update(Ogre::Real dt, bool notSimulating)
    {
        PlayerControllerComponent::update(dt, notSimulating);
        if (false == notSimulating /* && true == this->activated->getBool()*/)
        {
            this->luaStateMachine->update(dt);
        }
    }

    void PlayerControllerJumpNRunLuaComponent::actualizeValue(Variant* attribute)
    {
        PlayerControllerComponent::actualizeValue(attribute);

        if (PlayerControllerJumpNRunLuaComponent::AttrStartStateName() == attribute->getName())
        {
            this->setStartStateName(attribute->getString());
        }
    }

    void PlayerControllerJumpNRunLuaComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        PlayerControllerComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "StartStateName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->startStateName->getString())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String PlayerControllerJumpNRunLuaComponent::getClassName(void) const
    {
        return "PlayerControllerJumpNRunLuaComponent";
    }

    Ogre::String PlayerControllerJumpNRunLuaComponent::getParentClassName(void) const
    {
        return "PlayerControllerComponent";
    }

    NOWA::KI::LuaStateMachine<GameObject>* PlayerControllerJumpNRunLuaComponent::getStateMachine(void) const
    {
        return this->luaStateMachine;
    }

    void PlayerControllerJumpNRunLuaComponent::setActivated(bool activated)
    {
        PlayerControllerComponent::setActivated(activated);
    }

    void PlayerControllerJumpNRunLuaComponent::setStartStateName(const Ogre::String& startStateName)
    {
        this->startStateName->setValue(startStateName);
    }

    Ogre::String PlayerControllerJumpNRunLuaComponent::getStartStateName(void) const
    {
        return this->startStateName->getString();
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////////

    PlayerControllerClickToPointComponent::PlayerControllerClickToPointComponent() :
        PlayerControllerComponent(),
        stateMachine(nullptr),
        // movingBehavior(nullptr),
        drawPath(false),
        raySceneQuery(nullptr),
        // categories(new Variant(PlayerControllerClickToPointComponent::AttrCategories(), Ogre::String("All"), this->attributes)),
        range(new Variant(PlayerControllerClickToPointComponent::AttrRange(), 100.0f, this->attributes)),
        pathSlot(new Variant(PlayerControllerClickToPointComponent::AttrPathSlot(), static_cast<int>(0), this->attributes))
    {
        this->animations.resize(this->animationsCount);
        this->animations[0] = new Variant(PlayerControllerClickToPointComponent::AttrAnimIdle1(), std::vector<Ogre::String>(), this->attributes);
        this->animations[0]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[1] = new Variant(PlayerControllerClickToPointComponent::AttrAnimIdle2(), std::vector<Ogre::String>(), this->attributes);
        this->animations[1]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[2] = new Variant(PlayerControllerClickToPointComponent::AttrAnimIdle3(), std::vector<Ogre::String>(), this->attributes);
        this->animations[2]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[3] = new Variant(PlayerControllerClickToPointComponent::AttrAnimWalkNorth(), std::vector<Ogre::String>(), this->attributes);
        this->animations[3]->addUserData(GameObject::AttrActionAutoComplete());
        this->animations[4] = new Variant(PlayerControllerClickToPointComponent::AttrAnimRun(), std::vector<Ogre::String>(), this->attributes);
        this->animations[4]->addUserData(GameObject::AttrActionAutoComplete());
        this->autoClick = new Variant(PlayerControllerClickToPointComponent::AttrAutoClick(), false, this->attributes);

        this->autoClick->setDescription("If set to true, the user can hold the middle button and the player will automatically update the waypoints. If set to false, the player must click each time to update the waypoints.");
    }

    PlayerControllerClickToPointComponent::~PlayerControllerClickToPointComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlayerControllerClickToPointComponent] Destructor player controller click to point component for game object: " + this->gameObjectPtr->getName());

        if (nullptr != this->stateMachine)
        {
            delete this->stateMachine;
            this->stateMachine = nullptr;
        }
        // Is done in onRemoveComponent
        /*if (nullptr != this->movingBehavior)
        {
            delete this->movingBehavior;
            this->movingBehavior = nullptr;
        }*/
    }

    bool PlayerControllerClickToPointComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = PlayerControllerComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Categories")
        {
            this->categories->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Range")
        {
            this->range->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PathSlot")
        {
            this->pathSlot->setValue(XMLConverter::getAttribInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimIdle1")
        {
            this->animations[0]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimIdle2")
        {
            this->animations[1]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimIdle3")
        {
            this->animations[2]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimWalkNorth")
        {
            this->animations[3]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimRun")
        {
            this->animations[4]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AutoClick")
        {
            this->autoClick->setValue(XMLConverter::getAttribBool(propertyElement, "data", "None"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr PlayerControllerClickToPointComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PlayerControllerPointToClickCompPtr clonedCompPtr(boost::make_shared<PlayerControllerClickToPointComponent>());

        // Do not clone activated, since its no visible and switched manually in game object controller
        // clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setAnimationSpeed(this->animationSpeed->getReal());
        clonedCompPtr->setRotationSpeed(this->rotationSpeed->getReal());
        clonedCompPtr->setGoalRadius(this->goalRadius->getReal());
        clonedCompPtr->setAcceleration(this->acceleration->getReal());
        clonedCompPtr->setCategories(this->categories->getString());
        clonedCompPtr->setUseStandUp(this->useStandUp->getBool());
        clonedCompPtr->setRange(this->range->getReal());

        for (unsigned int i = 0; i < static_cast<unsigned int>(this->animations.size()); i++)
        {
            clonedCompPtr->setAnimationName(this->animations[i]->getListSelectedValue(), i);
        }

        clonedCompPtr->setAutoClick(this->autoClick->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setPathSlot(this->pathSlot->getInt());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool PlayerControllerClickToPointComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlayerControllerClickToPointComponent] Init player controller click to point component for game object: " + this->gameObjectPtr->getName());

        bool success = PlayerControllerComponent::postInit();

        this->categoriesId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->categories->getString());

        Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr != item)
        {
            std::vector<Ogre::String> animationNames = this->animationBlender->getAllAvailableAnimationNames();
            // Add also none, so that when choosen, no animation will be done, because it does not exist
            animationNames.insert(animationNames.cbegin(), "None");

            // Add all available animation names to list
            for (unsigned short i = 0; i < this->animationsCount; i++)
            {
                this->animations[i]->setValue(animationNames);
            }
        }

        this->stateMachine = new NOWA::KI::StateMachine<GameObject>(this->gameObjectPtr.get());
        this->stateMachine->registerState<PathFollowState3D>(PathFollowState3D::getName());

        // Moving behavior is added and create in game object controller, because even this component, which is a player controller, could also have some other ai components
        // so the moving behavior is shared amongst all components
        this->movingBehaviorPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->addMovingBehavior(this->gameObjectPtr->getId());

        if (nullptr == AppStateManager::getSingletonPtr()->getOgreRecastModule()->getOgreRecast())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage("PlayerControllerClickToPointComponent: Cannot use click to point controller because, there is no valid OgreRecast path navigation configured. Is it not checked in the settings?");
            return true;
        }

        return success;
    }

    bool PlayerControllerClickToPointComponent::connect(void)
    {
        GameObjectComponent::connect(); // Lua script is requested
        bool success = PlayerControllerComponent::connect();

        if (nullptr == this->movingBehaviorPtr)
        {
            this->postInit();
        }

        if (nullptr != this->animationBlender)
        {
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_IDLE_1, this->animations[0]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_IDLE_2, this->animations[1]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_IDLE_3, this->animations[2]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_WALK_NORTH, this->animations[3]->getListSelectedValue());
            this->animationBlender->registerAnimation(NOWA::AnimationBlenderV2::ANIM_RUN, this->animations[4]->getListSelectedValue());

            this->animationBlender->init(NOWA::AnimationBlenderV2::ANIM_IDLE_1);
        }

        if (nullptr != this->movingBehaviorPtr)
        {
            this->movingBehaviorPtr->addBehavior(NOWA::KI::MovingBehavior::FOLLOW_PATH);
            this->movingBehaviorPtr->setRotationSpeed(this->rotationSpeed->getReal());
            this->movingBehaviorPtr->setGoalRadius(this->goalRadius->getReal());
            // this->movingBehaviorPtr->setGoalRadius(0.5f);
            this->movingBehaviorPtr->setStuckCheckTime(5000.0f);
            this->movingBehaviorPtr->setFlyMode(false);
        }

        auto* ogreRecast = AppStateManager::getSingletonPtr()->getOgreRecastModule()->getOgreRecast();
        if (nullptr != ogreRecast)
        {
            ogreRecast->createNavQueryForSlot(this->pathSlot->getInt()); // creates slot 0 if missing
        }

        this->stateMachine->setCurrentState(PathFollowState3D::getName());

        // WalkingStateJumpNRun now drives addTime() itself with movement-derived
        // speed. Tell AnimationComponentV2 to stop self-driving with its default
        // constant speed while this state machine is active.
        auto animationCompPtrV2 = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<AnimationComponentV2>());
        if (nullptr != animationCompPtrV2)
        {
            animationCompPtrV2->setExternallyDriven(true);
        }

        return success;
    }

    bool PlayerControllerClickToPointComponent::disconnect(void)
    {
        bool success = PlayerControllerComponent::disconnect();

        if (nullptr != this->movingBehaviorPtr && nullptr != this->movingBehaviorPtr->getPath())
        {
            this->movingBehaviorPtr->getPath()->clear();
        }

        // Hand control of addTime() back to AnimationComponentV2's default drive.
        auto animationCompPtrV2 = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<AnimationComponentV2>());
        if (nullptr != animationCompPtrV2)
        {
            animationCompPtrV2->setExternallyDriven(false);
        }

        if (nullptr != this->stateMachine && nullptr != this->stateMachine->getCurrentState())
        {
            this->stateMachine->getCurrentState()->exit(this->gameObjectPtr.get());
        }

        this->animationBlender->clearAnimations();

        if (nullptr != AppStateManager::getSingletonPtr()->getOgreRecastModule()->getOgreRecast())
        {
            AppStateManager::getSingletonPtr()->getOgreRecastModule()->getOgreRecast()->destroyNavQueryForSlot(this->pathSlot->getInt());
        }

        AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
        AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);

        return success;
    }

    void PlayerControllerClickToPointComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        if (nullptr != this->raySceneQuery)
        {
            this->gameObjectPtr->getSceneManager()->destroyQuery(this->raySceneQuery);
            this->raySceneQuery = nullptr;
        }

        // Dangerous in destructor, as when exiting the simulation, the game object will be deleted and this function called, to seek for another ai component, that has been deleted
        // Thus handle it, just when a component is removed
        bool stillAiComponentActive = false;
        for (size_t i = 0; i < this->gameObjectPtr->getComponents()->size(); i++)
        {
            boost::shared_ptr<AiComponent> aiCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<AiComponent>());
            // Seek for this component and go to the previous one to process
            if (aiCompPtr != nullptr)
            {
                stillAiComponentActive = true;
                break;
            }
        }

        // If there is no ai component for this game object anymore, remove the behavior
        if (false == stillAiComponentActive)
        {
            AppStateManager::getSingletonPtr()->getGameObjectController()->removeMovingBehavior(this->gameObjectPtr->getId());
        }

        AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
        AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);
    }

    void PlayerControllerClickToPointComponent::update(Ogre::Real dt, bool notSimulating)
    {
        PlayerControllerComponent::update(dt, notSimulating);
        if (false == notSimulating /*&& true == this->activated->getBool()*/)
        {
            this->stateMachine->update(dt);
        }
        /*if (true == this->bShowDebugData)
        {
            if (nullptr != this->movingBehaviorPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MovingBehavior] Current behavior: " + this->movingBehaviorPtr->getCurrentBehavior());
            }
        }*/
    }

    void PlayerControllerClickToPointComponent::actualizeValue(Variant* attribute)
    {
        PlayerControllerComponent::actualizeValue(attribute);

        if (PlayerControllerClickToPointComponent::AttrCategories() == attribute->getName())
        {
            this->setCategories(attribute->getString());
        }
        else if (PlayerControllerClickToPointComponent::AttrRange() == attribute->getName())
        {
            this->setRange(attribute->getReal());
        }
        else if (PlayerControllerClickToPointComponent::AttrPathSlot() == attribute->getName())
        {
            this->setPathSlot(attribute->getInt());
        }
        else if (PlayerControllerClickToPointComponent::AttrAnimIdle1() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 0);
        }
        else if (PlayerControllerClickToPointComponent::AttrAnimIdle2() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 1);
        }
        else if (PlayerControllerClickToPointComponent::AttrAnimIdle3() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 2);
        }
        else if (PlayerControllerClickToPointComponent::AttrAnimWalkNorth() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 3);
        }
        else if (PlayerControllerClickToPointComponent::AttrAnimRun() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue(), 4);
        }
        else if (PlayerControllerClickToPointComponent::AttrAutoClick() == attribute->getName())
        {
            this->setAutoClick(attribute->getBool());
        }
    }

    void PlayerControllerClickToPointComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        PlayerControllerComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Categories"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->categories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Range"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->range->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "PathSlot"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->pathSlot->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimIdle1"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[0]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimIdle2"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[1]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimIdle3"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[2]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimWalkNorth"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[3]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimRun"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animations[4]->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AutoClick"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->autoClick->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    void PlayerControllerClickToPointComponent::internalShowDebugData(void)
    {
        PlayerControllerComponent::internalShowDebugData();
        this->drawPath = this->bShowDebugData;
    }

    Ogre::String PlayerControllerClickToPointComponent::getClassName(void) const
    {
        return "PlayerControllerClickToPointComponent";
    }

    Ogre::String PlayerControllerClickToPointComponent::getParentClassName(void) const
    {
        return "PlayerControllerComponent";
    }

    void PlayerControllerClickToPointComponent::setActivated(bool activated)
    {
        PlayerControllerComponent::setActivated(activated);
    }

    KI::StateMachine<GameObject>* PlayerControllerClickToPointComponent::getStateMachine(void) const
    {
        return this->stateMachine;
    }

    NOWA::KI::MovingBehavior* PlayerControllerClickToPointComponent::getMovingBehavior(void) const
    {
        return this->movingBehaviorPtr.get();
    }

    void PlayerControllerClickToPointComponent::setRange(Ogre::Real range)
    {
        this->range->setValue(range);
    }

    Ogre::Real PlayerControllerClickToPointComponent::getRange(void) const
    {
        return this->range->getReal();
    }

    void PlayerControllerClickToPointComponent::setPathSlot(int pathSlot)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        auto* ogreRecast = AppStateManager::getSingletonPtr()->getOgreRecastModule()->getOgreRecast();

        if (nullptr != ogreRecast)
        {
            // Designer explicitly set a non-default slot in the editor — respect it.
            // Default slot 0 on a freshly cloned worker means "not yet assigned".
            if (this->pathSlot->getInt() == 0 && !ogreRecast->hasNavQueryForSlot(0))
            {
                // Slot 0 genuinely free — take it
                ogreRecast->createNavQueryForSlot(0);
            }
            else if (this->pathSlot->getInt() == 0)
            {
                // Slot 0 already taken by another worker — get a free one
                // So sharing = either :
                //    Corruption /
                //    crashes if pathfinding runs on multiple threads A serialization bottleneck if you add a mutex — defeating the whole point of having separate queries
                // So its bad idea to share slots! Each GameObject must have a different slot!
                int assigned = ogreRecast->acquireNextFreeSlot();
                this->pathSlot->setValue(assigned);

                // Sync sibling component silently (no destroy/create, slot is fresh)
                auto aiComp = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<AiRecastPathNavigationComponent>());
                if (nullptr != aiComp)
                {
                    aiComp->setPathSlot(assigned);
                }
            }
            else
            {
                // Designer-assigned slot — just ensure it exists
                ogreRecast->createNavQueryForSlot(this->pathSlot->getInt());
            }
        }
    }

    int PlayerControllerClickToPointComponent::getPathSlot(void) const
    {
        return this->pathSlot->getUInt();
    }

    void PlayerControllerClickToPointComponent::setAutoClick(bool autoClick)
    {
        this->autoClick->setValue(autoClick);
    }

    bool PlayerControllerClickToPointComponent::getAutoClick(void) const
    {
        return this->autoClick->getBool();
    }

    void PlayerControllerClickToPointComponent::setCategories(const Ogre::String& categories)
    {
        this->categories->setValue(categories);
        this->categoriesId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(categories);
    }

    Ogre::String PlayerControllerClickToPointComponent::getCategories(void) const
    {
        return this->categories->getString();
    }

    unsigned int PlayerControllerClickToPointComponent::getCategoriesId(void) const
    {
        return this->categoriesId;
    }

    bool PlayerControllerClickToPointComponent::getDrawPath(void) const
    {
        return this->drawPath;
    }

    Ogre::RaySceneQuery* PlayerControllerClickToPointComponent::getRaySceneQuery(void) const
    {
        return this->raySceneQuery;
    }

    //---------------------------WalkingState-------------------

    namespace
    {
        // One place for all four player controller closures. The closure object is COPIED
        // into the command: this state is owned by the component and destroyed with it, so
        // reading the member a few frames later on the logic thread would touch freed
        // memory - and unlike a GameObjectComponent there is no shared_from_this() here to
        // weak-reference.
        template <class... Args> void enqueuePlayerClosure(luabind::object closureFunction, const char* reactionName, Args... args)
        {
            if (false == closureFunction.is_valid())
            {
                return;
            }

            const Ogre::String capturedReactionName = reactionName;

            NOWA::AppStateManager::LogicCommand logicCommand = [closureFunction, capturedReactionName, args...]()
            {
                try
                {
                    luabind::call_function<void>(closureFunction, args...);
                }
                catch (luabind::error& error)
                {
                    luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                    std::stringstream msg;
                    msg << errorMsg;

                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[PlayerControllerJumpNRunComponent] Caught error in '" + capturedReactionName + "' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                }
            };
            NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
        }
    }

    //---------------------------LuaPlayerState-------------------

    LuaPlayerState::LuaPlayerState() : stateTable(), stateName("")
    {
    }

    LuaPlayerState::~LuaPlayerState()
    {
    }

    void LuaPlayerState::setStateName(const Ogre::String& stateName)
    {
        this->stateName = stateName;
    }

    Ogre::String LuaPlayerState::getStateName(void) const
    {
        return this->stateName;
    }

    void LuaPlayerState::setStateTable(luabind::object stateTable)
    {
        this->stateTable = stateTable;
    }

    bool LuaPlayerState::hasStateTable(void) const
    {
        return this->stateTable.is_valid();
    }

    void LuaPlayerState::callStateFunction(const Ogre::String& functionName, GameObject* player)
    {
        NOWA_ASSERT_LOGIC_THREAD();

        // An empty table is the normal state after disconnect(): the lua environment is gone
        // but the state machine may still point here. Doing nothing is exactly right.
        if (false == this->stateTable.is_valid())
        {
            return;
        }

        try
        {
            auto stateFunction = this->stateTable[functionName.c_str()];
            if (stateFunction)
            {
                stateFunction(player);
            }
        }
        catch (luabind::error& error)
        {
            luabind::object errorMsg(luabind::from_stack(error.state(), -1));
            std::stringstream msg;
            msg << errorMsg;

            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[LuaPlayerState] Caught error in '" + functionName + "' of state '" + this->stateName + "' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
        }
    }

    void LuaPlayerState::enter(GameObject* player)
    {
        this->callStateFunction("enter", player);
    }

    void LuaPlayerState::exit(GameObject* player)
    {
        this->callStateFunction("exit", player);
    }

    void LuaPlayerState::update(GameObject* player, Ogre::Real dt)
    {
        NOWA_ASSERT_LOGIC_THREAD();

        if (false == this->stateTable.is_valid())
        {
            return;
        }

        // Not routed through callStateFunction, because 'execute' is the only one taking dt.
        try
        {
            auto stateFunction = this->stateTable["execute"];
            if (stateFunction)
            {
                stateFunction(player, dt);
            }
        }
        catch (luabind::error& error)
        {
            luabind::object errorMsg(luabind::from_stack(error.state(), -1));
            std::stringstream msg;
            msg << errorMsg;

            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[LuaPlayerState] Caught error in 'execute' of state '" + this->stateName + "' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
        }
    }

    //---------------------------WalkingStateJumpNRunBase-------------------

    WalkingStateJumpNRunBase::WalkingStateJumpNRunBase() :
        playerController(nullptr),
        direction(Direction::NONE),
        directionChanged(false),
        oldDirection(Direction::NONE),
        isJumping(false),
        keyDirection(Ogre::Vector3::ZERO),
        boringTimer(5.0f),
        noMoveTimer(0.0f),
        jumpForce(0.0f),
        inAir(false),
        isAttacking(false),
        tryJump(false),
        highFalling(false),
        jumpKeyPressed(false),
        jumpCount(0),
        canDoubleJump(false),
        walkCount(0.0f),
        isOnRope(false),
        groundedOnce(false),
        duckedOnce(false),
        duckWalkOverlayOwned(false),
        duckWalkOverlayLength(0.0f),
        duckWalkSavedChainInfluence(1.0f),
        duckWalkSavedOutsideInfluence(0.0f),
        duckWalkSavedOverlaySpeed(1.0f),
        duckWalkArmed(false),
        hasPhysicsPlayerControllerComponent(false),
        acceleration(0.5f),
        accelerationTimer(0.0f),
        lastReportedSpeed(0.0f),
        wallStandTimer(0.0f),
        pushAnimationTimer(0.0f),
        fallTimer(0.0f),
        saltoTimer(0.0f),
        saltoEndTime(0.0f),
        saltoSpeedFactor(1.0f),
        ownJumpFlight(false),
        ownJumpTakeoffHeight(0.0f),
        plannedSaltoUsed(false),
        airTimer(0.0f),
        slopeJumpTimer(0.0f),
        iceJumpDownhill(Ogre::Vector3::ZERO),
        jumpAnimationLockTimer(0.0f),
        currentRequestedAnimId(NOWA::AnimationBlenderV2::ANIM_NONE),
        duckKeyWasDown(false),
        duckToggleCooldown(0.0f),
        oldCollisionSize(Ogre::Vector3::UNIT_SCALE),
        oldCollisionPosition(Ogre::Vector3::ZERO),
        duckSlideSpeed(0.0f),
        duckSlideDirection(Ogre::Vector3::ZERO),
        hasOldCollisionSize(false),
        hasInputDevice(true),
        sceneManager(nullptr),
        walkSound(nullptr),
        jumpSound(nullptr)
    {
    }

    WalkingStateJumpNRunBase::~WalkingStateJumpNRunBase()
    {
        if (nullptr != this->walkSound)
        {
            OgreALModule::getInstance()->deleteSound(this->sceneManager, this->walkSound);
            this->walkSound = nullptr;
        }
        if (nullptr != this->jumpSound)
        {
            OgreALModule::getInstance()->deleteSound(this->sceneManager, this->jumpSound);
            this->jumpSound = nullptr;
        }
    }

    void WalkingStateJumpNRunBase::enter(GameObject* player)
    {
        this->playerController = NOWA::makeStrongPtr(player->getComponent<PlayerControllerJumpNRunComponent>()).get();
        this->walkSound = OgreALModule::getInstance()->createSound(this->playerController->getOwner()->getSceneManager(), "PlayerWalk1", "step0.wav");
        this->walkSound->setGain(1.0f);
        this->jumpSound = OgreALModule::getInstance()->createSound(this->playerController->getOwner()->getSceneManager(), "PlayerJump1", "Jump1.wav");
        this->jumpSound->setGain(1.0f);

        this->blendAnimation(NOWA::AnimationBlenderV2::ANIM_IDLE_1, NOWA::AnimationBlenderV2::BlendThenAnimate, 0.2f, true);

        // -------------------------------------------------------------------------
        // Full reset of this state's own data.
        //
        // The state INSTANCE belongs to the state machine and survives disconnect/connect and
        // every trip through another state. Without this, everything from the previous run
        // leaks into the new one - and the most visible one is 'direction': it still held
        // LEFT or RIGHT, so the 2D turning block below snapped the player around on the very
        // first update after connecting, before any key had been touched.
        //
        // The same goes for the rest: a stale walkCount started the run animation straight
        // away, a stale jumpCount allowed an air jump off the ground, and a stale
        // directionChanged rotated the player towards a direction he was no longer heading in.
        // -------------------------------------------------------------------------
        this->direction = Direction::NONE;
        this->oldDirection = Direction::NONE;
        this->directionChanged = false;
        this->keyDirection = Ogre::Vector3::ZERO;

        // In 2D the facing is seeded from the orientation the game object was PLACED with,
        // instead of being left at NONE.
        //
        // Two reasons. With NONE the 2D block further down issues no rotation command at all,
        // so nothing holds the yaw and the first ground contact spins the player. And seeding
        // it from the current orientation means there is nothing to correct on the first
        // frame, so the player does not snap around the moment the simulation starts.
        if (true == this->isFor2DState())
        {
            const Ogre::Real currentDegree = this->playerController->getPhysicsComponent()->getOrientation().getYaw().valueDegrees();
            this->direction = (currentDegree < 0.0f) ? Direction::LEFT : Direction::RIGHT;
            this->oldDirection = this->direction;
        }

        // Anything the previous run left latched in the PHYSICS COMPONENT is released here, not
        // just the copy this state keeps.
        //
        // resetForce() rather than applyOmegaForce(ZERO): it clears BOTH latches through
        // clearLatchedValues() and it acts on the body straight away instead of queueing a
        // command that is only consumed in the next moveCallback. The velocity latch matters
        // just as much as the omega one - RagDollState ends with
        // applyRequiredForceForVelocity(Vector3(-4, 0, 0)), and this state would otherwise
        // inherit it and slide off on entry.
        this->playerController->getPhysicsComponent()->resetForce();

        this->boringTimer = 0.0f;
        this->noMoveTimer = 0.0f;
        this->walkCount = 0.0f;
        this->acceleration = 1.0f;
        this->accelerationTimer = 0.0f;
        this->lastReportedSpeed = 0.0f;
        this->wallStandTimer = 0.0f;
        this->pushAnimationTimer = 0.0f;

        this->inAir = false;
        this->isJumping = false;
        this->tryJump = false;
        this->jumpKeyPressed = false;
        this->jumpCount = 0;
        this->canDoubleJump = true;
        this->highFalling = false;
        this->fallTimer = 0.0f;
        this->saltoTimer = 0.0f;
        this->saltoEndTime = 0.0f;
        this->saltoSpeedFactor = 1.0f;
        this->ownJumpFlight = false;
        this->ownJumpTakeoffHeight = 0.0f;
        this->plannedSaltoUsed = false;
        this->airTimer = 0.0f;
        this->jumpAnimationLockTimer = 0.0f;
        this->currentRequestedAnimId = NOWA::AnimationBlenderV2::ANIM_NONE;
        this->duckKeyWasDown = false;
        this->duckToggleCooldown = 0.0f;
        this->duckSlideSpeed = 0.0f;
        this->duckSlideDirection = Ogre::Vector3::ZERO;
        this->groundedOnce = false;
        this->duckedOnce = false;
        this->duckWalkArmed = false;
        this->iceJumpDownhill = Ogre::Vector3::ZERO;
        this->stopDuckWalkOverlay();
        this->isAttacking = false;
        this->isOnRope = false;
        // acquire the jump force from attributes
        // this->jumpForce = this->playerController->getAttributesComponent()->getAttribute("AttributeJumpForce")->getValueReal();
        this->jumpForce = this->playerController->getJumpForce();

        PhysicsPlayerControllerComponent* physicsPlayerControllerComponent = dynamic_cast<PhysicsPlayerControllerComponent*>(this->playerController->getPhysicsComponent());
        if (nullptr != physicsPlayerControllerComponent)
        {
            this->hasPhysicsPlayerControllerComponent = true;
            // Just here activate the player for potentional planetary movement
            physicsPlayerControllerComponent->setActivated(true);
        }

        this->sceneManager = this->playerController->getOwner()->getSceneManager();
    }

    bool WalkingStateJumpNRunBase::isRunAnimationOnRamp(Ogre::Real rampFactor) const
    {
        if (this->playerController->getRunAfterWalkTime() > 0.0f)
        {
            return this->accelerationTimer >= this->playerController->getRunAfterWalkTime();
        }
        return rampFactor >= 0.5f;
    }

    bool WalkingStateJumpNRunBase::shouldBlendAnimation(NOWA::AnimationBlenderV2::AnimID animId)
    {
        // Attention: AnimationBlenderV2::isAnimationActive asks OGRE's list of ENABLED animations, and during a cross fade BOTH the outgoing
        // and the incoming clip are enabled. It therefore cannot answer the question "is this animation the one that is playing".
        // That was the reason why a jump right after a landing did nothing: the landing blend runs for half a second, and during that time
        // the outgoing ANIM_JUMP_START was still enabled, so the guard 'false == isAnimationActive(ANIM_JUMP_START)' refused to start the
        // take off animation again. The player jumped, but visually only played the landing clip.
        // The state therefore remembers what IT asked for last. The blender is only asked as a fall back, so that an animation which
        // something else (e.g. a lua script) has blended over in the meantime is started again.
        if (this->currentRequestedAnimId != animId)
        {
            return true;
        }
        return false == this->playerController->getAnimationBlender()->isAnimationActive(animId);
    }

    void WalkingStateJumpNRunBase::blendAnimation(NOWA::AnimationBlenderV2::AnimID animId, NOWA::AnimationBlenderV2::BlendingTransition transition, Ogre::Real duration, bool loop)
    {
        this->currentRequestedAnimId = animId;
        this->playerController->getAnimationBlender()->blend(animId, transition, duration, loop);
    }

    void WalkingStateJumpNRunBase::setDucked(bool ducked)
    {
        // Standing up (up key, jump, drop through) always ends the crouched walk, see updateDuckWalkOverlay.
        if (false == ducked)
        {
            this->stopDuckWalkOverlay();
        }

        if (ducked == this->duckedOnce)
        {
            return;
        }

        this->duckedOnce = ducked;

        PhysicsActiveComponent* physicsComponent = dynamic_cast<PhysicsActiveComponent*>(this->playerController->getPhysicsComponent());
        if (nullptr == physicsComponent)
        {
            return;
        }

        // Attention: the collision position is written straight into its Variant and NOT via a setter. A setter would rebuild the collision
        // hull, and the setCollisionSize below rebuilds it a second time - so the hull would be created twice on every single duck.
        // This way the new position is already in place when setCollisionSize does the ONE rebuild.
        Variant* collisionPositionAttribute = physicsComponent->getAttribute(PhysicsActiveComponent::AttrCollisionPosition());
        if (nullptr == collisionPositionAttribute)
        {
            return;
        }

        if (true == ducked)
        {
            // Remembered ONCE, so that repeated ducking can never shrink the hull further and further
            if (false == this->hasOldCollisionSize)
            {
                this->oldCollisionSize = physicsComponent->getCollisionSize();
                this->oldCollisionPosition = collisionPositionAttribute->getVector3();
                this->hasOldCollisionSize = true;
            }

            // Tune here: the factor the standing collision hull is multiplied with while ducking
            const Ogre::Vector3 duckCollisionFactor(1.0f, 0.5f, 1.0f);
            const Ogre::Vector3 duckCollisionSize = this->oldCollisionSize * duckCollisionFactor;

            // The collision position is the CENTER of the hull, so shrinking it alone would lift the player off the ground by half of what
            // was cut away: he would hover, be counted as airborne and fall again. Lowering the center by that same half keeps the feet
            // exactly where they are. Example with the default values: size 0.3 0.8 0.3 and position 0 0.7 0 become 0.3 0.4 0.3 and 0 0.5 0.
            Ogre::Vector3 duckCollisionPosition = this->oldCollisionPosition;
            duckCollisionPosition.y -= (this->oldCollisionSize.y - duckCollisionSize.y) * 0.5f;

            collisionPositionAttribute->setValue(duckCollisionPosition);
            physicsComponent->setCollisionSize(duckCollisionSize);
        }
        else if (true == this->hasOldCollisionSize)
        {
            collisionPositionAttribute->setValue(this->oldCollisionPosition);
            physicsComponent->setCollisionSize(this->oldCollisionSize);
        }
    }

    void WalkingStateJumpNRunBase::update(GameObject* player, Ogre::Real dt)
    {
        this->hasInputDevice = true;

        if (nullptr == this->playerController->getInputDeviceComponent() || true == this->playerController->getInputDeviceComponent()->isDeviceLocked())
        {
            this->hasInputDevice = false;
        }

        // -------------------------------------------------------------------------
        // Early returns BEFORE beginFrame -- if we skip beginFrame we must also
        // skip addTime, which is fine (animation stays frozen during these states).
        // -------------------------------------------------------------------------
        if (false == this->hasInputDevice)
        {
            return;
        }

        if (true == this->playerController->getIsFallen())
        {
            return;
        }

        // The jump force is taken from the component every frame. Formerly only in enter(): a script that changes it (Water.lua under water,
        // applySpeedShoes) only reached the state after the next state change. Hit under water in Level25 (state left and
        // entered again) -> the water jump force was cached, and he kept the high jump on land for the rest of the level.
        this->jumpForce = this->playerController->getJumpForce();

        InputDeviceModule* inputDeviceModule = this->playerController->getInputDeviceComponent()->getInputDeviceModule();
        if (nullptr == inputDeviceModule)
        {
            return;
        }

        // Someone else drives the player (e.g. the SonicLoopComponent in a looping): no velocity, no rotation from here, otherwise both would fight
        // over the velocity latch. Only the animation keeps running, so the player does not freeze in the middle of a run.
        if (true == this->playerController->getExternallyDriven())
        {
            AnimationBlenderV2* animationBlender = this->playerController->getAnimationBlender();
            if (nullptr != animationBlender && animationBlender->getLength() > 0.0f)
            {
                animationBlender->addTime(dt * this->playerController->getAnimationSpeed() / animationBlender->getLength(), this->playerController->getClassName());
            }
            return;
        }

        // -------------------------------------------------------------------------
        // Physics state -- gravity direction computed early because it is needed
        // for fall detection AND for jump / yaw logic later.
        // -------------------------------------------------------------------------
        Ogre::Vector3 gravityDir = this->playerController->getPhysicsComponent()->getGravityDirection();

        // Upward direction on any planet surface = opposite of gravity.
        Ogre::Vector3 upDir = -gravityDir;

        Ogre::Vector3 currentVelocity = this->playerController->getPhysicsComponent()->getVelocity();

        // Falling = velocity has a positive component ALONG gravity (toward planet).
        // This replaces all hardcoded "velocity.y < -1.0f" checks which only work
        // on flat Y-up worlds and break on spherical planet surfaces.
        const bool isFalling = currentVelocity.dotProduct(gravityDir) > 1.0f;

        // Rising = moving AGAINST gravity, i.e. the take off of a jump is still in
        // progress. ANIM_JUMP_START is held for the whole flight, so the movement blend is
        // allowed to interrupt it only once the player is no longer going up - otherwise
        // the take off animation would be wiped out one frame after the jump, while the
        // feet are still close enough to the ground for 'inAir' to read false.
        const bool isTouchedDown = currentVelocity.dotProduct(gravityDir) > -0.5f;

        Ogre::Real yawAtSpeed = 0.0f;
        Ogre::Real tempSpeed = 0.0f;
        Ogre::Real tempAnimationSpeed = this->playerController->getAnimationSpeed();
        Ogre::Radian heading = this->playerController->getOrientation().getYaw();

        // -------------------------------------------------------------------------
        // noMoveTimer -- countdown-based movement inhibit (e.g. after landing).
        // Fixed: old "else if (< 0.1f)" fired every frame when timer was 0.
        // New: simple countdown, restore weights only when timer expires.
        // -------------------------------------------------------------------------
        if (this->noMoveTimer > 0.0f)
        {
            this->playerController->setMoveWeight(0.0f);
            this->playerController->setJumpWeight(0.0f);
            this->noMoveTimer -= dt;
            if (this->noMoveTimer <= 0.0f)
            {
                this->noMoveTimer = 0.0f;
                this->playerController->setMoveWeight(1.0f);
                this->playerController->setJumpWeight(1.0f);
            }
        }

        // Stop translation at frame start (PhysicsPlayerController path).
        if (true == this->hasPhysicsPlayerControllerComponent)
        {
            static_cast<PhysicsPlayerControllerComponent*>(this->playerController->getPhysicsComponent())->move(0.0f, 0.0f, heading);
        }

        Ogre::Real height = this->playerController->getHeight();
        this->keyDirection = Ogre::Vector3::ZERO;

        this->inAir = height - this->playerController->getOwner()->getBottomOffset().y > 0.4f;

        // Attention: on a rope bridge one ray below can slip between two planks and see the ground of the canyon far below for a frame or two.
        // That was taken for a deep fall: right after a jump onto the bridge (or walking over it) the planned salto started. A salto now needs a
        // REAL flight: the player is in the air without a break for saltoMinAirTime and there is no floor contact at his feet. A gap between the
        // planks only lasts a few frames and the feet still touch a plank, so it never gets that far. The rays themselves stay as they are.
        if (true == this->inAir && false == this->playerController->hasSupportContact())
        {
            this->airTimer += dt;
        }
        else
        {
            this->airTimer = 0.0f;
        }
        // Tune here: how long the player must really be in the air before the depth below may start a salto. Only minimal, with 0.12 s the
        // salto did not come anymore.
        // 0.05 s = about 3 frames, still longer than a gap between two planks of a rope bridge.
        const Ogre::Real saltoMinAirTime = 0.05f;
        const bool reallyInAir = this->airTimer >= saltoMinAirTime;

        // The script broke the run off (resetAccelerationRamp), e.g. an enemy in the way: the ramp starts over like after a
        // direction change. The speed drops at once, because the velocity below is computed from the ramp every frame.
        // Reported to the script as well, so everything that hangs on the top speed (the wind) switches off.
        if (true == this->playerController->consumeAccelerationRampReset())
        {
            this->accelerationTimer = 0.0f;
            this->lastReportedSpeed = 0.0f;
            this->walkCount = 0.0f;
            enqueuePlayerClosure(this->playerController->getAccelerationChangedClosure(), "reactOnAccelerationChanged", this->playerController->getPhysicsComponent()->getSpeed(), this->playerController->getPhysicsComponent()->getMaxSpeed());
        }

        // Attention: ducking shrinks the collision hull and lifts the body off the ground for a moment, so 'inAir' flickers to true
        // while the player slides down a ramp. The slide used to be reset to zero on every one of those flickers (see the airborne reset
        // further down), which is why it only crept along. While a slide is running, the player therefore still counts as grounded for
        // the slide as long as there is ground below him and he is not really high above it.
        const bool slideGrounded =
            false == this->inAir || (true == this->duckedOnce && this->duckSlideSpeed > 0.0f && nullptr != this->playerController->getHitGameObjectBelow() && height - this->playerController->getOwner()->getBottomOffset().y < 1.2f);

        // Store previous direction for 2D direction-change detection.
        this->oldDirection = this->direction;

        // -------------------------------------------------------------------------
        // Input handling
        // -------------------------------------------------------------------------
        // While the movement is locked (inventory / pad focus, lever, ragdoll ...) every player input is ignored HERE, at the source. Only
        // zeroing the speed was not enough: the 2D turn, the duck toggle and the walk animation are driven by the keys and kept running.
        // Not an early return on purpose: the velocity and omega commands are latched by the physics, so the idle branch below has to run
        // and send the zero commands that bring the player to a clean stop.
        const bool movementLocked = this->playerController->isMovementLocked();

        // After a level change: a left/right held through the scene change is ignored until both have been released once. Otherwise the
        // player keeps running in the new level, e.g. straight into spikes at the entrance.
        bool waitingForMoveRelease = false;
        if (true == this->playerController->isMoveReleasePending())
        {
            if (false == inputDeviceModule->isActionDown(NOWA_A_LEFT) && false == inputDeviceModule->isActionDown(NOWA_A_RIGHT))
            {
                this->playerController->setMoveReleasePending(false);
            }
            else
            {
                waitingForMoveRelease = true;
            }
        }

        const bool movingUp = false == movementLocked && inputDeviceModule->isActionDown(NOWA_A_UP);
        const bool movingDown = false == movementLocked && inputDeviceModule->isActionDown(NOWA_A_DOWN);
        const bool movingLeft = false == movementLocked && false == waitingForMoveRelease && inputDeviceModule->isActionDown(NOWA_A_LEFT);
        const bool movingRight = false == movementLocked && false == waitingForMoveRelease && inputDeviceModule->isActionDown(NOWA_A_RIGHT);
        // In 2D only left/right translate the player. Up/down move him nowhere (up ends the duck, down is the duck toggle via duckKeyDown).
        // Counting them as movement skipped the idle branch, the movement blend and the landing blend (ANIM_JUMP_END), so with UP held
        // the player kept the jump up pose on the ground. Jump up must only be visible while inAir.
        const bool anyMove = (true == this->isFor2DState()) ? (movingLeft || movingRight) : (movingUp || movingDown || movingLeft || movingRight);

        // -------------------------------------------------------------------------
        // While a CHILD state is running it owns the animation - an attack, a pickup, a
        // gesture. This state keeps doing everything else (input, velocity, facing, addTime),
        // but it must not blend over that clip, or the child's animation is wiped out on the
        // frame after it started.
        //
        // Deliberately a question about OWNERSHIP and not about which animation happens to be
        // active: a whitelist of interruptible animation ids does not contain the locomotion
        // clips, so it would also block the way back from walking to idle.
        // -------------------------------------------------------------------------
        const bool childStateOwnsAnimation = (false == this->playerController->getCurrentChildStateName().empty());

        // -------------------------------------------------------------------------
        // Duck
        //
        // Ducking is a MODIFIER, not a branch of the animation chain: the idle/movement branches below keep running, so facing, turning,
        // the speed ramp and the sounds all behave exactly as when standing. Only the ANIMATION is taken over by the duck clip and the
        // speed is reduced, see the block right after the chain.
        //
        // It is a toggle: the duck key (or the down key, which is what a 2D jump n run uses) switches it on, pressing it again switches it
        // off, and so does the up key. The cooldown debounces the toggle - on a game pad the down direction comes from an ANALOG stick, and
        // a stick resting near the threshold produced several key edges per press, which switched the duck on and off again at random.
        // -------------------------------------------------------------------------
        if (this->duckToggleCooldown > 0.0f)
        {
            this->duckToggleCooldown -= dt;
        }

        // In 3D the down key walks backwards, so there only the duck key ducks.
        const bool duckKeyDown = (false == movementLocked && inputDeviceModule->isActionDown(NOWA_A_DUCK)) || (true == movingDown && true == this->isFor2DState());
        // Attention: 'false == this->inAir' only blocks STARTING to duck. Standing up has to stay possible at any time, otherwise the player
        // could get stuck in the crouch if he ever ends up airborne while ducking.
        const bool mayStartDucking = false == this->duckedOnce && false == this->inAir;
        if (true == duckKeyDown && false == this->duckKeyWasDown && this->duckToggleCooldown <= 0.0f && false == childStateOwnsAnimation && (true == this->duckedOnce || true == mayStartDucking))
        {
            this->setDucked(false == this->duckedOnce);
            this->duckToggleCooldown = 0.25f;
        }
        // Ducking in a jump: the press in the air can not start the duck yet (see mayStartDucking), and it used to be consumed there anyway -
        // duckKeyWasDown became true, so holding the key until the landing never produced a new edge and the player stayed standing (a
        // friend of Lax found it). Now, as long as the player is really in the air and not ducked, a held key does not count as 'was down',
        // so the very first frame on the ground sees the edge and ducks. reallyInAir instead of inAir: on a block edge 'inAir' flickers
        // while standing, which would turn a held key into new edges and toggle the duck on and off.
        if (true == reallyInAir && false == this->duckedOnce)
        {
            this->duckKeyWasDown = false;
        }
        else
        {
            this->duckKeyWasDown = duckKeyDown;
        }

        // Walking away ends the duck: the up key, or a sideways key, which then simply walks on normally.
        // With 'Duck Walk Speed' > 0 (2D only) a sideways key does NOT end it: the player walks on crouched, see the duck block after the chain.
        // Then only the up key (and a jump, see below) stands him up.
        // Attention: deliberately NOT 'inAir'. Shrinking the collision hull lifts the body off the ground for a moment, so the state
        // briefly believes the player is airborne - that is what made the duck flicker and let the jump animation cut in.
        // The crouched walk caught the player in the middle of a run - the analog stick a little below the horizontal while
        // running (or the duck key held through a jump) ducked him, and the held sideways key then kept him crouched at 'Duck Walk Speed':
        // he was braked hard, at a gap he seemed to be pulled back. Now the crouched walk is only armed once the player is ducked WITHOUT a
        // sideways key (ducked first, then walked, like under the log piles of Level42). Ducking while a sideways key is held is the old
        // behaviour again: the sideways key stands him up and he runs on at full speed.
        if (false == this->duckedOnce)
        {
            this->duckWalkArmed = false;
        }
        else if (false == movingLeft && false == movingRight)
        {
            this->duckWalkArmed = true;
        }
        const bool duckWalkEnabled = this->playerController->getDuckWalkSpeed() > 0.0f && true == this->isFor2DState() && true == this->duckWalkArmed;
        if (true == this->duckedOnce && (true == movingUp || (false == duckWalkEnabled && (true == movingLeft || true == movingRight))))
        {
            this->setDucked(false);
        }

        if (false == anyMove && false == this->jumpKeyPressed && false == this->isJumping)
        {
            // ------------------------------------------------------------------
            // IDLE
            // ------------------------------------------------------------------
            this->walkCount = 0.0f;

            // In 3D standing still ends the run: the next walk starts slow again. (In 2D the ramp deliberately survives a short stop.)
            if (false == this->isFor2DState() && this->accelerationTimer > 0.0f)
            {
                this->accelerationTimer = 0.0f;
                this->lastReportedSpeed = 0.0f;
                enqueuePlayerClosure(this->playerController->getAccelerationChangedClosure(), "reactOnAccelerationChanged", this->playerController->getPhysicsComponent()->getSpeed(), this->playerController->getPhysicsComponent()->getMaxSpeed());
            }

            // In 2D the facing direction must SURVIVE releasing the key. Clearing it here
            // made the pending 180 degree turn abort the moment the key went up - the
            // player only turned while the key was held - and set direction to NONE, which
            // the next frame then detected as yet another direction change.
            if (false == this->isFor2DState())
            {
                this->keyDirection = Ogre::Vector3::ZERO;
            }
            else
            {
                // No movement input, but keep facing where we are turning to.
                this->keyDirection = Ogre::Vector3::ZERO;
            }

            // Attention: isAnimationActive alone is not enough here (see shouldBlendAnimation): it asks OGRE's list of enabled animations,
            // which can still report ANIM_IDLE_1 while the jump pose is what is visible. The typical case is arriving in a new level in the
            // air (e.g. through a vertical exit): the activation inits and blends ANIM_IDLE_1, the fall blends ANIM_JUMP_START over it right
            // away, and after the touchdown the idle was never blended again - the player stood in the jump pose until a key was pressed.
            // So the state also checks what IT asked for last: an air pose while standing on the ground always goes back to idle.
            // The take off of a jump is protected by jumpAnimationLockTimer, because the body is still on the ground for a few frames.
            const bool airPoseOnGround = (NOWA::AnimationBlenderV2::ANIM_JUMP_START == this->currentRequestedAnimId || NOWA::AnimationBlenderV2::ANIM_SALTO == this->currentRequestedAnimId) && this->jumpAnimationLockTimer <= 0.0f;

            if ((false == this->playerController->getAnimationBlender()->isAnimationActive(NOWA::AnimationBlenderV2::ANIM_IDLE_1) || true == airPoseOnGround) && false == this->inAir && false == childStateOwnsAnimation && false == this->duckedOnce)
            {
                this->blendAnimation(NOWA::AnimationBlenderV2::ANIM_IDLE_1, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.2f, true);
            }

            tempAnimationSpeed = this->playerController->getAnimationSpeed() * 0.5f;

            // Same reasoning: in 2D the player keeps facing LEFT or RIGHT while idle.
            // Resetting to NONE restarted the turn detection on the next key press.
            if (false == this->isFor2DState())
            {
                this->direction = Direction::NONE;
            }

            if (0.0f == this->playerController->getAcceleration())
            {
                this->acceleration = 1.0f;
            }
            else
            {
                this->acceleration -= this->playerController->getAcceleration() * dt;
                if (this->acceleration <= 0.5f)
                {
                    this->acceleration = 0.5f;
                }
            }

            this->boringTimer += dt;
            if (true == this->inAir)
            {
                this->boringTimer = 0.0f;
            }

            // Random boring animation after 10 seconds of no input.
            if (this->boringTimer >= 10.0f)
            {
                this->boringTimer = 0.0f;
                int id = MathHelper::getInstance()->getRandomNumber<int>(0, 3);
                NOWA::AnimationBlenderV2::AnimID animID;
                if (0 == id)
                {
                    animID = NOWA::AnimationBlenderV2::ANIM_IDLE_1;
                }
                else if (1 == id)
                {
                    animID = NOWA::AnimationBlenderV2::ANIM_IDLE_2;
                }
                else
                {
                    animID = NOWA::AnimationBlenderV2::ANIM_IDLE_3;
                }

                if (true == this->playerController->getAnimationBlender()->hasAnimation(animID) && true == this->playerController->getAnimationBlender()->isComplete() &&
                    false == this->playerController->getAnimationBlender()->isAnimationActive(animID) && false == childStateOwnsAnimation && false == this->duckedOnce)
                {
                    tempAnimationSpeed = this->playerController->getAnimationSpeed();
                    this->blendAnimation(animID, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.2f, true);
                }
            }
        }
        else if (true == anyMove)
        {
            // ------------------------------------------------------------------
            // MOVING
            // ------------------------------------------------------------------
            this->boringTimer = 0.0f;

            if (0.0f == this->playerController->getAcceleration())
            {
                this->acceleration = 1.0f;
            }
            else
            {
                this->acceleration += this->playerController->getAcceleration() * dt;
                if (this->acceleration >= 1.0f)
                {
                    this->acceleration = 1.0f;
                }
            }

            tempAnimationSpeed = this->playerController->getAnimationSpeed();

            NOWA::AnimationBlenderV2::AnimID animId = NOWA::AnimationBlenderV2::AnimID::ANIM_NONE;

            this->updateMovement(dt, inputDeviceModule, movingUp, movingDown, movingLeft, movingRight, upDir, tempSpeed, tempAnimationSpeed, yawAtSpeed, heading, animId);

            // Blend to the movement animation -- only if not already active and
            // the player is on the ground and not in a jump transition.
            //
            // The landing and take off clips are interruptible on purpose. They do not loop,
            // so 'isComplete()' stays false until they have played all the way through, and
            // this blend used to wait for that: landing while a movement key was held left the
            // player standing in the landing pose, sliding across the ground, until
            // ANIM_JUMP_END had finished.
            // Attention: a looping clip never reports complete (see AnimationBlenderV2::update). So once the walk animation ran, nothing
            // could interrupt it any more, and with the speed shoes the player kept the walk animation at full running speed: the
            // switch from walk to run on the acceleration ramp was never blended. A looping movement animation, that this state itself
            // requested and that is still playing, may therefore always be replaced by another movement animation.
            const bool movementAnimationPlaying =
                (NOWA::AnimationBlenderV2::ANIM_WALK_NORTH == this->currentRequestedAnimId || NOWA::AnimationBlenderV2::ANIM_WALK_SOUTH == this->currentRequestedAnimId || NOWA::AnimationBlenderV2::ANIM_WALK_WEST == this->currentRequestedAnimId ||
                    NOWA::AnimationBlenderV2::ANIM_WALK_EAST == this->currentRequestedAnimId || NOWA::AnimationBlenderV2::ANIM_RUN == this->currentRequestedAnimId || NOWA::AnimationBlenderV2::ANIM_SNEAK == this->currentRequestedAnimId ||
                    NOWA::AnimationBlenderV2::ANIM_PUSH == this->currentRequestedAnimId) &&
                true == this->playerController->getAnimationBlender()->isAnimationActive(this->currentRequestedAnimId);

            const bool blenderIsInterruptible =
                (true == movementAnimationPlaying) || (true == this->playerController->getAnimationBlender()->isComplete()) || this->playerController->getAnimationBlender()->isAnimationActive(NOWA::AnimationBlenderV2::ANIM_IDLE_1) ||
                this->playerController->getAnimationBlender()->isAnimationActive(NOWA::AnimationBlenderV2::ANIM_IDLE_2) || this->playerController->getAnimationBlender()->isAnimationActive(NOWA::AnimationBlenderV2::ANIM_IDLE_3) ||
                this->playerController->getAnimationBlender()->isAnimationActive(NOWA::AnimationBlenderV2::ANIM_JUMP_END) ||
                (true == isTouchedDown && this->playerController->getAnimationBlender()->isAnimationActive(NOWA::AnimationBlenderV2::ANIM_JUMP_START));

            // Attention: 'jumpAnimationLockTimer' protects a jump that has just been started. The take off animation is blended BEFORE the
            // jump force reaches the body, so for the first few frames the player is still on the ground (height below the 'inAir' threshold)
            // and 'blenderIsInterruptible' is true: 'isComplete()' reports the state of the OUTGOING clip, and while a non looping blend is
            // fading in, AnimationBlenderV2::addTime clamps that outgoing clip (setLoop(this->loop) with loop == false), so it reports complete
            // at once. The idle/movement blend then overwrote ANIM_JUMP_START on the very next frame, which is why jumping again right after a
            // landing showed the idle animation instead of the jump.
            if (animId != NOWA::AnimationBlenderV2::AnimID::ANIM_NONE && true == this->shouldBlendAnimation(animId) && false == this->inAir && false == this->jumpKeyPressed && false == this->isJumping && this->jumpAnimationLockTimer <= 0.0f &&
                true == blenderIsInterruptible && false == childStateOwnsAnimation && false == this->duckedOnce)
            {
                tempAnimationSpeed = this->playerController->getAnimationSpeed();
                this->blendAnimation(animId, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.2f, true);
            }
        }

        // -------------------------------------------------------------------------
        // Duck: animation and speed
        //
        // Runs AFTER the chain above, so it always wins: the duck clip is played once into the crouch and then held there, instead of
        // letting it play on and stand the player up again.
        // -------------------------------------------------------------------------
        if (true == this->duckedOnce && false == childStateOwnsAnimation)
        {
            this->boringTimer = 0.0f;

            // The crouched walk ('Duck Walk Speed'): ducked plus a sideways key. The movement branch above has already set the direction and the
            // walking speed, here the speed is capped and the ramp held at its start, so standing up after it does not shoot him off at full run.
            const bool duckWalking = true == duckWalkEnabled && true == anyMove && false == this->inAir;
            if (true == duckWalking)
            {
                const Ogre::Real duckWalkSpeed = this->playerController->getDuckWalkSpeed();
                if (tempSpeed > duckWalkSpeed)
                {
                    tempSpeed = duckWalkSpeed;
                }
                else if (tempSpeed < -duckWalkSpeed)
                {
                    tempSpeed = -duckWalkSpeed;
                }
                this->accelerationTimer = 0.0f;
                this->walkCount = 0.0f;
            }

            // With a real sneak clip ('Anim Sneak') that one is played. Attention: hasAnimation alone is not enough, "None" is registered as well.
            const Ogre::String sneakAnimationName = this->playerController->getAnimationName(12);
            const bool hasSneakClip = false == sneakAnimationName.empty() && "None" != sneakAnimationName;

            if (true == duckWalking && true == hasSneakClip)
            {
                this->stopDuckWalkOverlay();
                if (true == this->shouldBlendAnimation(NOWA::AnimationBlenderV2::ANIM_SNEAK))
                {
                    this->blendAnimation(NOWA::AnimationBlenderV2::ANIM_SNEAK, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.15f, true);
                }
            }
            else
            {
                // Standing still while ducked the duck pose alone, walking crouched the walk clip is mixed into it as an overlay.
                if (true == duckWalking)
                {
                    this->updateDuckWalkOverlay();
                }
                else
                {
                    this->stopDuckWalkOverlay();
                }

                if (true == this->shouldBlendAnimation(NOWA::AnimationBlenderV2::ANIM_DUCK))
                {
                    this->blendAnimation(NOWA::AnimationBlenderV2::ANIM_DUCK, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.1f, false);
                }

                // Tune here: where in the clip the player stays crouched. 0.5 is the middle, i.e. the lowest point of a bend down and stand up clip.
                const Ogre::Real duckHoldFraction = 0.5f;
                const Ogre::Real duckHoldTime = this->playerController->getAnimationBlender()->getLength() * duckHoldFraction;
                if (this->playerController->getAnimationBlender()->getTimePosition() >= duckHoldTime)
                {
                    this->playerController->getAnimationBlender()->setTimePosition(duckHoldTime);
                }
            }
        }
        else
        {
            // Not ducked (or a child state owns the animation): never keep the walk overlay of the crouched walk.
            this->stopDuckWalkOverlay();
        }

        // -------------------------------------------------------------------------
        // Jump key -- single-press edge detection via tryJump flag.
        // tryJump is set true when a jump attempt failed (inAir / isJumping),
        // and cleared when the key is released. This prevents auto-repeat jumping.
        // -------------------------------------------------------------------------
        this->jumpKeyPressed = false;
        if (false == movementLocked && inputDeviceModule->isActionDown(NOWA_A_JUMP))
        {
            if (true == this->canDoubleJump)
            {
                this->jumpCount += 1;
                this->canDoubleJump = false;

                // With xJump the counter must NOT wrap: it keeps rising so every further
                // press in the air counts as another jump (metroid style). Only the double
                // jump mode is limited to two.
                if (false == this->playerController->getXJump() && this->jumpCount > 2)
                {
                    this->jumpCount = 0;
                }
            }
            if (false == this->tryJump)
            {
                this->jumpKeyPressed = true;
            }
        }

        // -------------------------------------------------------------------------
        // Salto on a long flight, switched on with the component attribute "Fall Salto Time" (0 = off)
        // -------------------------------------------------------------------------
        // Attention: formerly the salto started after 'Fall Salto Time' seconds of FALLING, so on a high jump (a spring) it came very late, just above
        // the ground, and was cut off after half a flip at saltoEndHeight. Now it is planned for the whole flight: it starts shortly before the highest
        // point (vertical speed below g * saltoApexLead), when the flight lasts long enough in total (time in the air so far plus the predicted rest)
        // and only with as many WHOLE flips as fit into the rest of the fall down to saltoEndHeight. The rest is predicted from the height above the
        // ground below the player, the vertical speed and the gravity. Should the player land on something higher than predicted (a platform he flies
        // onto), the salto is left at saltoAbortHeight.
        bool saltoRunning = false;
        {
            // Back to the normal fall pose from this height above the ground on, so the landing is clean
            const Ogre::Real saltoEndHeight = 0.8f;
            // Seconds before the highest point at which the salto may start
            const Ogre::Real saltoApexLead = 0.15f;
            // Emergency exit, when the ground comes closer than predicted
            const Ogre::Real saltoAbortHeight = 0.6f;
            // Tune: how far below the take off height an own jump must have dropped before it may get the planned salto
            const Ogre::Real ownJumpSaltoMinDrop = 1.5f;
            // Tune: a single flip may be played up to this much faster, so that a normal drop gets one too (Lax' gravity 29.9 needs about 8 m for one flip
            // at the normal speed of the clip)
            const Ogre::Real saltoMaxSpeedFactor = 2.0f;

            const Ogre::Real groundDistance = height - this->playerController->getOwner()->getBottomOffset().y;

            if (this->saltoEndTime > 0.0f)
            {
                this->saltoTimer += dt;
                if (false == this->inAir || true == childStateOwnsAnimation || this->saltoTimer >= this->saltoEndTime || groundDistance < saltoAbortHeight)
                {
                    this->saltoTimer = 0.0f;
                    this->saltoEndTime = 0.0f;
                    // Only ONE planned salto per flight. In a long fall past ledges (Level33 shaft) the ray below hit a ledge for a
                    // moment, the salto was aborted (saltoAbortHeight), the next frame the ground was far again and the next salto started - again
                    // and again. The many blends salto <-> jump pose left the skeleton twisted ("Kruppel"), healed and twisted again. The flag blocks
                    // the planned salto until the player is back on the ground (it is cleared there, see below).
                    if (true == this->inAir)
                    {
                        this->plannedSaltoUsed = true;
                    }
                    if (true == this->inAir && false == childStateOwnsAnimation)
                    {
                        this->blendAnimation(NOWA::AnimationBlenderV2::ANIM_JUMP_START, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.15f, false);
                    }
                }
                else
                {
                    saltoRunning = true;
                }
            }

            // Attention: on the ground the salto must ALWAYS be left. The salto of a long flight loops, and a looping clip never reports
            // complete, so the movement blend (blenderIsInterruptible) could never replace it. The landing branch further down was the
            // only way out, and it needs a falling speed at the touchdown: landing on an edge, where the player is caught with almost no
            // speed, it did not fire, and the player stood upside down in the salto for good. The salto of an air jump is cut off as well,
            // instead of playing on while standing. The take off lock keeps a salto of the first frames of a jump alive.
            if (false == this->inAir && false == childStateOwnsAnimation && this->jumpAnimationLockTimer <= 0.0f && NOWA::AnimationBlenderV2::ANIM_SALTO == this->currentRequestedAnimId)
            {
                this->saltoTimer = 0.0f;
                this->saltoEndTime = 0.0f;
                this->blendAnimation(NOWA::AnimationBlenderV2::ANIM_JUMP_END, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.2f, false);
            }
            // A flight of the player's own jump gets no salto here: the ray below only sees the ground under the current position, so a jump from one floating
            // block to the next predicted a long fall onto the floor far below and flipped on every jump. The air jumps do their own salto, see the jump force.
            // reallyInAir: see airTimer above, a ray between the planks of a rope bridge is no flight.
            // After an own jump down from a high ledge no salto came at all. Now an own jump flight gets the planned salto too, but only
            // once the player has fallen ownJumpSaltoMinDrop below the height he jumped off from: a jump from block to block on the same height (or onto a
            // slightly lower one) lands before that.
            else if (this->playerController->getFallSaltoTime() > 0.0f && true == this->inAir && true == reallyInAir && false == this->plannedSaltoUsed &&
                     (false == this->ownJumpFlight || this->ownJumpTakeoffHeight - player->getPosition().dotProduct(upDir) >= ownJumpSaltoMinDrop) && false == this->jumpKeyPressed && false == this->duckedOnce && false == childStateOwnsAnimation &&
                     NOWA::AnimationBlenderV2::ANIM_SALTO != this->currentRequestedAnimId && groundDistance > saltoEndHeight)
            {
                Ogre::Real gravityStrength = 0.0f;
                PhysicsActiveComponent* physicsActiveComponent = dynamic_cast<PhysicsActiveComponent*>(this->playerController->getPhysicsComponent());
                if (nullptr != physicsActiveComponent)
                {
                    gravityStrength = physicsActiveComponent->getGravity().length();
                }

                const Ogre::Real verticalSpeed = currentVelocity.dotProduct(upDir);

                if (gravityStrength > 0.0f && verticalSpeed <= gravityStrength * saltoApexLead)
                {
                    const Ogre::Real flipDuration = this->playerController->getAnimationBlender()->getAnimationDuration(NOWA::AnimationBlenderV2::ANIM_SALTO);
                    if (flipDuration > 0.0f)
                    {
                        // Time until the feet are at saltoEndHeight: groundDistance + v * t - g / 2 * t^2 = saltoEndHeight
                        const Ogre::Real restTime = (verticalSpeed + std::sqrt(verticalSpeed * verticalSpeed + 2.0f * gravityStrength * (groundDistance - saltoEndHeight))) / gravityStrength;
                        Ogre::Real flips = std::floor(restTime / flipDuration);
                        // No whole flip fits, but at least 1 / saltoMaxSpeedFactor of one: exactly one flip, played faster
                        Ogre::Real speedFactor = 1.0f;
                        if (flips < 1.0f && restTime * saltoMaxSpeedFactor >= flipDuration)
                        {
                            flips = 1.0f;
                            speedFactor = flipDuration / restTime;
                        }

                        // In 3D (walking around on a planet) one flip is enough, a jump off a high place (the ship) gave several flips in a row.
                        if (false == this->isFor2DState() && flips > 1.0f)
                        {
                            flips = 1.0f;
                        }

                        if (flips >= 1.0f && this->fallTimer + restTime >= this->playerController->getFallSaltoTime())
                        {
                            this->saltoTimer = 0.0f;
                            this->saltoSpeedFactor = speedFactor;
                            this->saltoEndTime = flips * flipDuration / speedFactor;
                            // Looping, so several flips run without a break. Ended above after exactly the whole flips.
                            this->blendAnimation(NOWA::AnimationBlenderV2::ANIM_SALTO, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.1f, true);
                            saltoRunning = true;
                        }
                    }
                }
            }
        }

        // -------------------------------------------------------------------------
        // Jump / fall / land animations
        // -------------------------------------------------------------------------

        // Jump start: player on ground, key just pressed, not already mid-jump.
        if (false == this->inAir && this->jumpKeyPressed && false == this->isJumping)
        {
            this->boringTimer = 0;

            // Jumping stands the player up again
            this->setDucked(false);

            if (true == this->shouldBlendAnimation(NOWA::AnimationBlenderV2::ANIM_JUMP_START))
            {
                this->blendAnimation(NOWA::AnimationBlenderV2::ANIM_JUMP_START, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.5f, false);
            }
            if (this->playerController->getAnimationBlender()->getTimePosition() >= this->playerController->getAnimationBlender()->getLength() - 0.3f)
            {
                this->playerController->getAnimationBlender()->setTimePosition(0.7f);
            }

            // The take off animation must survive until the body is really off the ground, see the movement blend above
            this->jumpAnimationLockTimer = 0.3f;

            this->jumpSound->play();
        }
        // Falling: in air, no jump key, moving with gravity.
        // Fixed: was "velocity.y < -1.0f" which breaks on tilted planet surfaces.
        else if (true == this->inAir && false == this->jumpKeyPressed && true == isFalling && false == this->duckedOnce)
        {
            this->jumpCount = 0;

            // The salto of a long flight runs on until its whole flips are done, see above. The salto of an air jump (non looping) plays to its end.
            const bool airJumpSaltoPlaying = NOWA::AnimationBlenderV2::ANIM_SALTO == this->currentRequestedAnimId && false == this->playerController->getAnimationBlender()->isComplete();

            if (false == saltoRunning && false == airJumpSaltoPlaying && true == this->shouldBlendAnimation(NOWA::AnimationBlenderV2::ANIM_JUMP_START))
            {
                this->blendAnimation(NOWA::AnimationBlenderV2::ANIM_JUMP_START, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.5f, false);
            }
        }
        // Rising or hovering in the air without a jump of his own: an anti gravity field (AntiGravity.lua) carries the player up. No branch above
        // fired (not falling, no jump key), so the animation that was played last (walk, idle) stayed for the whole ride up. Now the take off
        // pose is held, like in a normal jump. Only when this state did not ask for an air pose already, so a clip that a lua script has
        // blended over is not fought every frame. reallyInAir: see airTimer above, a ray between the planks of a rope bridge is no flight.
        else if (true == this->inAir && true == reallyInAir && false == this->jumpKeyPressed && false == isFalling && false == this->duckedOnce && false == childStateOwnsAnimation && false == saltoRunning &&
                 NOWA::AnimationBlenderV2::ANIM_JUMP_START != this->currentRequestedAnimId && NOWA::AnimationBlenderV2::ANIM_SALTO != this->currentRequestedAnimId)
        {
            this->blendAnimation(NOWA::AnimationBlenderV2::ANIM_JUMP_START, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.3f, false);
        }

        // Landing: just touched ground while moving with gravity.
        // groundedOnce prevents the landing animation from retriggering every frame.
        if (false == this->inAir && true == isFalling && false == this->groundedOnce && false == this->duckedOnce)
        {
            // The landing clip is only played when the player actually comes to a stop.
            // Landing while a movement key is held must not insert a stop-and-recover
            // animation at all - the movement branch above already blended straight into
            // walking or running on this very frame, and blending JUMP_END over it here
            // would put the slide right back in.
            if (false == anyMove && true == this->shouldBlendAnimation(NOWA::AnimationBlenderV2::ANIM_JUMP_END))
            {
                this->blendAnimation(NOWA::AnimationBlenderV2::ANIM_JUMP_END, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.5f, false);
            }
            this->boringTimer = 0;
            this->walkSound->setPitch(0.35f);
            // Attention: a fixed gain, not scaled by the sound volume of the options like every SimpleSoundComponent, and so low that the
            // steps were hardly heard next to the other sounds (water, waterfall). Now louder and with the sound volume of the options.
            this->walkSound->setGain(1.0f * static_cast<Ogre::Real>(OgreALModule::getInstance()->getSoundVolume()) * 0.01f);
            this->walkSound->play();
            this->groundedOnce = true;

            // Touchdown: hand the script how long the fall lasted, so it can scale dust,
            // camera shake or damage by the drop height.
            enqueuePlayerClosure(this->playerController->getLandClosure(), "reactOnLand", this->fallTimer);
            this->fallTimer = 0.0f;
            this->saltoTimer = 0.0f;
            this->saltoEndTime = 0.0f;

            // The take off is over, from here on the landing owns the animation
            this->jumpAnimationLockTimer = 0.0f;
        }

        // Counted while airborne, consumed by the land closure above.
        if (true == this->inAir)
        {
            this->fallTimer += dt;
        }
        // Back on the ground: the next flight is not an own jump until the player jumps again. The take off lock keeps the flag alive during the
        // first frames of a jump, in which the player is still on the ground. A spring throw starts from the ground without a jump, so it gets the planned salto.
        else if (this->jumpAnimationLockTimer <= 0.0f)
        {
            this->ownJumpFlight = false;
            this->plannedSaltoUsed = false;
        }

        if (this->jumpAnimationLockTimer > 0.0f)
        {
            this->jumpAnimationLockTimer -= dt;
        }

        // Attention: groundedOnce is released as soon as the player is airborne again. Previously it was only released above a height of 2,
        // so after a low jump it stayed set and neither the landing animation nor the reactOnLand closure fired a second time.
        if (true == this->inAir)
        {
            this->groundedOnce = false;
        }

        // -------------------------------------------------------------------------
        // Drop through: ducked plus jump on a one way platform (material pair 'OneWay', 'OneWayCarrier' or 'OneWayPlatform', e.g. a branch or a slider)
        // lets the player fall through it instead of jumping. The contact callbacks let him through for dropThroughTime (PhysicsActiveComponent::setDropThrough),
        // after that he is deeper than the top of the platform and the one way test lets him on through. On normal ground ducking plus jump stays a jump.
        // -------------------------------------------------------------------------
        if (true == this->jumpKeyPressed && true == this->duckedOnce && false == this->inAir && false == this->hasPhysicsPlayerControllerComponent)
        {
            GameObject* platformGameObject = this->playerController->getHitGameObjectBelow();
            PhysicsActiveComponent* ownPhysicsComponent = this->playerController->getPhysicsComponent();
            if (nullptr != platformGameObject && nullptr != ownPhysicsComponent)
            {
                auto platformPhysicsCompPtr = NOWA::makeStrongPtr(platformGameObject->getComponent<PhysicsComponent>());
                if (nullptr != platformPhysicsCompPtr && true == PhysicsMaterialComponent::isOneWayPair(platformPhysicsCompPtr->getBody(), ownPhysicsComponent->getBody()))
                {
                    // Tune here: how long the platforms let him through, and the push down so he leaves the top at once
                    const Ogre::Real dropThroughTime = 0.5f;
                    const Ogre::Real dropThroughSpeed = 3.0f;

                    ownPhysicsComponent->setDropThrough(dropThroughTime, platformGameObject->getId());
                    this->setDucked(false);
                    ownPhysicsComponent->applyRequiredForceForJumpVelocity(-upDir * dropThroughSpeed);
                    // Used up: no jump in this frame, and none while the key is held
                    this->jumpKeyPressed = false;
                    this->tryJump = true;
                }
            }
        }

        // -------------------------------------------------------------------------
        // Jump force application
        // -------------------------------------------------------------------------
        Ogre::Vector3 jumpVelocity = Ogre::Vector3::ZERO;

        const bool doNormalJump = this->jumpKeyPressed && false == this->isJumping && false == this->inAir;
        // jumpKeyPressed is REQUIRED for the air jumps too. Without it these conditions stay
        // true for as long as jumpCount says so, and the force below was applied on every
        // single frame - holding the jump key made the player fly. In xJump mode the counter
        // never resets either, so it never stopped.
        const bool doDoubleJump = this->jumpKeyPressed && this->playerController->getDoubleJump() && this->jumpCount == 2;
        // xJump overrides double jump: any press while airborne jumps again, without limit.
        const bool doXJump = this->jumpKeyPressed && this->playerController->getXJump() && this->jumpCount >= 2;

        if (1.0f == this->playerController->getJumpWeight() && (true == doNormalJump || true == doDoubleJump || true == doXJump))
        {
            this->boringTimer = 0.0f;

            // Use gravity-relative vertical speed for the jump threshold check.
            // Fixed: was "getVelocity().y" which breaks on tilted planet surfaces.
            const Ogre::Real verticalSpeed = currentVelocity.dotProduct(upDir);

            if (verticalSpeed <= this->jumpForce * static_cast<Ogre::Real>(this->jumpCount))
            {
                if (false == this->hasPhysicsPlayerControllerComponent)
                {
                    // Jump along the actual up direction relative to the planet surface.
                    jumpVelocity = upDir * this->jumpForce * this->playerController->getJumpWeight();
                    this->playerController->getPhysicsComponent()->applyRequiredForceForJumpVelocity(jumpVelocity);
                }
                else
                {
                    static_cast<PhysicsPlayerControllerComponent*>(this->playerController->getPhysicsComponent())->move(0.0f, tempSpeed, heading);
                    static_cast<PhysicsPlayerControllerComponent*>(this->playerController->getPhysicsComponent())->setJumpSpeed(this->jumpForce * this->playerController->getJumpWeight());
                    static_cast<PhysicsPlayerControllerComponent*>(this->playerController->getPhysicsComponent())->jump();
                }
                // Left alone in xJump mode, see the counter above - resetting it here would
                // cap the multi jump at two.
                if (false == this->playerController->getXJump() && this->jumpCount >= 2)
                {
                    this->jumpCount = 0;
                }

                if (true == doNormalJump)
                {
                    this->ownJumpFlight = true;
                    this->ownJumpTakeoffHeight = player->getPosition().dotProduct(upDir);
                    this->slopeJumpTimer = 0.3f;
                }

                // Every xJump air jump does a salto (metroid style). The second jump of a double jump only does one when the player is high enough above
                // the ground, so the flip is not cut off by the landing.
                bool airJumpSalto = true == doXJump;
                if (false == airJumpSalto && true == doDoubleJump)
                {
                    const Ogre::Real doubleJumpSaltoHeight = 2.0f;
                    // reallyInAir: the height comes from the rays as well, between the planks of a rope bridge it is the canyon far below.
                    airJumpSalto = true == reallyInAir && height - this->playerController->getOwner()->getBottomOffset().y >= doubleJumpSaltoHeight;
                }

                if (true == airJumpSalto)
                {
                    // A running salto of a long flight is replaced by this one
                    this->saltoTimer = 0.0f;
                    this->saltoEndTime = 0.0f;
                    this->blendAnimation(NOWA::AnimationBlenderV2::ANIM_SALTO, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.1f, false);
                }

                enqueuePlayerClosure(this->playerController->getJumpClosure(), "reactOnJump", static_cast<int>(this->jumpCount));
            }
            else
            {
                this->isJumping = true;
            }
        }

        // Consume jump attempt if player was airborne or already jumping.
        if (true == this->jumpKeyPressed && (true == this->inAir || true == this->isJumping))
        {
            this->tryJump = true;
        }

        // Rotation: the 3D steering or the 2D turn, see updateRotation of WalkingStateJumpNRun3D / WalkingStateJumpNRun2D.
        this->updateRotation(dt, gravityDir, yawAtSpeed);

        // -------------------------------------------------------------------------
        // Velocity decomposition -- preserve vertical (gravity) component, apply
        // horizontal movement in the key direction.
        // -------------------------------------------------------------------------
        // Positive = moving WITH gravity (falling), negative = moving against it (rising).
        Ogre::Real verticalSpeedAlongGravity = currentVelocity.dotProduct(gravityDir);

        // Terminal velocity. A long fall (from the top of the Level27 tree, about 60 m) got so fast that the player passed the top
        // face of a block within one physics step: the static blocks have a tree collision (triangle surfaces, no volume), so there
        // was nothing to push him back up and he fell through the floor. Capped like in the classic platformers; the landing of a
        // normal jump (about 15 m/s) never reaches it.
        const Ogre::Real maxFallSpeed = 25.0f;
        if (verticalSpeedAlongGravity > maxFallSpeed)
        {
            verticalSpeedAlongGravity = maxFallSpeed;
        }

        Ogre::Vector3 verticalVelocity = gravityDir * verticalSpeedAlongGravity;
        Ogre::Vector3 directionMove = this->keyDirection * tempSpeed * this->acceleration;

        // While airborne the horizontal velocity the player had when taking off must be
        // CARRIED OVER, not replaced. Without this, keyDirection is zero the moment the
        // movement branch is skipped - which is exactly what happens during a jump - so
        // directionMove became zero and the player rose straight up instead of jumping
        // forward. Any steering input while in the air still overrides it, which keeps the
        // usual mid air control.
        if (true == this->inAir && false == slideGrounded && true == directionMove.positionEquals(Ogre::Vector3::ZERO, 0.0001f))
        {
            directionMove = currentVelocity - gravityDir * currentVelocity.dotProduct(gravityDir);
        }

        // The movement input that points INTO a wall is simply dropped.
        //
        // This is where holding the right arrow key against a right hand wall stops
        // producing force at all - far cleaner than letting the input press into the wall
        // and then fighting it with an opposing separation force, which is what made the
        // player alternately stick and get flung away. The wall normal comes from the
        // physics contact callback, so it costs no rays.
        //
        // Attention: this must run AFTER the airborne carry-over above, not before it.
        //
        // The carry-over triggers on directionMove being zero - and cancelling the input
        // against a wall produces exactly that. Running first, the cancellation was therefore
        // undone one line later by the carry-over, which refilled directionMove from the
        // body's own velocity INCLUDING the part pointing into the wall. The servo then kept
        // pressing the player against it, the contact friction held him, and he stuck to the
        // wall in mid air. On the ground it looked correct, because there is no carry-over
        // there.
        const Ogre::Vector3 blockedWallNormal = this->playerController->getBlockedWallNormal();
        if (blockedWallNormal.squaredLength() > 0.0001f)
        {
            const Ogre::Real intoWall = directionMove.dotProduct(-blockedWallNormal);
            if (intoWall > 0.0f)
            {
                // Only the component into the wall is removed; moving along it or away from
                // it stays untouched, so the player can still walk parallel to the wall, turn
                // around freely and slide DOWN it while airborne.
                directionMove += blockedWallNormal * intoWall;
            }
        }

        if (this->slopeJumpTimer > 0.0f)
        {
            this->slopeJumpTimer -= dt;
        }

        // -------------------------------------------------------------------------
        // Slope handling while standing on the ground.
        //
        // The vertical part of the velocity used to be carried over unconditionally. On
        // flat ground that is harmless, but on a ramp the contact solver pushes the body
        // UP while the player walks up the slope, and that upward speed is read back here
        // on the next frame and re-commanded by the velocity servo in
        // PhysicsActiveComponent::moveCallback - so it never decays. Gravity is only added
        // on top of the servo target, which means it can shave off one physics substep
        // worth of speed per frame and no more.
        //
        // Reversing the walking direction on a ramp therefore kept the full upward speed
        // while the horizontal speed flipped: the player left the ramp surface and sailed
        // through the air instead of walking back down. That is the reported "no gravity
        // while turning" effect.
        //
        // On the ground the vertical speed is now REBUILT from the surface instead of
        // being remembered: the movement input is projected onto the ground plane, which
        // yields the correct climbing speed for whatever direction the player is heading
        // in RIGHT NOW, and the stale upward carry-over is dropped. Falling speed (along
        // gravity) is always kept, so the player still settles onto the ground.
        //
        // Nothing here touches the airborne case, and a jump is explicitly recognised and
        // left alone - see the ramp plausibility test below.
        // -------------------------------------------------------------------------
        if (false == this->inAir && nullptr != this->playerController->getHitGameObjectBelow())
        {
            Ogre::Vector3 groundNormal = this->playerController->getNormal();
            if (groundNormal.squaredLength() > 0.0001f)
            {
                groundNormal.normalise();

                const Ogre::Real normalDotUp = groundNormal.dotProduct(upDir);

                // Walkable ground only - 60 degrees or flatter. Anything steeper is a wall
                // and must never be treated as a ramp.
                if (normalDotUp > 0.5f)
                {
                    const bool useSonic = this->playerController->getUseSonic();

                    // Without sonic mode the speed ALONG the slope is the walking speed and not the horizontal speed. The projection below keeps the
                    // horizontal speed and only adds the vertical part, so on a 45 degree slope the player was 1.41 times as fast as on flat ground.
                    // Shrinking the horizontal part by the cosine of the slope angle (normalDotUp) first gives exactly the walking speed along the surface.
                    //
                    // Uphill the player additionally gets slower the steeper the slope is: full speed on flat ground, 'minUphillFactor' at 60 degrees
                    // (normalDotUp 0.5), the steepest walkable slope. He still gets up there, only slower.
                    if (false == useSonic && directionMove.squaredLength() > 0.0001f)
                    {
                        const Ogre::Real minUphillFactor = 0.55f;
                        Ogre::Real slopeFactor = normalDotUp;

                        // Positive = the movement points against the ground normal's horizontal part = uphill
                        if (directionMove.dotProduct(groundNormal) < 0.0f)
                        {
                            const Ogre::Real steepness = Ogre::Math::Clamp((1.0f - normalDotUp) / 0.5f, 0.0f, 1.0f);
                            slopeFactor *= 1.0f + (minUphillFactor - 1.0f) * steepness;
                        }

                        directionMove *= slopeFactor;
                    }

                    // Project the movement onto the ground plane ALONG the up axis. Doing
                    // it this way keeps the horizontal speed exactly as it was and only
                    // adds the vertical part, so walking up a ramp does not slow the player
                    // down and walking down one does not speed him up.
                    const Ogre::Real horizontalSpeed = directionMove.length();

                    Ogre::Real slopeSpeed = directionMove.dotProduct(groundNormal) / normalDotUp;

                    // HARD CLAMP, and the reason the first version of this catapulted the
                    // player into the air on a direction change.
                    //
                    // The ground normal comes from three downward rays that are offset in
                    // the player's LOCAL frame, so one of them sits ahead of him in walking
                    // direction. Near the foot or the crest of a ramp that ray catches the
                    // FACE of the ramp instead of the ground, and a face-on normal makes
                    // 'normalDotUp' tiny - the division then produced several times the
                    // walking speed as vertical speed and launched him.
                    //
                    // A ramp a character can actually walk up never needs more vertical
                    // speed than the horizontal speed he is walking with (that is a 45
                    // degree ramp), so that is the ceiling.
                    if (slopeSpeed > horizontalSpeed)
                    {
                        slopeSpeed = horizontalSpeed;
                    }
                    else if (slopeSpeed < -horizontalSpeed)
                    {
                        slopeSpeed = -horizontalSpeed;
                    }

                    const Ogre::Real upwardSpeed = -verticalSpeedAlongGravity;

                    // A ramp a character walks up can never lift him faster than he is walking
                    // along it - that is a 45 degree ramp, and the clamp above is the same
                    // ceiling. Anything clearly above this is NOT the ramp: it is a jump, or the
                    // contact solver pushing the body out of a surface it sank into.
                    const Ogre::Real maxRampUpSpeed = horizontalSpeed + 0.5f;

                    // Without sonic mode a rise that is too fast for the ramp is only accepted while a jump runs. Otherwise it is the contact solver pushing
                    // the body out of the steep slope, and since PhysicsActiveComponent::moveCallback lets gravity take only one substep of it per frame,
                    // that push carried the player up the slope extremely fast. It is now thrown away and the vertical speed rebuilt from the surface
                    // (else branch). In sonic mode the push is kept as before.
                    const bool acceptFastRise = true == useSonic || this->slopeJumpTimer > 0.0f;

                    if (upwardSpeed > maxRampUpSpeed && true == acceptFastRise)
                    {
                        // Rising too fast to be explained by this ramp, so the vertical speed is
                        // left exactly as it is - and, crucially, the ramp climb is NOT added on
                        // top of it.
                        //
                        // That addition was the bug in both earlier versions of this block:
                        //
                        //   frame n   : the solver pushes the body out of a steep ramp,
                        //               upwardSpeed crosses maxRampUpSpeed
                        //   frame n+1 : still above it, so the speed is kept - and slopeSpeed,
                        //               up to a full walking speed, is added to it
                        //   frame n+2 : faster again, kept again, added to again
                        //
                        // Every frame fed the next one and the player shot off the ramp. The
                        // steeper the ramp, the harder the solver pushes, which is why only the
                        // steep ones did it.
                        //
                        // Leaving the speed untouched breaks that loop on its own: nothing adds
                        // to it any more, and gravity - which PhysicsActiveComponent::moveCallback
                        // adds on top of the servo target every substep - brings it back down
                        // within a few frames. Once it is plausible again the branch below takes
                        // over and rebuilds the vertical speed from the surface.
                        //
                        // This is also what keeps a jump intact. The previous attempt asked
                        // 'this->isJumping || this->tryJump' instead, and those two flags do not
                        // mean what they read like:
                        //
                        //   - isJumping is set ONLY in the else branch of the jump block, i.e.
                        //     when a jump was REFUSED because the player was already rising too
                        //     fast. A successful jump never sets it.
                        //   - both are cleared the moment the jump key is RELEASED, which on a
                        //     tap is one or two frames after the press - long before the player
                        //     has cleared the 0.4 unit ground threshold that makes 'inAir' true.
                        //
                        // So on a normal tap jump both flags read false while the player was
                        // still grounded and rising, the vertical speed was zeroed, and the
                        // velocity servo turned the difference into
                        // 'setForce(velocityError * mass / timeStep)' - one physics timestep worth
                        // of force against the full jump speed. That is the slam into the ground
                        // that felt like a gravity of -100, and at a ledge it is also why the
                        // player hung there: he never rose, so he never got 'inAir', while the
                        // wall separation kept cancelling his horizontal input.
                    }
                    else
                    {
                        // Project the movement onto the ground plane and rebuild the vertical
                        // speed from the surface instead of remembering it.
                        directionMove -= upDir * slopeSpeed;

                        if (upwardSpeed > 0.0f)
                        {
                            verticalVelocity = Ogre::Vector3::ZERO;
                        }
                    }
                }
            }
        }

        // -------------------------------------------------------------------------
        // Slippery ground (ice, 'Slippery Categories')
        //
        // On a slippery slope the feet find no grip: the uphill part of the walk is dropped, so the player can not walk up, and the slide below
        // carries him down - standing or ducked, with or without 'Can Slide'. Ducked he slides like with the slide ability, standing a bit slower.
        // On flat slippery ground a running slide runs out much later than on normal ground.
        // -------------------------------------------------------------------------

        // Tune here.
        // 'iceMinSteepness' is the COSINE of the slope angle like 'duckSlideMinSteepness' below: 0.996 is about 5 degrees, flatter slippery
        // ground does not pull the player down.
        // 'iceStandFeel' and 'iceStandMaxSpeed' are the slide while standing, ducked the duck slide values below apply (on ice without friction).
        // 'iceDeceleration' is how fast a slide runs out on flat slippery ground (normal ground: 'duckSlideDeceleration').
        const Ogre::Real iceMinSteepness = 0.996f;
        const Ogre::Real iceStandFeel = 2.0f;
        const Ogre::Real iceStandMaxSpeed = 12.0f;
        const Ogre::Real iceDeceleration = 3.0f;

        GameObject* groundBelow = this->playerController->getHitGameObjectBelow();
        const bool onSlipperyGround = true == slideGrounded && true == this->playerController->isSlipperyGround(groundBelow);

        // Attention: a jump from the ice must keep its vertical speed. The slide below sets the vertical velocity to zero while it carries the
        // player down, which would swallow the jump right after the take off.
        //
        // Jumping again and again carried the player up any slippery slope, because the slope rule only worked on the ground
        // and the air control walked him a bit uphill in every flight. Now the downhill direction of the slope is remembered (iceJumpDownhill)
        // as long as he stands on it, and kept for the whole flight of a jump from it: jumping is allowed, but the uphill part of the movement
        // is dropped until he lands on ground that is not a slippery slope.
        bool onSlipperySlope = false;
        bool slipperySlopeBelow = false;
        if (true == onSlipperyGround)
        {
            Ogre::Vector3 iceNormal = this->playerController->getNormal();
            if (iceNormal.squaredLength() > 0.0001f)
            {
                iceNormal.normalise();
                const Ogre::Real iceNormalDotUp = iceNormal.dotProduct(upDir);
                if (iceNormalDotUp > 0.5f && iceNormalDotUp < iceMinSteepness)
                {
                    slipperySlopeBelow = true;

                    // The horizontal part of the ground normal points downhill. A walk against it is a walk uphill and gets no grip.
                    Ogre::Vector3 downhillFlat = iceNormal - upDir * iceNormalDotUp;
                    if (downhillFlat.squaredLength() > 0.0001f)
                    {
                        downhillFlat.normalise();
                        this->iceJumpDownhill = downhillFlat;
                    }

                    if (this->slopeJumpTimer <= 0.0f)
                    {
                        onSlipperySlope = true;
                        if (directionMove.dotProduct(downhillFlat) < 0.0f)
                        {
                            directionMove = Ogre::Vector3::ZERO;
                        }
                    }
                }
            }
        }

        // Landed on other ground (normal ground or flat ice): the uphill lock of the last slippery slope is over.
        if (false == slipperySlopeBelow && true == slideGrounded && this->slopeJumpTimer <= 0.0f)
        {
            this->iceJumpDownhill = Ogre::Vector3::ZERO;
        }

        // On the slippery slope and in the flight of a jump from it: no uphill movement, the downhill and the sideways part stay.
        if (false == this->iceJumpDownhill.isZeroLength())
        {
            const Ogre::Real uphillPart = directionMove.dotProduct(this->iceJumpDownhill);
            if (uphillPart < 0.0f)
            {
                directionMove -= this->iceJumpDownhill * uphillPart;
            }
        }

        // -------------------------------------------------------------------------
        // Sliding downhill while ducked
        //
        // Runs AFTER the slope handling above, which has already rebuilt the vertical speed from the surface. The slide is then simply added
        // on top as a velocity along the downhill direction, so it goes through the same single velocity servo as everything else instead of
        // being a second, competing force.
        //
        // The speed builds up and decays over time rather than switching on and off: a slide that starts at full speed reads as being pushed,
        // and one that stops dead at the end of the slope reads as hitting a wall.
        //
        // Attention: the acceleration is NOT a fixed number any more. It used to be
        //
        //     steepness        = (minSteepness - normalDotUp) / (minSteepness - 0.5)
        //     duckSlideSpeed  += 12.0 * steepness * dt
        //
        // which on a 45 degree ramp (normalDotUp = 0.707) gives a factor of 0.54 and therefore 6.5 units per second squared - and the slide
        // ALWAYS started at zero, even when the player ducked out of a full run. Building 6.5 up from a standstill on a ramp that is a few
        // units long never reaches more than a crawl, which is the slow motion slide.
        //
        // Now it is the real thing: a = g * (sin(angle) - friction * cos(angle)), the textbook acceleration of a body on an inclined plane,
        // multiplied by a feel factor. And the slide TAKES OVER the speed the player already carries downhill, so ducking while running
        // continues the movement instead of braking it down to zero first.
        // -------------------------------------------------------------------------

        // Tune here.
        // 'duckSlideMinSteepness' is the COSINE of the slope angle, so a SMALLER value means a STEEPER slope: 0.866 is 30 degrees, below
        // that nothing slides. 0.5 (60 degrees) is where walkable ground ends. With 0.97 (14 degrees) the slide shoes slid fast over every
        // grass hill of a ProceduralPlatform. Slippery ground (ice ramps, 'Slippery Categories') keeps its own much flatter 'iceMinSteepness'.
        // 'duckSlideFriction' is the friction coefficient of the slide: 0.0 is ice, and from tan(angle) upwards nothing moves at all any more
        // (0.15 means everything steeper than about 9 degrees slides).
        // 'duckSlideFeel' scales the whole thing, because a physically exact slide feels sluggish in a jump n run.
        /*const Ogre::Real duckSlideMinSteepness = 0.97f;
        const Ogre::Real duckSlideFriction = 0.15f;
        const Ogre::Real duckSlideFeel = 1.6f;
        const Ogre::Real duckSlideMaxSpeed = 18.0f;
        const Ogre::Real duckSlideDeceleration = 14.0f;*/
        const Ogre::Real duckSlideMinSteepness = 0.866f;
        const Ogre::Real duckSlideFriction = 0.05f;
        const Ogre::Real duckSlideFeel = 3.0f;
        const Ogre::Real duckSlideMaxSpeed = 20.0f;
        const Ogre::Real duckSlideDeceleration = 14.0f;

        // Flip to true if the slide still feels wrong. Logs the ground normal every 30th frame while ducked, so the log stays readable - the
        // interesting number is 'normalDotUp': on a 45 degree ramp it must read about 0.707. Anything near 1.0 means the ground rays are
        // reporting a flat normal instead of the ramp, and then the slide is not the problem.
        const bool showDuckSlideDiagnostics = false;

        bool isSlidingDownhill = false;

        // The duck slide needs the ability, the slide on a slippery slope does not (ducked or standing)
        const bool duckSliding = true == this->playerController->getCanSlide() && true == this->duckedOnce;
        // Standing on the ice the player slides slower than ducked
        const bool iceStandSlide = true == onSlipperySlope && false == this->duckedOnce;

        if ((true == duckSliding || true == onSlipperySlope) && true == slideGrounded && nullptr != groundBelow)
        {
            Ogre::Vector3 groundNormal = this->playerController->getNormal();
            if (groundNormal.squaredLength() > 0.0001f)
            {
                groundNormal.normalise();

                const Ogre::Real normalDotUp = groundNormal.dotProduct(upDir);

                if (true == showDuckSlideDiagnostics)
                {
                    static unsigned int duckSlideLogCounter = 0;
                    duckSlideLogCounter++;
                    if (0 == duckSlideLogCounter % 30)
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                            "[WalkingStateJumpNRun] duck slide: normalDotUp: " + Ogre::StringConverter::toString(normalDotUp) + " slideSpeed: " + Ogre::StringConverter::toString(this->duckSlideSpeed));
                    }
                }

                // Walkable ground only, and only from the minimum steepness on (slippery ground from a much flatter angle)
                const Ogre::Real minSteepness = (true == onSlipperySlope) ? iceMinSteepness : duckSlideMinSteepness;
                if (normalDotUp > 0.5f && normalDotUp < minSteepness)
                {
                    // Downhill is gravity projected onto the ground plane
                    Ogre::Vector3 downhillDirection = gravityDir - groundNormal * gravityDir.dotProduct(groundNormal);
                    if (downhillDirection.squaredLength() > 0.0001f)
                    {
                        downhillDirection.normalise();

                        // Textbook acceleration on an inclined plane. normalDotUp IS the cosine of the slope angle, the sine follows from it.
                        const Ogre::Real cosSlope = normalDotUp;
                        const Ogre::Real sinSlope = Ogre::Math::Sqrt(std::max(0.0f, 1.0f - cosSlope * cosSlope));

                        // The gravity of the player himself, not a constant: a level with a different gravity slides accordingly.
                        Ogre::Real gravityMagnitude = this->playerController->getPhysicsComponent()->getGravity().length();
                        if (gravityMagnitude < 1.0f)
                        {
                            gravityMagnitude = 19.8f;
                        }

                        // Ice has no friction, standing on it has its own feel
                        const Ogre::Real slideFriction = (true == onSlipperySlope) ? 0.0f : duckSlideFriction;
                        const Ogre::Real slideFeel = (true == iceStandSlide) ? iceStandFeel : duckSlideFeel;

                        Ogre::Real slideAcceleration = gravityMagnitude * (sinSlope - slideFriction * cosSlope) * slideFeel;
                        if (slideAcceleration < 0.0f)
                        {
                            slideAcceleration = 0.0f;
                        }

                        // Starting the slide takes over the speed the player ALREADY carries downhill. Without this every slide began at zero,
                        // so ducking out of a full run first braked the player to a standstill and then crawled up again.
                        if (this->duckSlideSpeed <= 0.0f)
                        {
                            const Ogre::Real currentDownhillSpeed = currentVelocity.dotProduct(downhillDirection);
                            if (currentDownhillSpeed > 0.0f)
                            {
                                this->duckSlideSpeed = currentDownhillSpeed;
                            }
                        }

                        this->duckSlideSpeed += slideAcceleration * dt;
                        const Ogre::Real slideMaxSpeed = (true == iceStandSlide) ? iceStandMaxSpeed : duckSlideMaxSpeed;
                        if (this->duckSlideSpeed > slideMaxSpeed)
                        {
                            this->duckSlideSpeed = slideMaxSpeed;
                        }

                        this->duckSlideDirection = downhillDirection;
                        isSlidingDownhill = true;
                    }
                }
            }
        }

        if (true == showDuckSlideDiagnostics && true == this->duckedOnce)
        {
            /*static unsigned int duckSlideStateLogCounter = 0;
            duckSlideStateLogCounter++;
            if (0 == duckSlideStateLogCounter % 30)
            {
                Ogre::Vector3 diagnosticNormal = this->playerController->getNormal();
                if (diagnosticNormal.squaredLength() > 0.0001f)
                {
                    diagnosticNormal.normalise();
                }
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WalkingStateJumpNRun] duck slide state: inAir: " + Ogre::StringConverter::toString(this->inAir) +
                                                                                        " slideGrounded: " + Ogre::StringConverter::toString(slideGrounded) + " sliding: " + Ogre::StringConverter::toString(isSlidingDownhill) +
                                                                                        " normalDotUp: " + Ogre::StringConverter::toString(diagnosticNormal.dotProduct(upDir)) + " slideSpeed: " + Ogre::StringConverter::toString(this->duckSlideSpeed) +
                                                                                        " velocity: " + Ogre::StringConverter::toString(currentVelocity.length()));
            }*/
        }

        // Only a real fall resets the slide, see 'slideGrounded' above.
        if (false == slideGrounded)
        {
            // Attention: no coasting in the air. The run-out used to keep nearly the full speed for
            // more than a second, which carried the player straight across a gap and dropped him onto
            // the next platform still sliding - where the slope branch picked that speed up again and
            // added on top of it.
            this->duckSlideSpeed = 0.0f;
            this->duckSlideDirection = Ogre::Vector3::ZERO;
        }
        else if (false == isSlidingDownhill)
        {
            // Not steep enough anymore or standing up: the slide runs out instead of stopping dead. On flat ice it glides on much longer.
            this->duckSlideSpeed -= ((true == onSlipperyGround) ? iceDeceleration : duckSlideDeceleration) * dt;
            if (this->duckSlideSpeed < 0.1f)
            {
                this->duckSlideSpeed = 0.0f;
                this->duckSlideDirection = Ogre::Vector3::ZERO;
            }
        }

        // Attention: the speed is applied HERE and not inside the branch above. Previously the velocity was only added while the slope was
        // steep enough, so the moment it flattened out the player stopped dead - the speed was still counted down, but nobody used it
        // anymore. Now the remembered direction keeps carrying him until the speed has really run out.
        if (this->duckSlideSpeed > 0.0f)
        {
            Ogre::Vector3 slideDirection = this->duckSlideDirection;

            if (false == isSlidingDownhill)
            {
                // Coasting out on flatter ground: only the horizontal part. The remembered downhill direction still points into the ground
                // and would press the player into the surface there.
                slideDirection -= upDir * slideDirection.dotProduct(upDir);
            }

            if (slideDirection.squaredLength() > 0.0001f)
            {
                slideDirection.normalise();
                directionMove += slideDirection * this->duckSlideSpeed;

                if (true == isSlidingDownhill)
                {
                    // The slide follows the surface, the downhill direction already contains the downward part. Keeping the remembered
                    // falling speed on top of it would push the player into the ground and make the contact solver fight the servo.
                    verticalVelocity = Ogre::Vector3::ZERO;
                }
            }
        }

        Ogre::Vector3 newVelocity = verticalVelocity + directionMove;

        if (false == this->hasPhysicsPlayerControllerComponent)
        {
            this->playerController->getPhysicsComponent()->applyRequiredForceForVelocity(newVelocity);
        }
        else
        {
            static_cast<PhysicsPlayerControllerComponent*>(this->playerController->getPhysicsComponent())->move(0.0f, tempSpeed, heading);
        }

        // -------------------------------------------------------------------------
        // Wall separation, expressed as a velocity nudge rather than a raw
        // additive force. A separate additive force fights the moveForce computed
        // below (moveForce = velocityError * mass / timeStep, which targets
        // newVelocity exactly), causing a feedback loop whose strength depends on
        // the angle between input direction and wall normal -- that was the
        // direction-dependent jitter. Folding the push into newVelocity itself
        // keeps everything driven by the same single target-velocity computation.
        // -------------------------------------------------------------------------
        if (nullptr != this->playerController->getHitGameObjectFront())
        {
            const Ogre::Vector3 wallNormal = this->playerController->getFrontNormal();
            if (Ogre::Vector3::ZERO != wallNormal)
            {
                const Ogre::Real wallPushSpeed = 0.3f; // small outward speed in m/s, tune to taste
                newVelocity += wallNormal * wallPushSpeed;
            }
        }

        // Walk sound -- only when grounded and actually TRANSLATING.
        //
        // Not 'direction': in 2D that carries the FACING and deliberately survives releasing
        // the key, so it was true forever once the player had walked once and the step sound
        // ran permanently.
        //
        // Not 'anyMove' either: that is true for any of the four direction keys, and in 2D up
        // and down move the player nowhere - yet the steps were heard. The honest test is the
        // movement this frame actually produced: keyDirection is only filled for the keys that
        // really translate, and tempSpeed is zero while the player is held in place.
        //
        // A 180 degree turn still does not count: while 'directionChanged' is set the player
        // is rotating on the spot.
        //
        // Not while the player stands against a wall either: the movement into it is dropped, he stands still (wallStandTimer, see the
        // movement branch), and the steps went on.
        const bool isTranslating = (this->keyDirection.squaredLength() > 0.0001f) && (Ogre::Math::Abs(tempSpeed) > 0.0001f) && this->wallStandTimer <= 0.0f;

        // No steps while ducked (crouched walk = sneaking, or the duck slide).
        if (false == this->inAir && true == isTranslating && false == this->directionChanged && false == this->duckedOnce)
        {
            this->walkSound->play();
            this->walkSound->setVelocity(newVelocity);
            this->walkSound->setPitch(0.65f);
            // Same as for the landing: louder than the former fixed 0.35 and with the sound volume of the options.
            this->walkSound->setGain(0.8f * static_cast<Ogre::Real>(OgreALModule::getInstance()->getSoundVolume()) * 0.01f);
        }

        // Jump key release resets all jump state so the next press can trigger again.
        if (false == inputDeviceModule->isActionDown(NOWA_A_JUMP))
        {
            this->tryJump = false;
            this->isJumping = false;
            this->canDoubleJump = true;
        }

        // -------------------------------------------------------------------------
        // Single addTime call at the end -- always. Mirrors the click2point pattern.
        // -------------------------------------------------------------------------
        // The planned salto may run faster (saltoSpeedFactor), every other clip at its normal speed. saltoEndTime is 0 whenever no planned salto runs.
        const Ogre::Real saltoFactor = (this->saltoEndTime > 0.0f) ? this->saltoSpeedFactor : 1.0f;
        this->playerController->getAnimationBlender()->addTime(dt * tempAnimationSpeed * saltoFactor / this->playerController->getAnimationBlender()->getLength(), this->playerController->getClassName());
    }

    void WalkingStateJumpNRunBase::exit(GameObject* player)
    {
        // E.g. the knockback or the ragdoll state takes over in the middle of a crouched walk: its walk overlay must not stay.
        this->stopDuckWalkOverlay();
    }

    void WalkingStateJumpNRunBase::updateDuckWalkOverlay(void)
    {
        NOWA::AnimationBlenderV2* animationBlender = this->playerController->getAnimationBlender();
        if (nullptr == animationBlender || false == animationBlender->hasAnimation(NOWA::AnimationBlenderV2::ANIM_WALK_NORTH))
        {
            return;
        }

        if (true == this->duckWalkOverlayOwned)
        {
            const Ogre::Real overlayLength = animationBlender->getOverlayLength();

            // The own overlay loops, so it only ends when someone cleared it. Then it is started again below.
            if (false == animationBlender->isOverlayAnimationActive())
            {
                this->stopDuckWalkOverlay();
            }
            // The length of the own walk overlay is taken, as soon as the render thread has started it.
            else if (this->duckWalkOverlayLength <= 0.0f)
            {
                this->duckWalkOverlayLength = overlayLength;
                return;
            }
            // Another overlay took over, e.g. the attack swing of a script (it replaces the overlay without asking): it gets its influence and speed
            // back and runs as it should. The crouched walk waits until it is over and starts its overlay again.
            else if (overlayLength > 0.0f && Ogre::Math::Abs(overlayLength - this->duckWalkOverlayLength) > 0.01f)
            {
                animationBlender->setOverlaySpeed(this->duckWalkSavedOverlaySpeed);
                animationBlender->setOverlayInfluence(this->duckWalkSavedChainInfluence, this->duckWalkSavedOutsideInfluence);
                this->duckWalkOverlayOwned = false;
                this->duckWalkOverlayLength = 0.0f;
                return;
            }
            else
            {
                return;
            }
        }

        // Another overlay is running (e.g. a swing): it is not cut off, the crouched walk then glides in the duck pose until it is over.
        if (true == animationBlender->isOverlayAnimationActive())
        {
            return;
        }

        this->duckWalkSavedChainInfluence = animationBlender->getOverlayChainInfluence();
        this->duckWalkSavedOutsideInfluence = animationBlender->getOverlayOutsideInfluence();
        this->duckWalkSavedOverlaySpeed = animationBlender->getOverlaySpeed();

        // The walk clip is made for the walking speed: slower steps for the slow crouched walk, else the feet slide.
        // The plain speed ratio (1.5 / walk speed, at least 0.3) was far too slow. Crouched steps are much shorter than
        // walking steps, so the clip runs 'crouchStepFactor' times the ratio, between 0.7 and 1.2. Tune here.
        const Ogre::Real crouchStepFactor = 3.0f;
        Ogre::Real overlaySpeed = 1.0f;
        const Ogre::Real walkSpeed = this->playerController->getPhysicsComponent()->getSpeed();
        if (walkSpeed > 0.01f)
        {
            overlaySpeed = Ogre::Math::Clamp(crouchStepFactor * this->playerController->getDuckWalkSpeed() / walkSpeed, 0.7f, 1.2f);
        }

        // The walk share is the overlay influence: inside the chain the walk takes 'Duck Walk Weight', the held duck pose of the main clip the rest.
        // The same share outside the chain (root), so the whole body moves alike. Set before the overlay, so it starts with it.
        const Ogre::Real walkWeight = this->playerController->getDuckWalkWeight();
        animationBlender->setOverlaySpeed(overlaySpeed);
        animationBlender->setOverlayInfluence(walkWeight, walkWeight);

        const Ogre::String duckWalkBone = this->playerController->getDuckWalkBone();
        if (true == duckWalkBone.empty())
        {
            animationBlender->setOverlayAnimation(NOWA::AnimationBlenderV2::ANIM_WALK_NORTH, 0.2f, true);
        }
        else
        {
            animationBlender->setOverlayAnimationForBoneChain(NOWA::AnimationBlenderV2::ANIM_WALK_NORTH, duckWalkBone, 0.2f, true);
        }

        this->duckWalkOverlayOwned = true;
        this->duckWalkOverlayLength = 0.0f;
    }

    void WalkingStateJumpNRunBase::stopDuckWalkOverlay(void)
    {
        if (false == this->duckWalkOverlayOwned)
        {
            return;
        }

        this->duckWalkOverlayOwned = false;
        this->duckWalkOverlayLength = 0.0f;

        if (nullptr == this->playerController)
        {
            return;
        }

        NOWA::AnimationBlenderV2* animationBlender = this->playerController->getAnimationBlender();
        if (nullptr == animationBlender)
        {
            return;
        }

        // Cut at once: with a fade the overlay would run out with the given back influence (a swing usually takes the chain fully), the walk
        // would snap over the duck pose for the length of the fade.
        animationBlender->clearOverlayAnimation(0.0f);
        animationBlender->setOverlaySpeed(this->duckWalkSavedOverlaySpeed);
        animationBlender->setOverlayInfluence(this->duckWalkSavedChainInfluence, this->duckWalkSavedOutsideInfluence);
    }

    //---------------------------WalkingStateJumpNRun2D-------------------

    WalkingStateJumpNRun2D::WalkingStateJumpNRun2D() : WalkingStateJumpNRunBase()
    {
    }

    WalkingStateJumpNRun2D::~WalkingStateJumpNRun2D()
    {
    }

    bool WalkingStateJumpNRun2D::isFor2DState(void) const
    {
        return true;
    }

    void WalkingStateJumpNRun2D::updateMovement(Ogre::Real dt, InputDeviceModule* inputDeviceModule, bool movingUp, bool movingDown, bool movingLeft, bool movingRight, const Ogre::Vector3& upDir, Ogre::Real& tempSpeed, Ogre::Real& tempAnimationSpeed,
        Ogre::Real& yawAtSpeed, Ogre::Radian& heading, NOWA::AnimationBlenderV2::AnimID& animId)
    {
        // ---- 2D JumpNRun ------------------------------------------------
        if (true == this->directionChanged)
        {
            // Direction just reversed -- movement weight could be zeroed here
            // while the 90-degree turn completes.
        }

        if (true == movingLeft)
        {
            if (true == this->playerController->getUseAcceleration())
            {
                // Ramp instead of the hard switch the old code did at
                // runAfterWalkTime: the speed rises continuously from getSpeed() to
                // getMaxSpeed() over accelerationDuration seconds of uninterrupted
                // running. Jumping deliberately does NOT reset the timer - only a
                // direction change or hitting something in front does.
                this->accelerationTimer += dt;

                const Ogre::Real rampDuration = this->playerController->getAccelerationDuration();
                Ogre::Real rampFactor = this->accelerationTimer / rampDuration;
                if (rampFactor > 1.0f)
                {
                    rampFactor = 1.0f;
                }

                const Ogre::Real baseSpeed = this->playerController->getPhysicsComponent()->getSpeed();
                const Ogre::Real topSpeed = this->playerController->getPhysicsComponent()->getMaxSpeed();
                tempSpeed = (baseSpeed + (topSpeed - baseSpeed) * rampFactor) * this->playerController->getMoveWeight();

                // Walk first, then run while accelerating: after RunAfterWalkTime of uninterrupted running, or with
                // RunAfterWalkTime 0 from the middle of the ramp. Attention: formerly left and right had different rules
                // here (left: at once with RunAfterWalkTime 0, right: only from 80 % of the ramp).
                if (true == this->isRunAnimationOnRamp(rampFactor))
                {
                    animId = NOWA::AnimationBlenderV2::ANIM_RUN;
                    tempAnimationSpeed *= 0.5f;
                }
                else
                {
                    animId = NOWA::AnimationBlenderV2::ANIM_WALK_NORTH;
                }

                // Reported only on a real change, so a script is not flooded with
                // one call per frame.
                if (Ogre::Math::Abs(tempSpeed - this->lastReportedSpeed) > 0.01f)
                {
                    this->lastReportedSpeed = tempSpeed;
                    enqueuePlayerClosure(this->playerController->getAccelerationChangedClosure(), "reactOnAccelerationChanged", tempSpeed, topSpeed);
                }
            }
            else
            {
                // RunAfterWalkTime 0 means: never run, see the attribute description. Attention: formerly 0 meant
                // running at once, because walkCount (0) >= 0 was always true.
                if (this->playerController->getRunAfterWalkTime() > 0.0f)
                {
                    this->walkCount += dt;
                }
                if (this->playerController->getRunAfterWalkTime() > 0.0f && this->walkCount >= this->playerController->getRunAfterWalkTime())
                {
                    animId = NOWA::AnimationBlenderV2::ANIM_RUN;
                    tempSpeed = this->playerController->getPhysicsComponent()->getMaxSpeed() * this->playerController->getMoveWeight();
                    tempAnimationSpeed *= 0.5f;
                }
                else
                {
                    tempSpeed = this->playerController->getPhysicsComponent()->getSpeed() * this->playerController->getMoveWeight();
                    animId = NOWA::AnimationBlenderV2::ANIM_WALK_NORTH;
                }
            }
            this->direction = Direction::LEFT;
            this->keyDirection = Ogre::Vector3(-1.0f, 0.0f, 0.0f);
        }
        else if (true == movingRight)
        {
            if (true == this->playerController->getUseAcceleration())
            {
                // Ramp instead of the hard switch the old code did at
                // runAfterWalkTime: the speed rises continuously from getSpeed() to
                // getMaxSpeed() over accelerationDuration seconds of uninterrupted
                // running. Jumping deliberately does NOT reset the timer - only a
                // direction change or hitting something in front does.
                this->accelerationTimer += dt;

                const Ogre::Real rampDuration = this->playerController->getAccelerationDuration();
                Ogre::Real rampFactor = this->accelerationTimer / rampDuration;
                if (rampFactor > 1.0f)
                {
                    rampFactor = 1.0f;
                }

                const Ogre::Real baseSpeed = this->playerController->getPhysicsComponent()->getSpeed();
                const Ogre::Real topSpeed = this->playerController->getPhysicsComponent()->getMaxSpeed();
                tempSpeed = (baseSpeed + (topSpeed - baseSpeed) * rampFactor) * this->playerController->getMoveWeight();

                // Same rule as for the left direction, see isRunAnimationOnRamp.
                if (true == this->isRunAnimationOnRamp(rampFactor))
                {
                    animId = NOWA::AnimationBlenderV2::ANIM_RUN;
                    tempAnimationSpeed *= 0.5f;
                }
                else
                {
                    animId = NOWA::AnimationBlenderV2::ANIM_WALK_NORTH;
                }

                // Reported only on a real change, so a script is not flooded with
                // one call per frame.
                if (Ogre::Math::Abs(tempSpeed - this->lastReportedSpeed) > 0.01f)
                {
                    this->lastReportedSpeed = tempSpeed;
                    enqueuePlayerClosure(this->playerController->getAccelerationChangedClosure(), "reactOnAccelerationChanged", tempSpeed, topSpeed);
                }
            }
            else
            {
                // RunAfterWalkTime 0 means: never run, see the attribute description. Attention: formerly 0 meant
                // running at once, because walkCount (0) >= 0 was always true.
                if (this->playerController->getRunAfterWalkTime() > 0.0f)
                {
                    this->walkCount += dt;
                }
                if (this->playerController->getRunAfterWalkTime() > 0.0f && this->walkCount >= this->playerController->getRunAfterWalkTime())
                {
                    animId = NOWA::AnimationBlenderV2::ANIM_RUN;
                    tempSpeed = this->playerController->getPhysicsComponent()->getMaxSpeed() * this->playerController->getMoveWeight();
                    tempAnimationSpeed *= 0.5f;
                }
                else
                {
                    tempSpeed = this->playerController->getPhysicsComponent()->getSpeed() * this->playerController->getMoveWeight();
                    animId = NOWA::AnimationBlenderV2::ANIM_WALK_NORTH;
                }
            }
            this->direction = Direction::RIGHT;
            this->keyDirection = Ogre::Vector3(1.0f, 0.0f, 0.0f);
        }

        // Against a wall the player stands instead of walking on the spot, against a pushable body ('Push Categories', e.g. a crate)
        // he pushes it. Both normals come from the physics contact callback and only count, when the key points into them.
        // They are valid for one frame and do not arrive in every frame (deferred contacts), so the animation is held a moment,
        // else it flickers between walking and standing. A reversed key ends both at once.
        {
            const Ogre::Real wallAnimationHoldTime = 0.15f;
            // How straight the key has to point into the wall: a wall touched at the side does not stop the walk animation.
            const Ogre::Real minIntoWall = 0.7f;
            const Ogre::Vector3 pushNormal = this->playerController->getPushNormal();
            const Ogre::Vector3 blockedNormal = this->playerController->getBlockedWallNormal();

            if (this->oldDirection != this->direction)
            {
                this->wallStandTimer = 0.0f;
                this->pushAnimationTimer = 0.0f;
            }

            if (pushNormal.squaredLength() > 0.0001f && this->keyDirection.dotProduct(-pushNormal) > minIntoWall)
            {
                this->pushAnimationTimer = wallAnimationHoldTime;
                this->wallStandTimer = 0.0f;
            }
            else if (blockedNormal.squaredLength() > 0.0001f && this->keyDirection.dotProduct(-blockedNormal) > minIntoWall)
            {
                this->wallStandTimer = wallAnimationHoldTime;
                this->pushAnimationTimer = 0.0f;
            }
            else
            {
                this->wallStandTimer = std::max(0.0f, this->wallStandTimer - dt);
                this->pushAnimationTimer = std::max(0.0f, this->pushAnimationTimer - dt);
            }

            if (this->pushAnimationTimer > 0.0f)
            {
                // Pushing is slower than walking. The velocity servo steers the player to this speed with whatever force it takes,
                // at full walking speed even a heavy crate would be shoved along as if it weighed nothing.
                const Ogre::Real pushSpeedFactor = 0.5f;
                tempSpeed *= pushSpeedFactor;
                this->accelerationTimer = 0.0f;
                this->walkCount = 0.0f;
                // Without 'Anim Push' the walk animation stays. Attention: hasAnimation alone is not enough, "None" is registered as well.
                const Ogre::String pushAnimationName = this->playerController->getAnimationName(15);
                if (false == pushAnimationName.empty() && "None" != pushAnimationName)
                {
                    animId = NOWA::AnimationBlenderV2::ANIM_PUSH;
                }
                else
                {
                    animId = NOWA::AnimationBlenderV2::ANIM_WALK_NORTH;
                }
            }
            else if (this->wallStandTimer > 0.0f)
            {
                // The movement into the wall is dropped anyway (see blockedWallNormal below), so he just stands there.
                animId = NOWA::AnimationBlenderV2::ANIM_IDLE_1;
                this->accelerationTimer = 0.0f;
                this->walkCount = 0.0f;
            }
        }

        if (this->oldDirection != this->direction)
        {
            this->directionChanged = true;
            this->walkCount = 0.0f;

            // A reversal kills the momentum, so the ramp starts over. In 3D steering left / right while walking forward changes the direction
            // too, there only releasing the forward key resets the ramp (see the 3D movement above).
            if (true == this->isFor2DState())
            {
                this->accelerationTimer = 0.0f;
                this->lastReportedSpeed = 0.0f;
            }

            enqueuePlayerClosure(this->playerController->getDirectionChangedClosure(), "reactOnDirectionChanged", static_cast<int>(this->oldDirection), static_cast<int>(this->direction));
        }

        // Running into a wall stops the acceleration as well - the player is no
        // longer making progress, so the ramp must not keep filling up.
        // Attention: only a wall. The lower front ray (0.2 above the feet, 0.5 long) also hits the ground in front on
        // a slope or a small step, which reset the ramp again and again, so there was no run animation and no wind.
        if (nullptr != this->playerController->getHitGameObjectFront())
        {
            Ogre::Vector3 frontNormal = this->playerController->getFrontNormal();
            if (frontNormal.squaredLength() > 0.0001f)
            {
                frontNormal.normalise();
                // More than 75 degrees away from up counts as a wall (cos(75) = 0.2588). Up is the opposite of the gravity, not world Y:
                // on a planet the ground in front of the player is tilted against world Y, and was taken for a wall, which reset the ramp every frame.
                const Ogre::Vector3 wallUpDir = upDir.isZeroLength() ? Ogre::Vector3::UNIT_Y : upDir.normalisedCopy();
                if (Ogre::Math::Abs(frontNormal.dotProduct(wallUpDir)) < 0.2588f)
                {
                    this->accelerationTimer = 0.0f;
                    this->lastReportedSpeed = 0.0f;
                }
            }
        }

        // The turn itself is NOT handled here anymore, see updateRotation: it has to
        // keep running even when the key is released, otherwise a 180 degree turn
        // aborts halfway through.
    }

    void WalkingStateJumpNRun2D::updateRotation(Ogre::Real dt, const Ogre::Vector3& gravityDir, Ogre::Real yawAtSpeed)
    {
        // 2D turning -- runs EVERY frame, independent of the movement (updateMovement).
        //
        // This used to sit inside the movement branch, so it only ran while a direction
        // key was held down: releasing the key mid turn left the player half rotated, and
        // the idle branch reset direction to NONE so the next press was detected as yet
        // another change. One tap now turns the player a full 180 degrees, as intended.
        //
        // setOrientation() is deliberately NOT used anywhere in here.
        //
        // It overwrites the very transform the physics step just handed to the render
        // thread for interpolation, so the node is yanked back and forth between the
        // interpolated and the forced value - that is the flickering. The 3D branch
        // never calls it either; it steers purely through omega forces. The original lua
        // version noted the same thing, adding that setOrientation also corrupts the
        // ragdoll and makes the arms fly around.
        const Ogre::Real targetDegree = (Direction::LEFT == this->direction) ? -90.0f : 90.0f;
        if (true == this->directionChanged)
        {
            this->boringTimer = 0.0f;

            const Ogre::Real currentDegree = this->playerController->getPhysicsComponent()->getOrientation().getYaw().valueDegrees();

            // The angle that is still to be turned, measured IN the turn direction (RIGHT turns with a positive, LEFT with a negative
            // yaw speed), 0 .. 360.
            // Attention: formerly the turn only ended inside a fixed window of +-2 degrees. With the rotation speed (10 rad/s) the
            // player turns about 5 degrees per logic step (120 per second), so the window was jumped over most of the time and the
            // player turned on for a whole second round until he happened to land inside it - he turned twice, only sometimes once.
            // Now the turn ends as soon as the rest is not more than what one step turns, or when the target has just been passed
            // (the rest then is almost 360). The few remaining degrees are done by the holding branch below (applyOmegaForceRotateTo).
            Ogre::Real remainingDegree = (Direction::RIGHT == this->direction) ? (targetDegree - currentDegree) : (currentDegree - targetDegree);
            remainingDegree = std::fmod(remainingDegree, 360.0f);
            if (remainingDegree < 0.0f)
            {
                remainingDegree += 360.0f;
            }

            const Ogre::Real degreePerStep = Ogre::Radian(this->playerController->getRotationSpeed() * dt).valueDegrees();
            const bool targetReached = remainingDegree <= std::max(2.0f, degreePerStep);
            const bool targetPassed = remainingDegree >= 270.0f;

            if (true == targetReached || true == targetPassed)
            {
                this->directionChanged = false;
                this->playerController->getPhysicsComponent()->applyOmegaForce(Ogre::Vector3::ZERO);
            }
            else
            {
                const Ogre::Real turnSpeed = (Direction::RIGHT == this->direction) ? this->playerController->getRotationSpeed() : -this->playerController->getRotationSpeed();
                this->playerController->getPhysicsComponent()->applyOmegaForce(Ogre::Vector3(0.0f, turnSpeed, 0.0f));
            }
        }

        else if (Direction::NONE != this->direction)
        {
            // Holds the facing against collisions and ragdoll disturbances, driven by
            // the physics instead of forcing the transform - but only once it has
            // actually drifted. Issuing a rotation command on every single frame keeps
            // overwriting omegaForceCommand and never lets the body settle.
            const Ogre::Real currentDegree = this->playerController->getPhysicsComponent()->getOrientation().getYaw().valueDegrees();

            if (Ogre::Math::Abs(currentDegree - targetDegree) > 2.0f)
            {
                const Ogre::Quaternion targetOrientation(Ogre::Degree(targetDegree), Ogre::Vector3::UNIT_Y);
                this->playerController->getPhysicsComponent()->applyOmegaForceRotateTo(targetOrientation, Ogre::Vector3::UNIT_Y, 10.0f);
            }
            else
            {
                // Attention: the dead zone MUST command a zero omega, it cannot just stop
                // commanding.
                //
                // PhysicsActiveComponent::moveCallback latches the last omega and keeps
                // applying it on every substep; the latch is only released by a command of
                // ZERO. Falling silent here therefore left the previous rotation running:
                // the player turned into the dead zone, kept spinning on the old omega,
                // overshot, got a fresh command, overshot again - an endless wobble that
                // looks like the player spinning on the spot.
                this->playerController->getPhysicsComponent()->applyOmegaForce(Ogre::Vector3::ZERO);
            }
        }
    }

    //---------------------------WalkingStateJumpNRun3D-------------------

    WalkingStateJumpNRun3D::WalkingStateJumpNRun3D() : WalkingStateJumpNRunBase(), holdForward(Ogre::Vector3::UNIT_Z), holdForwardValid(false)
    {
    }

    WalkingStateJumpNRun3D::~WalkingStateJumpNRun3D()
    {
    }

    bool WalkingStateJumpNRun3D::isFor2DState(void) const
    {
        return false;
    }

    void WalkingStateJumpNRun3D::updateMovement(Ogre::Real dt, InputDeviceModule* inputDeviceModule, bool movingUp, bool movingDown, bool movingLeft, bool movingRight, const Ogre::Vector3& upDir, Ogre::Real& tempSpeed, Ogre::Real& tempAnimationSpeed,
        Ogre::Real& yawAtSpeed, Ogre::Radian& heading, NOWA::AnimationBlenderV2::AnimID& animId)
    {
        // ---- 3D movement ------------------------------------------------
        if (true == movingUp)
        {
            if (true == this->playerController->getUseAcceleration())
            {
                // Same ramp as in 2D: walking off at getSpeed(), then the speed rises to getMaxSpeed() over accelerationDuration
                // seconds of uninterrupted forward movement, and from the middle of the ramp (or after RunAfterWalkTime) the run clip plays.
                // Steering left / right does not break it, only releasing the forward key (see below) or a wall in front.
                this->accelerationTimer += dt;

                const Ogre::Real rampDuration = this->playerController->getAccelerationDuration();
                Ogre::Real rampFactor = rampDuration > 0.0f ? this->accelerationTimer / rampDuration : 1.0f;
                if (rampFactor > 1.0f)
                {
                    rampFactor = 1.0f;
                }

                const Ogre::Real baseSpeed = this->playerController->getPhysicsComponent()->getSpeed();
                const Ogre::Real topSpeed = this->playerController->getPhysicsComponent()->getMaxSpeed();
                tempSpeed = (baseSpeed + (topSpeed - baseSpeed) * rampFactor) * this->playerController->getMoveWeight();

                if (true == this->isRunAnimationOnRamp(rampFactor))
                {
                    animId = NOWA::AnimationBlenderV2::ANIM_RUN;
                    tempAnimationSpeed *= 0.5f;
                }
                else
                {
                    animId = NOWA::AnimationBlenderV2::ANIM_WALK_NORTH;
                }

                // Reported only on a real change, so a script is not flooded with one call per frame.
                if (Ogre::Math::Abs(tempSpeed - this->lastReportedSpeed) > 0.01f)
                {
                    this->lastReportedSpeed = tempSpeed;
                    enqueuePlayerClosure(this->playerController->getAccelerationChangedClosure(), "reactOnAccelerationChanged", tempSpeed, topSpeed);
                }
            }
            else
            {
                tempSpeed = this->playerController->getPhysicsComponent()->getSpeed() * this->playerController->getMoveWeight();
                animId = NOWA::AnimationBlenderV2::ANIM_WALK_NORTH;
            }
            this->direction = Direction::UP;
            this->keyDirection = this->playerController->getPhysicsComponent()->getForward();
        }
        else if (this->accelerationTimer > 0.0f)
        {
            // Forward released: the ramp starts over, and the script hears that the top speed is gone (e.g. the speed wind).
            this->accelerationTimer = 0.0f;
            this->lastReportedSpeed = 0.0f;
            enqueuePlayerClosure(this->playerController->getAccelerationChangedClosure(), "reactOnAccelerationChanged", this->playerController->getPhysicsComponent()->getSpeed(), this->playerController->getPhysicsComponent()->getMaxSpeed());
        }

        else if (true == movingDown)
        {
            tempAnimationSpeed = this->playerController->getAnimationSpeed() * 0.75f;
            this->playerController->setMoveWeight(1.0f);
            tempSpeed = -this->playerController->getPhysicsComponent()->getSpeed() * 0.5f * this->playerController->getMoveWeight();
            animId = NOWA::AnimationBlenderV2::ANIM_WALK_SOUTH;
            this->direction = Direction::DOWN;
            this->keyDirection = this->playerController->getPhysicsComponent()->getForward();
        }

        // Steering while walking forward or backward only turns the player: the walk / run clip and the direction stay, so the ramp, the
        // run clip and the wind are not broken by every steering correction. Only turning on the spot plays the turn clips.
        const bool walkingStraight = true == movingUp || true == movingDown;
        if (true == movingLeft)
        {
            if (false == walkingStraight)
            {
                animId = NOWA::AnimationBlenderV2::ANIM_WALK_WEST;
                this->direction = Direction::LEFT;
            }
            yawAtSpeed = this->playerController->getRotationSpeed();
            heading = heading + Ogre::Radian(this->playerController->getRotationSpeed()) * 0.1f;
        }
        else if (true == movingRight)
        {
            if (false == walkingStraight)
            {
                animId = NOWA::AnimationBlenderV2::ANIM_WALK_EAST;
                this->direction = Direction::RIGHT;
            }
            yawAtSpeed = -this->playerController->getRotationSpeed();
            heading = heading - Ogre::Radian(this->playerController->getRotationSpeed()) * 0.1f;
        }

        // Run or sneak -- only when a forward direction is active.
        if (inputDeviceModule->isActionDown(NOWA_A_RUN))
        {
            this->direction = Direction::UP;
            tempSpeed = this->playerController->getPhysicsComponent()->getMaxSpeed() * this->playerController->getMoveWeight();
            tempAnimationSpeed *= 0.8f;
            animId = NOWA::AnimationBlenderV2::ANIM_RUN;
        }
        else if (inputDeviceModule->isActionDown(NOWA_A_SNEAK) && true == movingUp)
        {
            this->direction = Direction::UP;
            tempSpeed = this->playerController->getPhysicsComponent()->getMinSpeed() * this->playerController->getMoveWeight();
            tempAnimationSpeed *= 0.5f;
            animId = NOWA::AnimationBlenderV2::ANIM_SNEAK;
        }
    }

    void WalkingStateJumpNRun3D::updateRotation(Ogre::Real dt, const Ogre::Vector3& gravityDir, Ogre::Real yawAtSpeed)
    {
        // -------------------------------------------------------------------------
        // Angular velocity (yaw) -- gravity-relative axis, already correct.
        // -------------------------------------------------------------------------
        Ogre::Vector3 desiredAngularVelocity = -gravityDir * yawAtSpeed;

        // Only in 3D: in 2D WalkingStateJumpNRun2D::updateRotation is the ONLY place
        // allowed to drive the rotation. Running both meant two competing angular
        // commands were written into omegaForceCommand in the same frame - this one
        // (applyOmegaForceKeepUpright) and then applyOmegaForceRotateTo - and the body was
        // pulled between them every frame, which is the flickering while walking. In 3D
        // nothing changes, this branch stays the only rotation source.
        if (false == this->hasPhysicsPlayerControllerComponent)
        {
            PhysicsActiveComponent* physicsComponent = this->playerController->getPhysicsComponent();
            if (yawAtSpeed != 0.0f)
            {
                // Steering: the new heading is taken over as soon as the key is released
                this->holdForwardValid = false;
                physicsComponent->applyOmegaForce(desiredAngularVelocity);
                return;
            }

            const Ogre::Vector3 up = -gravityDir;
            Ogre::Vector3 currentForward = physicsComponent->getOrientation() * this->playerController->getOwner()->getDefaultDirection();
            currentForward = currentForward - up * currentForward.dotProduct(up);
            if (currentForward.squaredLength() < 1e-6f)
            {
                this->holdForwardValid = false;
                physicsComponent->applyOmegaForceKeepUpright(10.0f);
                return;
            }
            currentForward.normalise();

            // The held heading is laid into the current ground plane every frame: walking over a planet turns up, the heading goes along
            Ogre::Vector3 targetForward = this->holdForward - up * this->holdForward.dotProduct(up);
            if (false == this->holdForwardValid || targetForward.squaredLength() < 1e-6f)
            {
                targetForward = currentForward;
            }
            else
            {
                targetForward.normalise();
                // Turned far by something else (Lua, a teleport, a hit): that is the new heading
                if (currentForward.dotProduct(targetForward) < 0.7f)
                {
                    targetForward = currentForward;
                }
            }
            this->holdForward = targetForward;
            this->holdForwardValid = true;

            // Level the body to up and turn it back to the held heading (yaw, pitch and roll in one go)
            const Ogre::Quaternion currentOrientation = physicsComponent->getOrientation();
            const Ogre::Vector3 currentUp = currentOrientation * Ogre::Vector3::UNIT_Y;
            const Ogre::Quaternion uprightRotation = currentUp.getRotationTo(up);
            Ogre::Vector3 levelledForward = uprightRotation * (currentOrientation * this->playerController->getOwner()->getDefaultDirection());
            levelledForward = levelledForward - up * levelledForward.dotProduct(up);
            if (levelledForward.squaredLength() < 1e-6f)
            {
                physicsComponent->applyOmegaForceKeepUpright(10.0f);
                return;
            }
            levelledForward.normalise();
            Ogre::Quaternion targetOrientation = levelledForward.getRotationTo(targetForward, up) * uprightRotation * currentOrientation;
            targetOrientation.normalise();
            physicsComponent->applyOmegaForceRotateTo(targetOrientation, Ogre::Vector3::UNIT_SCALE, 10.0f);
        }
    }

    //---------------------------PathFollowState3D-------------------

    class UpdateCameraBehaviorProcess : public NOWA::Process
    {
    public:
        explicit UpdateCameraBehaviorProcess()
        {
        }

    protected:
        virtual void onInit(void) override
        {
            AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
            AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);

            this->succeed();
        }

        virtual void onUpdate(float dt) override
        {
            this->succeed();
        }
    };

    PathFollowState3D::PathFollowState3D() :
        playerController(nullptr),
        animationSpeed(1.0f),
        boringTimer(5.0f),
        movingBehavior(nullptr),
        hasGoal(false),
        raySceneQuery(nullptr),
        ogreRecastModule(AppStateManager::getSingletonPtr()->getOgreRecastModule()),
        canClick(true),
        mouseX(0),
        mouseY(0),
        maxHeightDifference(1.0f),
        middleButtonWasDown(false),
        lastPathMouseX(-1),
        lastPathMouseY(-1),
        pendingPath(false),
        pendingPosOnNavMesh(Ogre::Vector3::ZERO),
        raycastThrottleTimer(0.0f),
        raycastThrottleInterval(0.125f),
        lastKnownClickPosition(Ogre::Vector3::ZERO),
        hasLastKnownClickPosition(false)
    {
        /*this->walkSound = OgreALModule::getInstance()->createSound("PlayerWalk1", "Walk.wav");
        this->walkSound->setGain(0.5f);
        this->jumpSound = OgreALModule::getInstance()->createSound("PlayerJump1", "Jump1.wav");
        this->jumpSound->setGain(0.5f);*/
    }

    PathFollowState3D::~PathFollowState3D()
    {
        /*if (this->jumpSound)
        {
            OgreALModule::getInstance()->deleteSound(this->walkSound);
            this->walkSound = nullptr;
        }
        if (this->jumpSound)
        {
            OgreALModule::getInstance()->deleteSound(this->jumpSound);
            this->jumpSound = nullptr;
        }*/
    }

    void PathFollowState3D::enter(GameObject* player)
    {
        this->playerController = NOWA::makeStrongPtr(player->getComponent<PlayerControllerClickToPointComponent>()).get();

        // init() in connect() already set ANIM_IDLE_1 at full weight via render command.
        // Do NOT call blend() here — blending idle->idle produces a 0.5s fake crossfade
        // from weight=1 down through bind pose and back up, causing the visible jitter.
        // blend() is only for transitions between DIFFERENT animation clips.

        this->boringTimer = 6.0f;
        this->movingBehavior = this->playerController->getMovingBehavior();
        this->raySceneQuery = this->playerController->getOwner()->getSceneManager()->createRayQuery(Ogre::Ray(), this->playerController->getCategoriesId());
        this->raySceneQuery->setSortByDistance(true);
        this->maxHeightDifference = AppStateManager::getSingletonPtr()->getOgreRecastModule()->getOgreRecast()->getAgentHeight();
        this->movingBehavior->addBehavior(NOWA::KI::MovingBehavior::FOLLOW_PATH);

        if (nullptr != this->playerController->getCameraBehaviorComponent())
        {
            AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
            AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);
        }

        if (false == this->playerController->getAutoClick())
        {
            this->canClick = false;
        }
    }

    void PathFollowState3D::update(GameObject* player, Ogre::Real dt)
    {
        const OIS::MouseState& ms = NOWA::InputDeviceCore::getSingletonPtr()->getMouse()->getMouseState();

        if (nullptr == this->playerController->getPhysicsComponent())
        {
            return;
        }

        if (nullptr != this->playerController->getInputDeviceComponent() && true == this->playerController->getInputDeviceComponent()->isDeviceLocked())
        {
            return;
        }

        Ogre::Real tempSpeed = this->playerController->getPhysicsComponent()->getSpeed();
        Ogre::Real tempAnimationSpeed = this->playerController->getAnimationSpeed();

        // ── Poll: apply new waypoints as soon as the async path task finishes ─────
        //
        // This section runs every frame without blocking the logic thread.
        //
        // Design rationale — why polling instead of waitForPath():
        //   waitForPath() blocks the logic thread until Recast finishes. At 144fps
        //   that is invisible for a single click, but with autoClick + mouse movement
        //   it fires multiple times per second and causes visible frame stutter.
        //   Polling with isPathReady() (wait_for(0ms)) never blocks — it returns
        //   immediately with true/false and only collects the future result when ready.
        //
        // Design rationale — why the path is NOT cleared in the click handler:
        //   The old approach cleared movingBehavior->getPath() the moment a new click
        //   was detected, before the async path task had finished. The agent then had
        //   zero waypoints for 1-3 frames → stopped → stuttered → resumed. This was
        //   the root cause of the jerky autoClick movement.
        //   Now the agent keeps following the current path while the new one is being
        //   calculated. The path is cleared and replaced atomically here, only when
        //   the new path data is fully ready. The direction change is seamless.
        if (true == this->pendingPath && true == this->ogreRecastModule->isPathReady(this->playerController->getPathSlot()))
        {
            this->pendingPath = false;

            std::vector<Ogre::Vector3> path = this->ogreRecastModule->getOgreRecast()->getPath(this->playerController->getPathSlot());

            if (false == path.empty())
            {
                // Fire the Lua callback now that the target position is confirmed reachable.
                LuaScript* luaScript = this->playerController->getOwner()->getLuaScript();
                if (nullptr != luaScript)
                {
                    Ogre::Vector3 pos = this->pendingPosOnNavMesh;
                    NOWA::AppStateManager::LogicCommand logicCommand = [this, luaScript, pos]()
                    {
                        // Re-checked: the command runs one or more frames later and the script may
                        // have been torn down in between. 'pos' was already copied for the same
                        // reason - the script pointer deserves the same care.
                        LuaScript* currentLuaScript = this->playerController->getOwner()->getLuaScript();
                        if (nullptr == currentLuaScript)
                        {
                            return;
                        }

                        currentLuaScript->callTableFunction("onNavMeshClicked", pos);
                    };
                    NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
                }

                this->hasGoal = true;

                // Clear the old path and install the new one NOW - path data is fully
                // written by the async task and isPathReady() has confirmed this.
                // No data race: the shared_lock in FindPathWithQuery was released before
                // the future became ready, and we hold no lock here on the logic thread.
                this->movingBehavior->getPath()->clear();

                // Add each time behavior, because if goal is reached, or no path, the behavior will be removed
                this->movingBehavior->removeBehavior(NOWA::KI::MovingBehavior::FOLLOW_PATH);
                this->movingBehavior->addBehavior(NOWA::KI::MovingBehavior::FOLLOW_PATH);

                AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(0.1f);
                AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(0.1f);

                if (true == this->playerController->getDrawPath())
                {
                    auto recastPtr = this->ogreRecastModule->getOgreRecast();
                    int slot = this->playerController->getPathSlot();
                    // Non-blocking enqueue: no logic thread stall, no staging buffer pressure.
                    // Path data is stable here so there is no race with CreateRecastPathLine
                    // reading m_PathStore on the render thread.
                    NOWA::GraphicsModule::RenderCommand renderCommand = [recastPtr, slot]()
                    {
                        recastPtr->CreateRecastPathLine(slot, true);
                    };
                    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PathFollowState3D::DrawPathLine");
                }

                // The waypoints are added HERE, on the logic thread, not inside a render command.
                // MovingBehavior reads this path from the logic thread and getPath()->clear() a few
                // lines above already runs here - filling the very same structure from the render
                // thread meant two threads writing one logic-owned container. The enqueueAndWait()
                // that used to guard that also stalled the logic thread on every path computation.
                Ogre::Vector3 lastWaypoint = Ogre::Vector3::ZERO;
                bool hasWaypoint = false;

                for (size_t i = 0; i < path.size(); i++)
                {
                    // First wp is useless at it is at the same position as the player
                    if (i > 0)
                    {
                        this->movingBehavior->getPath()->addWayPoint(path[i]);
                        lastWaypoint = path[i];
                        hasWaypoint = true;
                    }
                }

                // Only the scene node work belongs on the render thread. Non blocking, because
                // nothing below depends on the node existing.
                if (true == this->playerController->getDrawPath() && true == hasWaypoint)
                {
                    auto playerController = this->playerController;

                    NOWA::GraphicsModule::RenderCommand renderCommand = [playerController, lastWaypoint]()
                    {
                        if (nullptr == playerController->debugWaypointNode)
                        {
                            playerController->debugWaypointNode = playerController->getOwner()->getSceneManager()->getRootSceneNode()->createChildSceneNode();
                            Ogre::Item* item = playerController->getOwner()->getSceneManager()->createItem("Node.mesh");
                            playerController->debugWaypointNode->attachObject(item);
                        }

                        // Note: this is ONE node showing the LAST waypoint, which is what the
                        // previous code effectively did too - it looped over every waypoint but
                        // re-positioned the same single node each time, so only the last one was
                        // ever visible. Kept as is; see the note below on marking the whole path.
                        playerController->debugWaypointNode->setPosition(lastWaypoint);
                    };
                    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PathFollowState3D::DebugWaypointNode");
                }

                this->playerController->setMoveWeight(1.0f);
                this->playerController->setJumpWeight(1.0f);
            }
        }

        // ── Click / hold detection ────────────────────────────────────────────────
        //
        // Edge trigger: only act on the TRANSITION from not-pressed to pressed.
        //
        // Why not a level trigger (ms.buttonDown every frame)?
        //   A level trigger fires every frame while the button is held — up to 144
        //   times per second. Each fire launches a raycast and a path request. Even
        //   with the async path design this causes unnecessary CPU/GPU load and can
        //   overwhelm the raycast cache warm-up (enqueueAndWait per unique mesh hit).
        //
        // buttonJustPressed is true for exactly ONE frame per physical click.
        // The animation state machine at the bottom always runs regardless.
        const bool buttonDown = ms.buttonDown(OIS::MB_Middle);
        const bool buttonJustPressed = buttonDown && false == this->middleButtonWasDown;
        this->middleButtonWasDown = buttonDown;

        // autoClick = false: fire only on the rising edge (one path per click).
        // autoClick = true:  Continous RTS Style — also fire while held if the mouse moved,
        //                    but throttled to RAYCAST_THROTTLE_INTERVAL seconds between
        //                    fires so getMeshInformation2 cache misses (enqueueAndWait,
        //                    ~7ms render-frame stall) happen at most 8x per second
        //                    instead of 144x. After the cache is warm all raycasts are
        //                    pure CPU and the throttle has negligible effect on feel.
        const bool mouseMoved = (ms.X.abs != this->lastPathMouseX || ms.Y.abs != this->lastPathMouseY);
        const bool autoClickFire = buttonDown && true == this->playerController->getAutoClick() && true == mouseMoved && this->raycastThrottleTimer <= 0.0f;
        const bool shouldProcess = buttonJustPressed || autoClickFire;

        // Count down the throttle timer every frame.
        if (this->raycastThrottleTimer > 0.0f)
        {
            this->raycastThrottleTimer -= dt;
        }

        if (true == this->playerController->getGameObject()->isSelected() && true == shouldProcess)
        {
            // Record mouse position so the next frame can detect movement.
            this->lastPathMouseX = ms.X.abs;
            this->lastPathMouseY = ms.Y.abs;

            // Reset throttle so the next autoClick fire is delayed.
            if (true == autoClickFire)
            {
                this->raycastThrottleTimer = 1.0f / 8.0f;
            }

            // Add delay to camera behavior if target location has been clicked, so that the scene will not be rotated to early
            if (nullptr != this->playerController->getCameraBehaviorComponent())
            {
                NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(1.0f));
                delayProcess->attachChild(NOWA::ProcessPtr(new UpdateCameraBehaviorProcess()));
                NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
            }

            std::vector<Ogre::MovableObject*> excludeObjects;
            excludeObjects.emplace_back(this->playerController->getOwner()->getMovableObject());

            Ogre::Vector3 clickedPosition = Ogre::Vector3::ZERO;

            /*bool success = MathHelper::getInstance()->getRaycastFromPoint(mouseX, mouseY, AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera(),
                Core::getSingletonPtr()->getOgreRenderWindow(), raySceneQuery, clickedPosition,
                movableObjectLocal, closestDistance, normal, &excludeObjects, false);*/

            // Raycast against the full scene (terrain, items, buildings, everything).
            // On the first hit of a new mesh getMeshInformation2 will enqueueAndWait
            // once to fill the CPU cache. All subsequent hits on the same mesh are
            // pure CPU (shared_ptr cache lookup, no GPU access, no fence). The throttle
            // above limits how often this first-hit stall can occur in autoClick mode.

            Ogre::Camera* affectedCamera = AppStateManager::getSingletonPtr()->getCameraManager()->getCameraForScreenPosition(ms.X.abs, ms.Y.abs, Core::getSingletonPtr()->getOgreRenderWindow());
            bool success = MathHelper::getInstance()->getRaycastForFrame(ms.X.abs, ms.Y.abs, affectedCamera, Core::getSingletonPtr()->getOgreRenderWindow(), this->raySceneQuery, excludeObjects, clickedPosition);

            if (true == success)
            {
                Ogre::String name = this->playerController->getOwner()->getName();

                this->ogreRecastModule->getOgreRecast()->getPath(this->playerController->getPathSlot()).clear();
                Ogre::Vector3 posOnNavMesh = Ogre::Vector3::ZERO;

                // http://www.stevefsp.org/projects/rcndoc/prod/classdtNavMeshQuery.html
                // https://forums.ogre3d.org/viewtopic.php?t=62079
                // Attention: This line will always find a path, even the user clicked on a non navigable place, so the nearest position to that place is used, which may not be what the user wants for his game
                if (this->ogreRecastModule->getOgreRecast()->findNearestPointOnNavmesh(clickedPosition + Ogre::Vector3(0.0f, 0.3f, 0.0f), posOnNavMesh))
                {
                    // Check if the result is within an acceptable height range
                    if (std::abs(posOnNavMesh.y - clickedPosition.y) > this->maxHeightDifference)
                    {
                        posOnNavMesh.y = clickedPosition.y; // Ignore the result if it's too far from the click
                    }
                    // y immer 0.5 statt höher argghhh
                    // Ogre::LogManager::getSingletonPtr()->logMessage("findNearestPointOnNavmesh: " + Ogre::StringConverter::toString(posOnNavMesh));

                    /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PathFollowState3D] " + this->playerController->getOwner()->getName() +
                                                                                            " attempting findPath with pathSlot=" + Ogre::StringConverter::toString(this->playerController->getPathSlot()) +
                                                                                            " isSelected=" + Ogre::StringConverter::toString(this->playerController->getGameObject()->isSelected()) +
                                                                                            " MB_Middle=" + Ogre::StringConverter::toString(ms.buttonDown(OIS::MB_Middle)));*/

                    // Attention: What is with targetSlot? Its here 0
                    //
                    // Launch the async path task — returns immediately without blocking.
                    // The task runs FindPathWithQuery on its own dtNavMeshQuery instance
                    // (one per pathSlot) so there is no shared state with other slots or
                    // the render thread.
                    //
                    // CRITICAL: we do NOT clear movingBehavior->getPath() here.
                    // The agent keeps following the current path while the new one is
                    // being calculated. Clearing it here would leave the agent with zero
                    // waypoints for 1-3 frames, causing the stutter / stop / resume
                    // pattern that was the root complaint. The path is cleared and
                    // replaced in the poll section above, only after isPathReady().
                    bool launched = this->ogreRecastModule->findPath(this->playerController->getPosition(), posOnNavMesh + Ogre::Vector3(0.0f, 0.3f, 0.0f), this->playerController->getPathSlot(), 0, false);

                    /*Ogre::LogManager::getSingletonPtr()->logMessage("#############findPath size: "
                    + Ogre::StringConverter::toString(this->ogreRecastModule->getOgreRecast()->getPath(0).size())
                    + " y offset: " + Ogre::StringConverter::toString(this->ogreRecastModule->getOgreRecast()->getNavmeshOffsetFromGround()));*/

                    if (true == launched)
                    {
                        // Mark that a path result is incoming. The poll section will pick
                        // it up in the next frame where isPathReady() returns true.
                        this->pendingPath = true;
                        this->pendingPosOnNavMesh = posOnNavMesh;
                    }
                    else if (false == this->playerController->getAutoClick())
                    {
                        // findPath returned false (pending obstacles, build in progress, etc.)
                        // For a single click (autoClick=false) it is correct to clear the path
                        // here — the user explicitly clicked somewhere unreachable right now.
                        // For autoClick the agent just keeps moving on the previous path until
                        // obstacles are resolved and the next throttle interval fires.
                        if (nullptr != this->movingBehavior->getPath())
                        {
                            this->movingBehavior->getPath()->clear();
                        }
                    }
                }
                else
                {
                    // findNearestPointOnNavmesh failed — click was completely off-navmesh.
                    if (nullptr != this->movingBehavior->getPath())
                    {
                        this->movingBehavior->getPath()->clear();
                    }
                }
            }
        }

        // -----------------------------------------------------------------------
        // Per-frame animation state machine.
        //
        // Evaluated unconditionally every frame — NOT only on click.
        // This guarantees transitions are never missed due to the one-frame async
        // window between ENQUEUE_RENDER_COMMAND_MULTI_WAIT (waypoint population)
        // and the blender's internalBlend command firing on the render thread.
        //
        // Rule: waypoints remaining -> walk. No waypoints -> idle / boring idles.
        // -----------------------------------------------------------------------
        const bool hasWaypoints = this->movingBehavior->getPath()->getRemainingWaypoints() > 0;

        if (true == hasWaypoints)
        {
            // Moving — drive walk animation if not already active.
            if (false == this->playerController->getAnimationBlender()->isAnimationActive(NOWA::AnimationBlenderV2::ANIM_WALK_NORTH))
            {
                tempAnimationSpeed = this->playerController->getAnimationSpeed();
                this->playerController->getAnimationBlender()->blend(NOWA::AnimationBlenderV2::ANIM_WALK_NORTH, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.2f, true);
            }
        }
        else
        {
            // TODO: Just a test
            // this->ogreRecastModule->debugLogPath(this->playerController->getPathSlot(), this->movingBehavior->getAgentId());
            // No waypoints — handle goal arrival and boring idle logic.
            if (true == this->hasGoal)
            {
                // Goal just reached — snap boringTimer close to threshold so a
                // random idle fires quickly instead of waiting a full 5 seconds.
                this->boringTimer = 4.9f;
                this->hasGoal = false;

                // Immediately blend back to idle_1 when path is exhausted.
                if (false == this->playerController->getAnimationBlender()->isAnimationActive(NOWA::AnimationBlenderV2::ANIM_IDLE_1))
                {
                    this->playerController->getAnimationBlender()->blend(NOWA::AnimationBlenderV2::ANIM_IDLE_1, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.3f, true);
                }
            }

            this->boringTimer += dt;

            // After 5 seconds of standing still, play a random idle variation.
            if (this->boringTimer >= 5.0f)
            {
                int id = MathHelper::getInstance()->getRandomNumber<int>(0, 3);
                NOWA::AnimationBlenderV2::AnimID animID;
                if (0 == id)
                {
                    animID = NOWA::AnimationBlenderV2::ANIM_IDLE_1;
                }
                else if (1 == id)
                {
                    animID = NOWA::AnimationBlenderV2::ANIM_IDLE_2;
                }
                else
                {
                    animID = NOWA::AnimationBlenderV2::ANIM_IDLE_3;
                }

                if (true == this->playerController->getAnimationBlender()->hasAnimation(animID))
                {
                    if (false == this->playerController->getAnimationBlender()->isAnimationActive(animID) || true == this->playerController->getAnimationBlender()->isComplete())
                    {
                        this->playerController->getAnimationBlender()->blend(animID, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.5f, true);
                        this->boringTimer = 0.0f;
                    }
                }
            }
        }

        // Advance animation — single call at the end, always.
        this->playerController->getAnimationBlender()->addTime(dt * tempAnimationSpeed, this->playerController->getClassName());
    }

    void PathFollowState3D::exit(GameObject* player)
    {
        this->playerController->getAnimationBlender()->init(NOWA::AnimationBlenderV2::ANIM_IDLE_1);
        this->playerController->getAnimationBlender()->blend(NOWA::AnimationBlenderV2::ANIM_IDLE_1, NOWA::AnimationBlenderV2::BlendWhileAnimating, 0.5f, true);
        this->boringTimer = 6.0f;
        this->movingBehavior->removeBehavior(NOWA::KI::MovingBehavior::FOLLOW_PATH);
    }

}; // namespace end