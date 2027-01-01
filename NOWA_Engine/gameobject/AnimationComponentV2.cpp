#include "NOWAPrecompiled.h"
#include "AnimationComponentV2.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PlayerControllerComponents.h"
#include "main/AppStateManager.h"
#include "main/EventManager.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

#include "Animation/OgreSkeletonAnimation.h"
#include "Animation/OgreSkeletonInstance.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    AnimationComponentV2::AnimationBlenderObserver::AnimationBlenderObserver(luabind::object closureFunction, bool oneTime) : AnimationBlenderV2::IAnimationBlenderObserver(), closureFunction(closureFunction), oneTime(oneTime)
    {
    }

    AnimationComponentV2::AnimationBlenderObserver::~AnimationBlenderObserver()
    {
    }

    void AnimationComponentV2::AnimationBlenderObserver::onAnimationFinished(void)
    {
        if (this->closureFunction.is_valid())
        {
            // Copy the closure into the command instead of capturing 'this'. The command runs
            // later on the logic thread, and the observer may already be gone by then - a raw
            // 'this' capture then dereferences freed memory.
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

                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[AnimationComponentV2::AnimationBlenderObserver] Caught error in 'reactOnAnimationFinished' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                }
            };
            NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
        }
    }

    bool AnimationComponentV2::AnimationBlenderObserver::shouldReactOneTime(void) const
    {
        return this->oneTime;
    }

    void AnimationComponentV2::AnimationBlenderObserver::setNewFunctionName(luabind::object closureFunction, bool oneTime)
    {
        this->closureFunction = closureFunction;
        this->oneTime = oneTime;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////

    AnimationComponentV2::AnimationComponentV2() :
        GameObjectComponent(),
        skeleton(nullptr),
        animationBlender(nullptr),
        externallyDriven(false),
        activated(new Variant(AnimationComponentV2::AttrActivated(), true, this->attributes)),
        animationName(new Variant(AnimationComponentV2::AttrName(), std::vector<Ogre::String>(), this->attributes)),
        animationSpeed(new Variant(AnimationComponentV2::AttrSpeed(), 1.0f, this->attributes)),
        animationRepeat(new Variant(AnimationComponentV2::AttrRepeat(), true, this->attributes)),
        posePosition(new Variant(AnimationComponentV2::AttrPosePosition(), 0.0f, this->attributes)),
        freezePose(new Variant(AnimationComponentV2::AttrFreezePose(), false, this->attributes))
    {
        this->animationName->addUserData(GameObject::AttrActionAutoComplete());

        this->posePosition->setConstraints(0.0f, 1.0f);
        this->posePosition->setDescription("The position inside the animation, 0 is the start and 1 the end. With 'Freeze Pose' the animation is shown at this position at once "
                                           "(in the editor too) and stands still there during the simulation.");
        this->freezePose->setDescription("If set, the animation is not played, but stands still at 'Pose Position', also during the simulation. E.g. for a screenshot or a key art scene.");
    }

    AnimationComponentV2::~AnimationComponentV2(void)
    {
    }

    bool AnimationComponentV2::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimationActivated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        // collision type is mandantory
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimationName")
        {
            this->animationName->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimationSpeed")
        {
            this->animationSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AnimationRepeat")
        {
            this->animationRepeat->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PosePosition")
        {
            this->posePosition->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FreezePose")
        {
            this->freezePose->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr AnimationComponentV2::clone(GameObjectPtr clonedGameObjectPtr)
    {
        AnimationComponentV2Ptr clonedCompPtr(boost::make_shared<AnimationComponentV2>());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->createAnimationBlender();
        clonedCompPtr->setAnimationName(this->animationName->getListSelectedValue());
        clonedCompPtr->setSpeed(this->animationSpeed->getReal());
        clonedCompPtr->setRepeat(this->animationRepeat->getBool());
        clonedCompPtr->setPosePosition(this->posePosition->getReal());
        clonedCompPtr->setFreezePose(this->freezePose->getBool());

        // Activation after everything is set, because the game object is required
        clonedCompPtr->setActivated(this->activated->getBool());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool AnimationComponentV2::postInit(void)
    {
        // Do not set things a second time after cloning
        if (nullptr != this->animationBlender && nullptr != this->animationBlender->getSource())
        {
            return true;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[AnimationComponentV2] Init animation component v2 for game object: " + this->gameObjectPtr->getName());

        // Component must be dynamic, because it will be moved
        this->gameObjectPtr->setDynamic(true);
        this->gameObjectPtr->getAttribute(GameObject::AttrDynamic())->setVisible(false);

        this->createAnimationBlender();

        if (true == this->freezePose->getBool())
        {
            this->applyPose();
        }
        return true;
    }

    void AnimationComponentV2::createAnimationBlender(void)
    {
        Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr == item)
        {
            return;
        }

        // Phase 1 (main thread): read-only — collect animation names for the UI variant.
        // Reading the names vector is safe since the SkeletonDef is immutable after load.
        this->skeleton = item->getSkeletonInstance();
        if (nullptr == this->skeleton)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[AnimationComponentV2]: Error cannot use animations because the given mesh has no skeleton.");
            return;
        }

        std::vector<Ogre::String> animationNames;
        for (const auto& anim : this->skeleton->getAnimations())
        {
            animationNames.emplace_back(anim.getName().getFriendlyText());
        }
        this->animationName->setValue(animationNames);

        // Phase 2 (render thread): everything that touches mEnabled / mWeight / mCurrentFrame.
        Ogre::String selectedAnim = this->animationName->getListSelectedValue();
        bool repeat = this->animationRepeat->getBool();

        NOWA::GraphicsModule::RenderCommand cmd = [this, item, selectedAnim, repeat]()
        {
            this->animationBlender = new AnimationBlenderV2(item);
            this->animationBlender->init(selectedAnim, repeat);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "AnimationComponentV2::createAnimationBlender");
    }

    bool AnimationComponentV2::connect(void)
    {
        GameObjectComponent::connect();
        if (true == this->activated->getBool())
        {
            this->activateAnimation();
        }
        return true;
    }

    bool AnimationComponentV2::disconnect(void)
    {
        GameObjectComponent::disconnect();
        this->resetAnimation();

        // The frozen pose stays visible in the editor after the simulation, so the scene looks the same before and after play
        if (true == this->freezePose->getBool())
        {
            this->applyPose();
        }
        return true;
    }

    bool AnimationComponentV2::onCloned(void)
    {

        return true;
    }

    void AnimationComponentV2::onRemoveComponent(void)
    {
        if (nullptr != this->animationBlender)
        {
            this->animationBlender->deleteAllObservers();
            delete this->animationBlender;
            this->animationBlender = nullptr;
        }
    }

    void AnimationComponentV2::onOtherComponentRemoved(unsigned int index)
    {
    }

    void AnimationComponentV2::onOtherComponentAdded(unsigned int index)
    {
    }

    void AnimationComponentV2::update(Ogre::Real dt, bool notSimulating)
    {
        // Bug: this only checked the persisted 'activated' Variant, not this->bConnected (the
        // actual connect()/disconnect() lifecycle flag) - setActivated() already checks both
        // correctly a few lines below ("if (true == this->bConnected && true == activated)").
        // disconnect() calls resetAnimation() but never touches 'activated' itself, so if
        // update() keeps getting called after disconnect(), it would keep driving
        // beginFrame()/addTime() as if still playing. AnimationBlenderV2::addTime() has its
        // own internal guard that catches most of the visible fallout here (source disabled +
        // timeleft <= 0 short-circuits), but relying on that instead of being correct here is
        // fragile - matches setActivated()'s check for consistency.
        if (true == this->activated->getBool() && true == this->bConnected && false == notSimulating)
        {
            if (nullptr != this->animationBlender && nullptr != this->animationBlender->getSource())
            {
                // Single authoritative beginFrame() call for this blender, once per
                // logic tick. This must be the ONLY beginFrame() call site in the
                // whole engine now - PlayerController state machines, MovingBehavior,
                // etc. must call addTime() only and rely on this reset. Calling
                // beginFrame() from more than one place per tick was the root cause
                // of the closure-queue flood (the claim got wiped and re-taken twice
                // per tick, enqueueing the closure twice).
                this->animationBlender->beginFrame();

                // Only self-drive with the default constant speed if nothing else
                // has taken over responsibility for this blender this tick.
                // A frozen pose stands still at the pose position, see applyPose
                if (false == this->externallyDriven && false == this->freezePose->getBool())
                {
                    // BUG FIX: the old formula was:
                    //   addTime(dt * speed / getDuration())
                    //
                    // This is wrong because addTime() expects real seconds. Dividing by
                    // getDuration() made the animation take getDuration()^2 / speed seconds
                    // to complete instead of getDuration() / speed seconds. At speed=1 a
                    // 1.2s animation took 1.44s. The error is invisible at speed=1.0 but
                    // compounds visually at slow speeds (speed=0.1 -> 14.4s instead of 12s).
                    //
                    // Correct formula: addTime(dt * speed)
                    //   speed=1.0  -> animation plays at natural speed (getDuration() seconds)
                    //   speed=0.1  -> animation plays 10x slower (getDuration() * 10 seconds)
                    //   speed=2.0  -> animation plays 2x faster (getDuration() / 2 seconds)
                    this->animationBlender->addTime(dt * this->animationSpeed->getReal(), this->getClassName());
                }
            }
        }
    }

    void AnimationComponentV2::resetAnimation(void)
    {
        if (nullptr == this->animationBlender)
        {
            return;
        }

        // Step 2: clear ALL blender state on the render thread synchronously.
        // enqueueAndWait guarantees this is complete before connect() can run
        // on the second play-press, so internalBlend always sees timeleft == 0.
        NOWA::GraphicsModule::RenderCommand command = [this]()
        {
            this->animationBlender->resetBlendState();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(command), "AnimationComponentV2::resetAnimation");
    }

    void AnimationComponentV2::actualizeValue(Variant* attribute)
    {
        this->resetAnimation();

        GameObjectComponent::actualizeValue(attribute);

        if (AnimationComponentV2::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (AnimationComponentV2::AttrName() == attribute->getName())
        {
            this->setAnimationName(attribute->getListSelectedValue());
        }
        else if (AnimationComponentV2::AttrRepeat() == attribute->getName())
        {
            this->setRepeat(attribute->getBool());
        }
        else if (AnimationComponentV2::AttrSpeed() == attribute->getName())
        {
            this->setSpeed(attribute->getReal());
        }
        else if (AnimationComponentV2::AttrPosePosition() == attribute->getName())
        {
            this->setPosePosition(attribute->getReal());
        }
        else if (AnimationComponentV2::AttrFreezePose() == attribute->getName())
        {
            this->setFreezePose(attribute->getBool());
        }

        // Attention: resetAnimation above disabled the animation (T-pose). A frozen pose is shown again after every change. Moving the pose position
        // of a playing animation during the simulation starts it again.
        if (true == this->freezePose->getBool())
        {
            this->applyPose();
        }
        else if (AnimationComponentV2::AttrPosePosition() == attribute->getName() && true == this->bConnected && true == this->activated->getBool())
        {
            this->activateAnimation();
        }
    }

    void AnimationComponentV2::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimationActivated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimationName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animationName->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimationSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animationSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AnimationRepeat"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->animationRepeat->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "PosePosition"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->posePosition->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FreezePose"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->freezePose->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String AnimationComponentV2::getClassName(void) const
    {
        return "AnimationComponentV2";
    }

    Ogre::String AnimationComponentV2::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void AnimationComponentV2::activateAnimation(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        if (true == this->animationName->getListSelectedValue().empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[AnimationComponentV2] Warning: The given animation name is empty.");
            return;
        }

        if (nullptr == this->skeleton || nullptr == this->animationBlender)
        {
            return;
        }

        if (false == this->skeleton->hasAnimation(this->animationName->getListSelectedValue()))
        {
            Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
            if (nullptr != item)
            {
                for (auto& anim : this->skeleton->getAnimationsNonConst())
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[AnimationComponentV2] Available animation: " + anim.getName().getFriendlyText() + " length: " + Ogre::StringConverter::toString(anim.getDuration()) + "s");
                }
            }
            return;
        }

        // Capture by value — these are read on the render thread, which may run
        // after this function returns and local variables are gone.
        Ogre::String animName = this->animationName->getListSelectedValue();
        bool repeat = this->animationRepeat->getBool();

        // Use init() not blend():
        //   blend() tries to crossfade FROM the current source, which resetAnimation()
        //   has left disabled (T-pose) → produces a 0.2 s T-pose flicker on every
        //   connect().  init() directly enables the animation at full weight with no
        //   blend phase, which is the correct behaviour for a fresh simulation start.
        //
        // internalInit() does skeleton writes (setEnabled, mWeight) so it MUST run
        // on the render thread — hence ENQUEUE_RENDER_COMMAND, not a direct call.
        this->animationBlender->init(animName, repeat);
        this->animationBlender->setAnimationSpeed(this->animationSpeed->getReal());

        if (true == this->freezePose->getBool())
        {
            this->applyPose();
        }
    }

    bool AnimationComponentV2::isComplete(void) const
    {
        if (nullptr == this->animationBlender)
        {
            return true;
        }
        return this->animationBlender->isComplete();
    }

    void AnimationComponentV2::setActivated(bool activated)
    {
        Ogre::String name = this->gameObjectPtr->getName();
        this->activated->setValue(activated);
        // First deactivate
        if (nullptr != this->animationBlender)
        {
            // disable animation
            // this->resetAnimation();
        }

        if (true == this->bConnected && true == activated)
        {
            this->activateAnimation();
        }
    }

    bool AnimationComponentV2::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void AnimationComponentV2::setAnimationName(const Ogre::String& animationName)
    {
        if (nullptr != this->animationBlender)
        {
            // if (this->animationBlender->getSource()->getAnimationName() != animationName)
            {
                this->animationName->setListSelectedValue(animationName);
                this->setActivated(this->activated->getBool());
            }
        }
    }

    const Ogre::String AnimationComponentV2::getAnimationName(void) const
    {
        return this->animationName->getListSelectedValue();
    }

    void AnimationComponentV2::setSpeed(Ogre::Real animationSpeed)
    {
        this->animationSpeed->setValue(animationSpeed);
        if (nullptr != this->animationBlender)
        {
            this->animationBlender->setAnimationSpeed(animationSpeed);
        }
    }

    Ogre::Real AnimationComponentV2::getSpeed(void) const
    {
        return this->animationSpeed->getReal();
    }

    void AnimationComponentV2::setRepeat(bool animationRepeat)
    {
        if (nullptr != this->animationBlender)
        {
            // if (this->animationBlender->getSource()->getLoop() != animationRepeat)
            {
                this->animationRepeat->setValue(animationRepeat);
                this->setActivated(this->activated->getBool());
            }
        }
    }

    bool AnimationComponentV2::getRepeat(void) const
    {
        return this->animationRepeat->getBool();
    }

    void AnimationComponentV2::setPosePosition(Ogre::Real posePosition)
    {
        this->posePosition->setValue(Ogre::Math::Clamp(posePosition, 0.0f, 1.0f));

        if (true == this->freezePose->getBool())
        {
            this->applyPose();
        }
    }

    Ogre::Real AnimationComponentV2::getPosePosition(void) const
    {
        return this->posePosition->getReal();
    }

    void AnimationComponentV2::setFreezePose(bool freezePose)
    {
        this->freezePose->setValue(freezePose);

        if (true == freezePose)
        {
            this->applyPose();
        }
        else if (true == this->bConnected && true == this->activated->getBool())
        {
            // Plays the animation again from the start
            this->activateAnimation();
        }
    }

    bool AnimationComponentV2::getFreezePose(void) const
    {
        return this->freezePose->getBool();
    }

    void AnimationComponentV2::applyPose(void)
    {
        if (nullptr == this->animationBlender || nullptr == this->skeleton)
        {
            return;
        }

        const Ogre::String animName = this->animationName->getListSelectedValue();
        if (true == animName.empty() || false == this->skeleton->hasAnimation(animName))
        {
            return;
        }

        // init() enables the animation at full weight (its render command runs before the one below). Then the time is set to the pose position.
        // Outside the simulation nothing calls addTime, so the skeleton simply shows this frame. During the simulation update() does not add time
        // while the pose is frozen.
        this->animationBlender->init(animName, this->animationRepeat->getBool());

        const Ogre::Real position = this->posePosition->getReal();
        NOWA::GraphicsModule::RenderCommand cmd = [this, position]()
        {
            Ogre::SkeletonAnimation* source = this->animationBlender->getSource();
            if (nullptr != source)
            {
                // Just before the end, because a looping animation at its full length wraps around to the first frame
                const Ogre::Real duration = source->getDuration();
                source->setTime(std::min(position * duration, std::max(0.0f, duration - 0.001f)));
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "AnimationComponentV2::applyPose");
    }

    AnimationBlenderV2* AnimationComponentV2::getAnimationBlender(void) const
    {
        return this->animationBlender;
    }

    Ogre::Bone* AnimationComponentV2::getBone(const Ogre::String& boneName)
    {
        if (nullptr != this->skeleton)
        {
            if (true == this->skeleton->hasBone(boneName))
            {
                return this->skeleton->getBone(boneName);
            }
        }
        return nullptr;
    }

    Ogre::Vector3 AnimationComponentV2::getLocalToWorldPosition(Ogre::Bone* bone)
    {
        return this->animationBlender->getLocalToWorldPosition(bone);
    }

    Ogre::Quaternion AnimationComponentV2::getLocalToWorldOrientation(Ogre::Bone* bone)
    {
        return this->animationBlender->getLocalToWorldOrientation(bone);
    }

    void AnimationComponentV2::setTimePosition(Ogre::Real timePosition)
    {
        if (nullptr == this->animationBlender)
        {
            return;
        }
        NOWA::GraphicsModule::RenderCommand cmd = [this, timePosition]()
        {
            if (nullptr != this->animationBlender && nullptr != this->animationBlender->getSource())
            {
                this->animationBlender->getSource()->setTime(timePosition);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "AnimationComponentV2::setTimePosition");
    }

    Ogre::Real AnimationComponentV2::getTimePosition(void) const
    {
        // Attention: the source can be null (no animation blended yet, ragdoll), it was dereferenced unchecked. The blender reads it once.
        if (nullptr != this->animationBlender)
        {
            return this->animationBlender->getTimePosition();
        }
        return 0.0f;
    }

    Ogre::Real AnimationComponentV2::getLength(void) const
    {
        if (nullptr != this->animationBlender)
        {
            return this->animationBlender->getLength();
        }
        return 0.0f;
    }

    void AnimationComponentV2::setWeight(Ogre::Real weight)
    {
        if (nullptr != this->animationBlender)
        {
            this->animationBlender->setWeight(weight);
        }
    }

    Ogre::Real AnimationComponentV2::getWeight(void) const
    {
        if (nullptr != this->animationBlender)
        {
            return this->animationBlender->getWeight();
        }
        return 0.0f;
    }

    // Lua registration part

    AnimationComponentV2* getAnimationComponentV2(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<AnimationComponentV2>(gameObject->getComponentWithOccurrence<AnimationComponentV2>(occurrenceIndex)).get();
    }

    AnimationComponentV2* getAnimationComponentV2(GameObject* gameObject)
    {
        return makeStrongPtr<AnimationComponentV2>(gameObject->getComponent<AnimationComponentV2>()).get();
    }

    AnimationComponentV2* getAnimationComponentV2FromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<AnimationComponentV2>(gameObject->getComponentFromName<AnimationComponentV2>(name)).get();
    }

    void AnimationComponentV2::createStaticApiForLua(lua_State* lua, class_<GameObject>& gameObjectClass, class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<AnimationComponentV2, GameObjectComponent>("AnimationComponentV2")
                .def("setActivated", &AnimationComponentV2::setActivated)
                .def("isActivated", &AnimationComponentV2::isActivated)
                .def("reactOnAnimationFinished", &AnimationComponentV2::reactOnAnimationFinished)
                .def("getAnimationBlender", &AnimationComponentV2::getAnimationBlender)];

        LuaScriptApi::getInstance()->addClassToCollection("AnimationComponentV2", "class inherits GameObjectComponent", AnimationComponentV2::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("AnimationComponentV2", "void setActivated(bool activated)", "Sets whether this component should be activated or not.");
        LuaScriptApi::getInstance()->addClassToCollection("AnimationComponentV2", "bool isActivated()", "Gets whether this component is activated.");
        LuaScriptApi::getInstance()->addClassToCollection("AnimationComponentV2", "void reactOnAnimationFinished(func closureFunction, bool oneTime)", "Sets whether to react when the given animation has finished.");
        LuaScriptApi::getInstance()->addClassToCollection("AnimationComponentV2", "AnimationBlender getAnimationBlender()", "Gets the animation blender for direction manipulation.");

        gameObjectClass.def("getAnimationComponentV2FromName", &getAnimationComponentV2FromName);
        gameObjectClass.def("getAnimationComponentV2", (AnimationComponentV2 * (*)(GameObject*)) & getAnimationComponentV2);
        // If its desired to create several of this components for one game object
        gameObjectClass.def("getAnimationComponentV2FromIndex", (AnimationComponentV2 * (*)(GameObject*, unsigned int)) & getAnimationComponentV2);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "AnimationComponentV2 getAnimationComponentFromIndex(unsigned int occurrenceIndex)",
            "Gets the component by the given occurence index, since a game object may this component maybe several times.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "AnimationComponentV2 getAnimationComponentV2()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "AnimationComponentV2 getAnimationComponentV2FromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castAnimationComponentV2", &GameObjectController::cast<AnimationComponentV2>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "AnimationComponentV2 castAnimationComponentV2(AnimationComponentV2 other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool AnimationComponentV2::canStaticAddComponent(GameObject* gameObject)
    {
        // Check if the entity has at least one animation and no player controller, else animation component is senseless
        auto playerControllerCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PlayerControllerComponent>());
        Ogre::Item* item = gameObject->getMovableObject<Ogre::Item>();
        if (nullptr != item && nullptr == playerControllerCompPtr)
        {
            Ogre::SkeletonInstance* skeleton = item->getSkeletonInstance();
            if (nullptr != skeleton)
            {
                if (false == skeleton->getAnimations().empty())
                {
                    return true;
                }
            }
        }
        return false;
    }

    void AnimationComponentV2::reactOnAnimationFinished(luabind::object closureFunction, bool oneTime)
    {
        if (nullptr == this->animationBlender)
        {
            return;
        }

        AnimationBlenderObserver* newObserver = new AnimationBlenderObserver(closureFunction, oneTime);
        this->animationBlender->addAnimationBlenderObserver(newObserver);
    }

    void AnimationComponentV2::setExternallyDriven(bool externallyDriven)
    {
        this->externallyDriven = externallyDriven;
    }

}; // namespace end