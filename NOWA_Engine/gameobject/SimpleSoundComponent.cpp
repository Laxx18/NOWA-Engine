#include "NOWAPrecompiled.h"
#include "SimpleSoundComponent.h"

#include "camera/CameraManager.h"
#include "main/AppStateManager.h"
#include "modules/LuaScriptApi.h"
#include "modules/OgreALModule.h"
#include "utilities/XMLConverter.h"
#include <boost/make_shared.hpp>

#include "RenderQueueEnums.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    SimpleSoundComponent::SimpleSoundComponent() :
        GameObjectComponent(),
        sound(nullptr),
        loopCrossfadeSound(nullptr),
        isLoopCrossfading(false),
        loopCrossfadeBaseGain(1.0f),
        loopCrossfadeElapsed(0.0f),
        oldPosition(Ogre::Vector3::ZERO),
        oldOrientation(Ogre::Quaternion::IDENTITY),
        delayedStartTimer(0.0f),
        motionStillTimer(0.0f),
        isMotionFadingOut(false),
        isMotionSilenced(false),
        distanceFactor(1.0f),
        distanceSettleTimer(0.0f),
        activated(new Variant(SimpleSoundComponent::AttrActivated(), false, this->attributes)),
        soundName(new Variant(SimpleSoundComponent::AttrSoundName(), "Health.wav", this->attributes)),
        volume(new Variant(SimpleSoundComponent::AttrVolume(), 100.0f, this->attributes)),
        speed(new Variant(SimpleSoundComponent::AttrSpeed(), 1.0f, this->attributes)),
        loop(new Variant(SimpleSoundComponent::AttrLoop(), false, this->attributes)),
        fadeInFadeOut(new Variant(SimpleSoundComponent::AttrFadeInFadeOut(), Ogre::Vector2(0.0f, 0.0f), this->attributes)),
        stream(new Variant(SimpleSoundComponent::AttrStream(), false, this->attributes)),
        relativeToListener(new Variant(SimpleSoundComponent::AttrRelativeToListener(), false, this->attributes)),
        playWhenInMotion(new Variant(SimpleSoundComponent::AttrPlayWhenInMotion(), false, this->attributes)),
        onSpectrumAnalysisFunctionName(new Variant(SimpleSoundComponent::AttrSpectrumAnalysisFunctionName(), Ogre::String(""), this->attributes)),
        useLoopRegion(new Variant(SimpleSoundComponent::AttrUseLoopRegion(), false, this->attributes)),
        loopRegion(new Variant(SimpleSoundComponent::AttrLoopRegion(), Ogre::Vector2(250.0f, 500.0f), this->attributes)),
        distanceVolume(new Variant(SimpleSoundComponent::AttrDistanceVolume(), true, this->attributes)),
        distanceTargetId(new Variant(SimpleSoundComponent::AttrDistanceTargetId(), static_cast<unsigned long>(0), this->attributes, true)),
        distanceRange(new Variant(SimpleSoundComponent::AttrDistanceRange(), Ogre::Vector2(5.0f, 30.0f), this->attributes))
    {
        // Really important line of code, ogreal must be not null, when using it
        this->soundManager = OgreALModule::getInstance()->getSoundManager();
        this->oldSoundName = soundName->getString();
        this->soundName->addUserData(GameObject::AttrActionFileOpenDialog(), "Audio");
        this->stream->setDescription("Should be used for bigger sound files, so that they will be streamed instead of loaded completely into buffer (performance issue).");

        this->volume->setDescription("Range [0, 100]");
        this->volume->setConstraints(0.0f, 100.0f);

        this->speed->setDescription("Playback speed. 1.0 is normal speed, below 1.0 slows the sound down (and lowers its pitch), above 1.0 speeds it up (and raises its pitch). "
                                    "Internally this maps to OpenAL's pitch parameter, which changes speed and pitch together, so there is no way to change one without the other.");
        this->speed->setConstraints(0.1f, 4.0f);

        this->onSpectrumAnalysisFunctionName->setDescription("Sets the lua function name to react on spectrum as long as the audio is played. Note: Streaming must be activated.");

        this->useLoopRegion->setDescription("If set to true, the sound plays its start once, then loops only the 'Loop Region' as long as the component is activated. "
                                            "The loop is seamless: shortly before the end of the region a second voice starts at the region start and both are crossfaded (about 50 ms). "
                                            "After setActivated(false) the sound does not stop at once, but plays the rest after the region to its end. "
                                            "E.g. a short whoosh, which goes on as long as something flies. Note: Not for streamed sounds.");
        this->loopRegion->setDescription("Start and end of the looped part of the sound in milliseconds, e.g. 250 500. The region should be at least about 150 ms long, "
                                         "the crossfade takes at most 40% of it. Takes effect with the next start of the sound.");

        this->distanceVolume->setDescription("The volume depends on the distance: the closer the active camera (or the 'Distance Target Id'), the louder. "
                                             "The distance is measured to the bounding box of this game object, so a big sound source like a waterfall plays with full volume "
                                             "everywhere along it. Works also for stereo sounds. Never used for streamed sounds (music).");
        this->distanceTargetId->setDescription("Optional id of the game object (e.g. the player), whose distance controls the volume instead of the active camera. "
                                               "0 = the active camera is used, then only its distance in x and y counts (2.5D side view).");
        this->distanceRange->setDescription("Distance in meters: full volume up to x, silent from y on, e.g. 5 30. In between the volume falls off smoothly. "
                                            "Only used, if 'Distance Volume' is set.");
    }

    SimpleSoundComponent::~SimpleSoundComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[SimpleSoundComponent] Destructor simple sound component for game object: " + this->gameObjectPtr->getName());
        this->destroySound();
    }

    bool SimpleSoundComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SoundName")
        {
            this->soundName->setValue(XMLConverter::getAttrib(propertyElement, "data", ""));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Volume")
        {
            this->volume->setValue(XMLConverter::getAttribReal(propertyElement, "data", 100.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Speed")
        {
            this->speed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Loop")
        {
            this->loop->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FadeInFadeOut")
        {
            this->fadeInFadeOut->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Stream")
        {
            this->stream->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RelativeToListener")
        {
            this->relativeToListener->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PlayWhenInMotion")
        {
            this->playWhenInMotion->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OnSpectrumAnalysisFunctionName")
        {
            this->onSpectrumAnalysisFunctionName->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            this->onSpectrumAnalysisFunctionName->addUserData(GameObject::AttrActionGenerateLuaFunction(), this->onSpectrumAnalysisFunctionName->getString() + "()");
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UseLoopRegion")
        {
            this->useLoopRegion->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LoopRegion")
        {
            this->loopRegion->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DistanceVolume")
        {
            this->distanceVolume->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DistanceTargetId")
        {
            this->distanceTargetId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data", 0));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DistanceRange")
        {
            this->distanceRange->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    GameObjectCompPtr SimpleSoundComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        SimpleSoundCompPtr clonedCompPtr(boost::make_shared<SimpleSoundComponent>());

        clonedCompPtr->setSoundName(this->soundName->getString());
        clonedCompPtr->setVolume(this->volume->getReal());
        clonedCompPtr->setSpeed(this->speed->getReal());
        clonedCompPtr->setLoop(this->loop->getBool());
        clonedCompPtr->setFadeInOutTime(this->fadeInFadeOut->getVector2());
        clonedCompPtr->setStream(this->stream->getBool());
        clonedCompPtr->setRelativeToListener(this->relativeToListener->getBool());
        clonedCompPtr->setUseLoopRegion(this->useLoopRegion->getBool());
        clonedCompPtr->setLoopRegion(this->loopRegion->getVector2());
        clonedCompPtr->setDistanceVolume(this->distanceVolume->getBool());
        clonedCompPtr->setDistanceTargetId(this->distanceTargetId->getULong());
        clonedCompPtr->setDistanceRange(this->distanceRange->getVector2());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setPlayWhenInMotion(this->playWhenInMotion->getBool());
        clonedCompPtr->setOnSpectrumAnalysisFunctionName(this->onSpectrumAnalysisFunctionName->getString());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool SimpleSoundComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[SimpleSoundComponent] Init simple sound component for game object: " + this->gameObjectPtr->getName());

        this->createSound();

        return true;
    }

    bool SimpleSoundComponent::createSound(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return true;
        }

        if (this->oldSoundName != this->soundName->getString())
        {
            this->destroySound();
            this->oldSoundName = this->soundName->getString();
        }

        bool loop = this->loop->getBool();

        if (true == this->playWhenInMotion->getBool())
        {
            loop = true;
        }

        if (nullptr == this->sound)
        {
            Ogre::String soundName = this->gameObjectPtr->getName() + "_" + this->soundName->getString() + "_" + Ogre::StringConverter::toString(this->index);
            this->sound = OgreALModule::getInstance()->createSound(this->gameObjectPtr->getSceneManager(), soundName, this->soundName->getString(), loop, this->stream->getBool());
            if (nullptr == this->sound)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SimpleSoundComponent] Error: Could not create sound: " + this->soundName->getString());
                return false;
            }
            // Attaching to the scene node on the render thread, which renders the scene graph, see destroySound.
            // Attention: not waiting, the sound and the node are captured by value. FIFO with OgreALModule::deleteSound, so a destroy always comes after.
            OgreAL::Sound* soundToAttach = this->sound;
            Ogre::SceneNode* sceneNode = this->gameObjectPtr->getSceneNode();
            const bool isStatic = !this->gameObjectPtr->isDynamic();
            NOWA::GraphicsModule::RenderCommand renderCommand = [soundToAttach, sceneNode, isStatic]()
            {
                soundToAttach->setStatic(isStatic);
                soundToAttach->setQueryFlags(0);
                if (false == soundToAttach->isAttached())
                {
                    sceneNode->attachObject(soundToAttach);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "SimpleSoundComponent::createSound");
        }

        this->applyLoopRegion();

        this->setOnSpectrumAnalysisFunctionName(this->onSpectrumAnalysisFunctionName->getString());

        return true;
    }

    void SimpleSoundComponent::destroySound(void)
    {
        this->isLoopCrossfading = false;

        if (nullptr == this->loopCrossfadeSound && nullptr == this->sound)
        {
            return;
        }

        // Detaching from the scene node and destroying the sound runs on the render thread, which renders the scene graph and updates the
        // OgreAL sounds (SoundManager::frameStarted). Doing it from the logic thread crashed sporadically, e.g. when an enemy died.
        // Attention: OgreALModule::deleteSound does all of it (detach, stop, destroy) asynchronously on the render thread and sets the pointer to null at once.
        // Formerly this waited here for the render thread (enqueueAndWait) -> visible hang, when an enemy with several sounds died.
        if (nullptr != this->loopCrossfadeSound)
        {
            OgreALModule::getInstance()->deleteSound(this->gameObjectPtr->getSceneManager(), this->loopCrossfadeSound);
            this->loopCrossfadeSound = nullptr;
        }

        if (nullptr != this->sound)
        {
            OgreALModule::getInstance()->deleteSound(this->gameObjectPtr->getSceneManager(), this->sound);
            this->sound = nullptr;
        }
    }

    inline float norm(float v, float max, float dest, float offset)
    {
        return (v * (dest / max)) + offset;
    }

    void SimpleSoundComponent::soundSpectrumFuncPtr(OgreAL::Sound* sound)
    {
        if (false == this->bConnected)
        {
            return;
        }

        if (nullptr == sound)
        {
            return;
        }

        OgreAL::Sound::SpectrumParameter* spectrumParameter = sound->getSpectrumParameter();
        if (nullptr == spectrumParameter)
        {
            return;
        }

        // Call also function in lua script, if it does exist in the lua script component
        if (nullptr == this->gameObjectPtr->getLuaScript())
        {
            return;
        }

        // Resolved NOW rather than inside the command. This callback fires once per analysis
        // window - dozens of times a second, per sound - so reading the variant at execution
        // time meant a variant access for every single queued command, all of them potentially
        // seeing a value that changed in the meantime.
        const Ogre::String capturedFunctionName = this->onSpectrumAnalysisFunctionName->getString();
        if (true == capturedFunctionName.empty())
        {
            return;
        }

        // The weak pointer covers this component being destroyed between enqueueing and
        // execution - the command's first line used to touch this->gameObjectPtr before any
        // check could run. Given how often this fires, the window is hit sooner or later.
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, capturedFunctionName]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            // Re-checked here, not only before enqueueing: commands queued shortly before a
            // disconnect would otherwise still run afterwards.
            if (false == this->bConnected)
            {
                return;
            }

            LuaScript* luaScript = this->gameObjectPtr->getLuaScript();
            if (nullptr == luaScript)
            {
                return;
            }

            luaScript->callTableFunction(capturedFunctionName);
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    bool SimpleSoundComponent::connect(void)
    {
        GameObjectComponent::connect();

        // A streamed sound is music. Started right away it plays while the scene is still loading: the first frames are long and
        // the music stutters. So it is started a little later, see update(). The sound is created right now nevertheless, so that
        // e.g. a Lua script can already switch on the spectrum analysis in its connect.
        // Not for a sound that is already playing (nothing to start) or one that plays only when in motion (update decides that).
        const bool isAlreadyPlaying = (nullptr != this->sound && true == this->sound->isPlaying());
        if (true == this->stream->getBool() && true == this->activated->getBool() && false == this->playWhenInMotion->getBool() && false == isAlreadyPlaying)
        {
            this->oldPosition = this->gameObjectPtr->getPosition();
            this->oldOrientation = this->gameObjectPtr->getOrientation();
            this->createSound();
            this->delayedStartTimer = SimpleSoundComponent::StreamStartDelay();
            return true;
        }

        this->delayedStartTimer = 0.0f;

        // Distance volume: a sound that gets quieter with the distance starts silent, update() sets the right volume after DistanceSettleTime.
        // Attention: it was computed here from the active camera. But while a scene is loading the camera is not yet where it will be (the
        // follow camera places it in its first update, or there is no active camera yet, then the factor stayed 1). The loading frames go on
        // for seconds, OgreAL plays in them, so e.g. the waterfall of Level2 was loud during the whole loading and got quiet only afterwards.
        // Also the first frames after loading are not reliable: in Level2 the scene camera 'MainCamera' is the active camera at first, the
        // game camera only a moment later, so the waterfall was still loud for a moment. Hence the settle time.
        this->distanceFactor = 1.0f;
        this->distanceSettleTimer = 0.0f;
        if (true == this->distanceVolume->getBool() && false == this->stream->getBool())
        {
            this->distanceFactor = 0.0f;
            this->distanceSettleTimer = SimpleSoundComponent::DistanceSettleTime();
        }

        this->setupSound();

        return true;
    }

    bool SimpleSoundComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->delayedStartTimer = 0.0f;

        this->oldPosition = this->gameObjectPtr->getPosition();
        this->oldOrientation = this->gameObjectPtr->getOrientation();

        // Attention: OgreALModule is a global singleton, but its destroyContent() is called per
        // app state in AppState::destroyModules(). When one state exits it takes the whole
        // OgreAL::SoundManager with it, so a state that is torn down afterwards still holds
        // OgreAL::Sound pointers whose manager no longer exists. Sound::stop() then calls
        // SoundManager::getSingleton(), which asserts on a null msSingleton and crashes.
        // The sound object itself is owned by the sound manager, so once the manager is gone
        // there is nothing left to stop or clean up here - just drop the pointer.
        if (nullptr == OgreAL::SoundManager::getSingletonPtr())
        {
            this->sound = nullptr;
            this->loopCrossfadeSound = nullptr;
            this->isLoopCrossfading = false;
            return true;
        }

        // Attention: Sound::stop() must run on the render thread. OgreAL is built without its mutex (OGREAL_THREADED 0) and stop() releases the
        // source (SoundManager::_releaseSource: mActiveSounds, mQueuedSounds, mSourcePool). On a scene change this disconnect runs on the logic
        // thread while the render thread keeps rendering loading frames (renderLoadingFrameThrottled -> SoundManager::frameStarted), which
        // updates the sounds and empties the delete queue, whose ~Sound releases sources as well. Both threads changed the same containers
        // -> heap corruption, seen as a crash in ~Sound (delete[] mBuffers) after a death in Level2, when Level1 was loaded.
        this->isLoopCrossfading = false;
        OgreAL::Sound* soundToDisable = this->sound;
        OgreAL::Sound* crossfadeSoundToStop = this->loopCrossfadeSound;

        if (nullptr != soundToDisable || nullptr != crossfadeSoundToStop)
        {
            // Capture the raw pointers instead of 'this'. The render command may run after
            // this component has already been destroyed, and dereferencing this->sound then
            // reads freed memory.
            NOWA::GraphicsModule::RenderCommand renderCommand = [soundToDisable, crossfadeSoundToStop]()
            {
                if (nullptr == OgreAL::SoundManager::getSingletonPtr())
                {
                    return;
                }

                if (nullptr != crossfadeSoundToStop)
                {
                    crossfadeSoundToStop->stop();
                }

                if (nullptr != soundToDisable)
                {
                    soundToDisable->stop();
                    soundToDisable->enableSpectrumAnalysis(false, 1, 1, OgreAL::MathWindows::BARLETT, OgreAL::AudioProcessor::SpectrumPreparationType::LINEAR, 0.0f);
                }
            };
            GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "SimpleSoundComponent::disconnect");
        }
        return true;
    }

    void SimpleSoundComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (false == notSimulating)
        {
            if (this->distanceSettleTimer > 0.0f)
            {
                // Clamped like the stream start delay, the long loading frames would eat it up at once
                this->distanceSettleTimer -= std::min(dt, 1.0f / 30.0f);
            }
            else
            {
                this->updateDistanceFactor();
            }

            if (this->delayedStartTimer > 0.0f)
            {
                // Attention: dt is clamped. The frames while the scene is still loading are long, a single one would eat up the whole delay.
                this->delayedStartTimer -= std::min(dt, 1.0f / 30.0f);
                if (this->delayedStartTimer <= 0.0f)
                {
                    this->delayedStartTimer = 0.0f;
                    this->setupSound();
                }
            }

            if (true == this->playWhenInMotion->getBool())
            {
                this->updatePlayWhenInMotion(dt);
            }
            else
            {
                this->updateLoopRegionCrossfade(dt);
            }
        }
    }

    void SimpleSoundComponent::updateLoopRegionCrossfade(Ogre::Real dt)
    {
        if (nullptr == this->sound)
        {
            return;
        }

        const Ogre::Vector2 region = this->loopRegion->getVector2();
        const Ogre::Real loopStart = region.x * 0.001f;
        const Ogre::Real loopEnd = region.y * 0.001f;
        const Ogre::Real crossfadeTime = std::min(SimpleSoundComponent::LoopCrossfadeTime(), (loopEnd - loopStart) * 0.4f);

        if (false == this->isLoopCrossfading)
        {
            // Only while activated: after setActivated(false) no new loop starts, the sound plays its rest to the end.
            if (false == this->activated->getBool() || false == this->isLoopRegionUsed() || crossfadeTime <= 0.0f || false == this->sound->isPlaying())
            {
                return;
            }

            const Ogre::Real offset = this->sound->getSecondOffset();
            // Attention: Not when the sound is already behind the region (e.g. activated again while the rest was playing), it would jump back.
            if (offset < loopEnd - crossfadeTime || offset >= loopEnd)
            {
                return;
            }

            if (nullptr == this->loopCrossfadeSound)
            {
                // Same file, not streamed: OgreAL shares the buffer with the main sound, so the second voice costs no memory.
                Ogre::String crossfadeSoundName = this->gameObjectPtr->getName() + "_" + this->soundName->getString() + "_" + Ogre::StringConverter::toString(this->index) + "_LoopCrossfade";
                this->loopCrossfadeSound = OgreALModule::getInstance()->createSound(this->gameObjectPtr->getSceneManager(), crossfadeSoundName, this->soundName->getString(), false, false);
                if (nullptr == this->loopCrossfadeSound)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SimpleSoundComponent] Error: Could not create the loop crossfade sound: " + this->soundName->getString());
                    return;
                }
                // Attaching to the scene node on the render thread, see destroySound. Inline, if already on the render thread.
                // Attention: not waiting, see createSound.
                OgreAL::Sound* soundToAttach = this->loopCrossfadeSound;
                Ogre::SceneNode* sceneNode = this->gameObjectPtr->getSceneNode();
                const bool isStatic = !this->gameObjectPtr->isDynamic();
                NOWA::GraphicsModule::RenderCommand renderCommand = [soundToAttach, sceneNode, isStatic]()
                {
                    soundToAttach->setStatic(isStatic);
                    soundToAttach->setQueryFlags(0);
                    if (false == soundToAttach->isAttached())
                    {
                        sceneNode->attachObject(soundToAttach);
                    }
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "SimpleSoundComponent::loopCrossfade");
            }

            // The fade starts from the current gain, a running fade in of the main sound is taken over as it is.
            this->loopCrossfadeBaseGain = true == this->sound->isFading() ? this->sound->getGain() : this->calculateEffectiveGain();
            this->sound->cancelFade();

            this->loopCrossfadeSound->stop();
            this->loopCrossfadeSound->setLoop(false);
            this->loopCrossfadeSound->setPitch(this->speed->getReal());
            this->loopCrossfadeSound->setRelativeToListener(this->relativeToListener->getBool());
            this->loopCrossfadeSound->setMaxGain(this->calculateEffectiveGain());
            this->loopCrossfadeSound->setGain(0.0f);
            // Attention: OgreAL::Sound::play() always returns false, even when the sound plays. So check isPlaying() afterwards.
            this->loopCrossfadeSound->play();
            if (false == this->loopCrossfadeSound->isPlaying())
            {
                // No free OpenAL source: no loop this time, the sound plays to its end. stop() also removes it from the queue of the sound manager.
                this->loopCrossfadeSound->stop();
                return;
            }
            this->loopCrossfadeSound->setGain(0.0f);
            this->loopCrossfadeSound->setSecondOffset(loopStart);

            this->loopCrossfadeElapsed = 0.0f;

            this->isLoopCrossfading = true;
            return;
        }

        if (nullptr == this->loopCrossfadeSound || false == this->loopCrossfadeSound->isPlaying())
        {
            // The second voice is gone (e.g. sound stopped from outside): leave the main sound as it is.
            this->isLoopCrossfading = false;
            if (nullptr != this->sound)
            {
                this->sound->setGain(this->loopCrossfadeBaseGain);
            }
            return;
        }

        // Progress of the fade: OpenAL updates the offset only in steps of its mix period (about 20 ms), so the gains would jump in 2 - 3 steps.
        // The frame time (scaled with the speed, because the region is in sound time) is fine-grained. The larger of both is used,
        // so that the fade surely ends, even if the frame time should not advance.
        this->loopCrossfadeElapsed += dt * this->speed->getReal();
        const Ogre::Real offsetElapsed = this->loopCrossfadeSound->getSecondOffset() - loopStart;
        Ogre::Real t = 1.0f;
        if (crossfadeTime > 0.0f)
        {
            t = std::max(this->loopCrossfadeElapsed, offsetElapsed) / crossfadeTime;
        }
        t = Ogre::Math::Clamp(t, 0.0f, 1.0f);

        if (t < 1.0f && true == this->sound->isPlaying())
        {
            // Equal power crossfade: the loudness stays the same during the fade.
            const Ogre::Real angle = t * Ogre::Math::HALF_PI;
            this->sound->setGain(this->loopCrossfadeBaseGain * Ogre::Math::Cos(angle));
            this->loopCrossfadeSound->setGain(this->loopCrossfadeBaseGain * Ogre::Math::Sin(angle));
            return;
        }

        // Fade done: the second voice becomes the main sound, the old one is free for the next loop.
        this->sound->stop();
        std::swap(this->sound, this->loopCrossfadeSound);
        this->sound->setGain(this->loopCrossfadeBaseGain);
        this->isLoopCrossfading = false;
    }

    void SimpleSoundComponent::stopLoopCrossfade(void)
    {
        this->isLoopCrossfading = false;
        if (nullptr != this->loopCrossfadeSound)
        {
            this->loopCrossfadeSound->stop();
        }
    }

    void SimpleSoundComponent::updatePlayWhenInMotion(Ogre::Real dt)
    {
        // Attention: measured against the spot where the game object came to rest, not from frame to frame. A body lying on the ground is never
        // completely still in the physics, it jitters and rocks back and forth. Formerly measured per frame (first 0.001 m / 0.001 degree, then
        // 0.05 m/s / 3 degrees per second): a rocking stone (Level9, the Geoid with an ellipsoid collision) was fast enough in single frames, so it
        // counted as moving again and again and its roll sound never ended. Rocking around the same spot never gets away from it.
        const Ogre::Real distance = (this->gameObjectPtr->getPosition() - this->oldPosition).length();

        // Angle of the rotation between the two orientations, the shorter way round
        const Ogre::Quaternion deltaOrientation = this->oldOrientation.Inverse() * this->gameObjectPtr->getOrientation();
        const Ogre::Real halfAngleCos = Ogre::Math::Abs(deltaOrientation.w) < 1.0f ? Ogre::Math::Abs(deltaOrientation.w) : 1.0f;
        const Ogre::Real angle = 2.0f * Ogre::Math::ACos(halfAngleCos).valueDegrees();

        const bool isMoving = distance > SimpleSoundComponent::MotionMinDistance() || angle > SimpleSoundComponent::MotionMinAngle();

        if (true == isMoving)
        {
            // The new reference: from here on it must get away again
            this->oldPosition = this->gameObjectPtr->getPosition();
            this->oldOrientation = this->gameObjectPtr->getOrientation();
            this->motionStillTimer = 0.0f;
            this->isMotionSilenced = false;

            if (nullptr == this->sound)
            {
                if (false == this->createSound() || nullptr == this->sound)
                {
                    return;
                }
            }

            const Ogre::Real effectiveGain = this->calculateEffectiveGain();
            const Ogre::Real fadeInTime = this->fadeInFadeOut->getVector2().x;

            if (true == this->sound->isPlaying())
            {
                // Moving again while the sound is fading out: back up to the full volume.
                if (true == this->isMotionFadingOut)
                {
                    this->isMotionFadingOut = false;
                    this->sound->setMaxGain(effectiveGain);
                    if (fadeInTime > 0.0f)
                    {
                        this->sound->fadeIn(fadeInTime);
                    }
                    else
                    {
                        this->sound->cancelFade();
                        this->sound->setGain(effectiveGain);
                    }
                }
                return;
            }

            // Attention: formerly the sound was only played here if it did not exist yet. But it is always created in postInit, so a
            // sound that was not playing was never started - Play When In Motion did nothing at all.
            this->isMotionFadingOut = false;

            // Loops as long as the game object moves. setupSound/setActivated set the configured 'Loop' value again.
            this->sound->setLoop(true);
            this->sound->setPitch(this->speed->getReal());
            this->sound->setRelativeToListener(this->relativeToListener->getBool());
            this->sound->setMaxGain(effectiveGain);

            this->sound->play();

            // Attention: fadeIn does not play the sound, it only ramps the gain, see OgreAL::Sound::fadeIn.
            if (fadeInTime > 0.0f)
            {
                this->sound->fadeIn(fadeInTime);
            }
            else
            {
                this->sound->setGain(effectiveGain);
            }
        }
        else
        {
            this->motionStillTimer += dt;

            if (nullptr == this->sound || true == this->isMotionSilenced || this->motionStillTimer < SimpleSoundComponent::MotionStillTime())
            {
                return;
            }

            if (true == this->isMotionFadingOut)
            {
                // The fade out stops the sound when it is done, see OgreAL::Sound::_updateFading. Attention: formerly nothing more was checked here.
                // If the fade out did not run to its end (refused by OgreAL, e.g. at the minimum gain, or the source was taken by another sound in
                // the middle of it), the sound played on for good, because this flag stayed set until the game object moved again.
                if (true == this->sound->isFading())
                {
                    return;
                }
                this->isMotionFadingOut = false;
                this->isMotionSilenced = true;
                this->sound->stop();
                return;
            }

            // Not playing does not mean silent for good: with all OpenAL sources in use, another sound took the source of this one and it waits
            // for the next free one, with its loop still on (see setActivated). stop() takes it out of that queue.
            if (false == this->sound->isPlaying())
            {
                this->isMotionSilenced = true;
                this->sound->stop();
                return;
            }

            const Ogre::Real fadeOutTime = this->fadeInFadeOut->getVector2().y;
            if (fadeOutTime > 0.0f && true == this->sound->fadeOut(fadeOutTime))
            {
                this->isMotionFadingOut = true;
            }
            else
            {
                this->isMotionSilenced = true;
                this->sound->stop();
            }
        }
    }

    void SimpleSoundComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (SimpleSoundComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (SimpleSoundComponent::AttrSoundName() == attribute->getName())
        {
            this->setSoundName(attribute->getString());
        }
        else if (SimpleSoundComponent::AttrVolume() == attribute->getName())
        {
            this->setVolume(attribute->getReal());
        }
        else if (SimpleSoundComponent::AttrSpeed() == attribute->getName())
        {
            this->setSpeed(attribute->getReal());
        }
        else if (SimpleSoundComponent::AttrLoop() == attribute->getName())
        {
            this->setLoop(attribute->getBool());
        }
        else if (SimpleSoundComponent::AttrFadeInFadeOut() == attribute->getName())
        {
            this->setFadeInOutTime(attribute->getVector2());
        }
        else if (SimpleSoundComponent::AttrStream() == attribute->getName())
        {
            this->setStream(attribute->getBool());
        }
        else if (SimpleSoundComponent::AttrRelativeToListener() == attribute->getName())
        {
            this->setRelativeToListener(attribute->getBool());
        }
        else if (SimpleSoundComponent::AttrPlayWhenInMotion() == attribute->getName())
        {
            this->setPlayWhenInMotion(attribute->getBool());
        }
        else if (SimpleSoundComponent::AttrSpectrumAnalysisFunctionName() == attribute->getName())
        {
            this->setOnSpectrumAnalysisFunctionName(attribute->getString());
        }
        else if (SimpleSoundComponent::AttrUseLoopRegion() == attribute->getName())
        {
            this->setUseLoopRegion(attribute->getBool());
        }
        else if (SimpleSoundComponent::AttrLoopRegion() == attribute->getName())
        {
            this->setLoopRegion(attribute->getVector2());
        }
        else if (SimpleSoundComponent::AttrDistanceVolume() == attribute->getName())
        {
            this->setDistanceVolume(attribute->getBool());
        }
        else if (SimpleSoundComponent::AttrDistanceTargetId() == attribute->getName())
        {
            this->setDistanceTargetId(attribute->getULong());
        }
        else if (SimpleSoundComponent::AttrDistanceRange() == attribute->getName())
        {
            this->setDistanceRange(attribute->getVector2());
        }
    }

    void SimpleSoundComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SoundName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->soundName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Volume"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->volume->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Speed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->speed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Loop"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->loop->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FadeInFadeOut"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fadeInFadeOut->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Stream"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->stream->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RelativeToListener"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->relativeToListener->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "PlayWhenInMotion"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->playWhenInMotion->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OnSpectrumAnalysisFunctionName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->onSpectrumAnalysisFunctionName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseLoopRegion"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useLoopRegion->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LoopRegion"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->loopRegion->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DistanceVolume"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->distanceVolume->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DistanceTargetId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->distanceTargetId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DistanceRange"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->distanceRange->getVector2())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String SimpleSoundComponent::getClassName(void) const
    {
        return "SimpleSoundComponent";
    }

    Ogre::String SimpleSoundComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void SimpleSoundComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        // An explicit call decides by itself, a pending delayed start is dropped.
        this->delayedStartTimer = 0.0f;
        if (false == activated)
        {
            if (nullptr != this->sound)
            {
                if (true == this->isLoopRegionUsed() && true == this->sound->isPlaying())
                {
                    // Loop region: no fade, no stop. update() starts no new crossfade anymore, so the sound leaves the region and plays its rest to the end, then it stops by itself.
                    this->sound->setLoop(false);
                }
                else if (true == this->sound->isPlaying())
                {
                    // Fade out smoothly instead of stopping abruptly. The fade
                    // duration is read from the configured fadeInOutTime attribute
                    // (y component = fade-out seconds) so it stays consistent with
                    // whatever the user already configured for this sound.
                    if (this->fadeInFadeOut->getVector2().y > 0)
                    {
                        this->sound->fadeOut(this->fadeInFadeOut->getVector2().y);
                    }
                    else
                    {
                        // No fade-out configured (e.g. "0 0"): stop immediately, otherwise a looping sound would never end.
                        this->sound->stop();
                    }
                }
                else
                {
                    // Attention: not playing does not mean silent for good. With all OpenAL sources in use, another sound stole the source of this one
                    // (OgreAL SoundManager::_requestSource): it waits in the queued sounds and gets the next free source with play() - e.g. the snoring
                    // of the killed gorilla came back later. stop() takes it out of that queue, without a source it does nothing else.
                    this->sound->stop();
                }
            }
        }
        else
        {
            if (true == this->bConnected)
            {
                this->setupSound();
            }

            if (nullptr != this->sound)
            {
                // FIX: same reasoning as in setupSound() - keep the fade target
                // (mMaxGain) in sync with the actually configured volume, and only
                // snap the gain directly when no fade is currently animating it,
                // so this call cannot fight a fade that setupSound() may have just
                // started (e.g. when setActivated(true) triggers setupSound() above).
                const Ogre::Real effectiveGain = this->calculateEffectiveGain();
                this->sound->setMaxGain(effectiveGain);
                if (false == this->sound->isFading())
                {
                    this->sound->setGain(effectiveGain);
                }
                this->sound->setPitch(this->speed->getReal());
                this->sound->setStream(this->stream->getBool());
                // FIX: was passing the Variant* member `loop` instead of its bool value.
                // Loop region: OpenAL does not loop, the crossfade in update() loops the region until setActivated(false).
                this->sound->setLoop(true == this->loop->getBool() && false == this->isLoopRegionUsed());
                this->sound->setRelativeToListener(this->relativeToListener->getBool());
            }
        }
    }

    bool SimpleSoundComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void SimpleSoundComponent::setSoundName(const Ogre::String& soundName)
    {
        this->soundName->setValue(soundName);
        this->createSound();
        this->oldSoundName = soundName;
    }

    Ogre::String SimpleSoundComponent::getSoundName(void) const
    {
        return this->soundName->getString();
    }

    void SimpleSoundComponent::setVolume(Ogre::Real volume)
    {
        this->volume->setValue(volume);
        if (nullptr != this->sound)
        {
            // FIX: also keep the fade target (mMaxGain) in sync here, and don't snap
            // the gain directly while a fade is still running - otherwise dragging the
            // volume slider mid-fade would instantly jump the gain and cut the fade
            // short, then have it possibly still finish ramping towards the old target.
            const Ogre::Real effectiveGain = this->calculateEffectiveGain();
            this->sound->setMaxGain(effectiveGain);
            if (false == this->sound->isFading())
            {
                this->sound->setGain(effectiveGain);
            }
        }
    }

    Ogre::Real SimpleSoundComponent::getVolume(void) const
    {
        return this->volume->getReal();
    }

    void SimpleSoundComponent::setSpeed(Ogre::Real speed)
    {
        this->speed->setValue(speed);
        if (nullptr != this->sound)
        {
            this->sound->setPitch(speed);
        }
    }

    Ogre::Real SimpleSoundComponent::getSpeed(void) const
    {
        return this->speed->getReal();
    }

    void SimpleSoundComponent::setLoop(bool loop)
    {
        this->loop->setValue(loop);
        if (nullptr != this->sound)
        {
            this->sound->setLoop(true == loop && false == this->isLoopRegionUsed());
        }
    }

    bool SimpleSoundComponent::isLooped(void) const
    {
        return this->loop->getBool();
    }

    void SimpleSoundComponent::setStream(bool stream)
    {
        if (stream != this->stream->getBool())
        {
            this->stream->setValue(stream);
            this->createSound();
        }
    }

    bool SimpleSoundComponent::isStreamed(void) const
    {
        return this->stream->getBool();
    }

    void SimpleSoundComponent::setRelativeToListener(bool relativeToListener)
    {
        this->relativeToListener->setValue(relativeToListener);
        if (nullptr != this->sound)
        {
            this->sound->setRelativeToListener(relativeToListener);
        }
    }

    bool SimpleSoundComponent::isRelativeToListener(void) const
    {
        return this->relativeToListener->getBool();
    }

    void SimpleSoundComponent::setPlayWhenInMotion(bool playWhenInMotion)
    {
        this->playWhenInMotion->setValue(playWhenInMotion);
    }

    bool SimpleSoundComponent::getPlayWhenInMotion(void) const
    {
        return this->playWhenInMotion->getBool();
    }

    void SimpleSoundComponent::enableSpectrumAnalysis(bool enable, int processingSize, int numberOfBands, OgreAL::MathWindows::WindowType windowType, OgreAL::AudioProcessor::SpectrumPreparationType spectrumPreparationType, Ogre::Real smoothFactor)
    {
        if (nullptr != this->sound)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, enable, processingSize, numberOfBands, windowType, spectrumPreparationType, smoothFactor]()
            {
                this->sound->enableSpectrumAnalysis(enable, processingSize, numberOfBands, windowType, spectrumPreparationType, smoothFactor);
            };
            GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "SimpleSoundComponent::enableSpectrumAnalysis");
        }
    }

    void SimpleSoundComponent::setOnSpectrumAnalysisFunctionName(const Ogre::String& onSpectrumAnalysisFunctionName)
    {
        if (nullptr == this->sound)
        {
            return;
        }

        this->onSpectrumAnalysisFunctionName->setValue(onSpectrumAnalysisFunctionName);
        this->onSpectrumAnalysisFunctionName->addUserData(GameObject::AttrActionGenerateLuaFunction(), onSpectrumAnalysisFunctionName + "()");
        if (false == onSpectrumAnalysisFunctionName.empty())
        {
            this->sound->addSoundSpectrumHandler(this, &SimpleSoundComponent::soundSpectrumFuncPtr);
        }
        else
        {
            this->sound->removeSoundSpectrumHandler();
        }
    }

    Ogre::String SimpleSoundComponent::getOnSpectrumAnalysisFunctionName(void) const
    {
        return this->onSpectrumAnalysisFunctionName->getString();
    }

    Ogre::Real SimpleSoundComponent::getCurrentSpectrumTimePosSec(void) const
    {
        if (nullptr != this->sound)
        {
            return this->sound->getCurrentSpectrumTimePosSec();
        }
        return 0;
    }

    int SimpleSoundComponent::getActualSpectrumSize(void) const
    {
        if (nullptr != this->sound && this->sound->getSpectrumParameter())
        {
            return this->sound->getSpectrumParameter()->actualSpectrumSize;
        }
        return 0;
    }

    int SimpleSoundComponent::getFrequency(void) const
    {
        if (nullptr != this->sound)
        {
            return this->sound->getFrequency();
        }
        return 0;
    }

    bool SimpleSoundComponent::isSpectrumArea(OgreAL::AudioProcessor::SpectrumArea spectrumArea) const
    {
        if (nullptr != this->sound && this->sound->getAudioProcessor())
        {
            return this->sound->getAudioProcessor()->isSpectrumArea(spectrumArea);
        }
        return false;
    }

    Ogre::Real SimpleSoundComponent::getSpectrumAreaIntensity(OgreAL::AudioProcessor::SpectrumArea area) const
    {
        if (nullptr != this->sound && this->sound->getAudioProcessor())
        {
            return this->sound->getSpectrumAreaIntensity(area);
        }
        return 0.0f;
    }

    void SimpleSoundComponent::setFadeInOutTime(const Ogre::Vector2& fadeInOutTime)
    {
        // FIX: this used to immediately call both this->sound->fadeIn(fadeInOutTime.x)
        // AND this->sound->fadeOut(fadeInOutTime.y) as soon as the property was written
        // (e.g. every time the properties panel actualizes/re-applies this attribute,
        // not just when the user actually changes the value). Since fadeIn() ramps
        // toward mMaxGain and fadeOut() immediately afterward starts ramping the very
        // same mGain back down toward mMinGain, the two fights each other on the very
        // next _updateFading() tick and, combined with fadeIn() previously always
        // targeting the hardcoded mMaxGain=1.0 (see setupSound()/setActivated() above),
        // this was another source of the reported "wrong/maximum volume" symptom.
        // fadeInOutTime only configures the DURATIONS to be used the next time a fade
        // is actually started (from setupSound()/setActivated()/playWhenInMotion
        // handling); it must not itself trigger a fade.
        this->fadeInFadeOut->setValue(fadeInOutTime);
    }

    void SimpleSoundComponent::setInnerOuterConeAngle(const Ogre::Vector2& innerOuterConeAngle)
    {
        if (nullptr != this->sound)
        {
            this->sound->setInnerConeAngle(innerOuterConeAngle.x);
            this->sound->setOuterConeAngle(innerOuterConeAngle.y);
        }
    }

    void SimpleSoundComponent::setOuterConeGain(Ogre::Real outerConeGain)
    {
        if (nullptr != this->sound)
        {
            this->sound->setOuterConeGain(outerConeGain);
        }
    }

    Ogre::Real SimpleSoundComponent::getOuterConeGain(void) const
    {
        if (nullptr != this->sound)
        {
            return this->sound->getOuterConeGain();
        }
        return 0.0f;
    }

    void SimpleSoundComponent::setPitch(Ogre::Real pitch)
    {
        if (nullptr != this->sound)
        {
            this->sound->setPitch(pitch);
        }
    }

    Ogre::Real SimpleSoundComponent::getPitch(void) const
    {
        if (nullptr != this->sound)
        {
            return this->sound->getPitch();
        }
        return 0.0f;
    }

    void SimpleSoundComponent::setPriority(int priority)
    {
        if (nullptr != this->sound)
        {
            this->sound->setPriority(static_cast<OgreAL::Sound::Priority>(priority));
        }
    }

    int SimpleSoundComponent::getPriority(void) const
    {
        if (nullptr != this->sound)
        {
            return this->sound->getPriority();
        }
        return 0;
    }

    void SimpleSoundComponent::setDistanceValues(const Ogre::Vector3& distanceValues)
    {
        if (nullptr != this->sound)
        {
            this->sound->setDistanceValues(distanceValues.x, distanceValues.y, distanceValues.z);
        }
    }

    void SimpleSoundComponent::setSecondOffset(Ogre::Real secondOffset)
    {
        if (nullptr != this->sound)
        {
            this->sound->setSecondOffset(secondOffset);
        }
    }

    Ogre::Real SimpleSoundComponent::getSecondOffset(void) const
    {
        if (nullptr != this->sound)
        {
            return this->sound->getSecondOffset();
        }
        return 0.0f;
    }

    void SimpleSoundComponent::setVelocity(const Ogre::Vector3& velocity)
    {
        if (nullptr != this->sound)
        {
            this->sound->setVelocity(velocity);
        }
    }

    Ogre::Vector3 SimpleSoundComponent::getVelocity(void) const
    {
        if (nullptr != this->sound)
        {
            return this->sound->getVelocity();
        }
        return Ogre::Vector3::ZERO;
    }

    void SimpleSoundComponent::setDirection(const Ogre::Vector3& direction)
    {
        if (nullptr != this->sound)
        {
            this->sound->setDirection(direction);
        }
    }

    Ogre::Vector3 SimpleSoundComponent::getDirection(void) const
    {
        if (nullptr != this->sound)
        {
            return this->sound->getDirection();
        }
        return Ogre::Vector3::NEGATIVE_UNIT_Z;
    }

    void SimpleSoundComponent::setupSound(void)
    {
        if (true == this->bShowDebugData)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[SimpleSoundComponent] setupSound() sound=" + Ogre::String(nullptr == this->sound ? "NULL" : "valid") + " activated=" + Ogre::String(this->activated->getBool() ? "true" : "false") +
                    " isPlaying=" + Ogre::String(nullptr != this->sound && this->sound->isPlaying() ? "true" : "false") + " isFading=" + Ogre::String(nullptr != this->sound && this->sound->isFading() ? "true" : "false"));
        }

        this->oldPosition = this->gameObjectPtr->getPosition();
        this->oldOrientation = this->gameObjectPtr->getOrientation();

        if (true == this->activated->getBool())
        {
            if (nullptr != this->sound)
            {
                if (true == this->sound->isPlaying())
                {
                    if (true == this->bShowDebugData)
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SimpleSoundComponent] setupSound() -> already playing, early return");
                    }
                    return;
                }
            }
        }

        this->createSound();

        if (true == this->bShowDebugData)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SimpleSoundComponent] setupSound() after createSound: sound=" + Ogre::String(nullptr == this->sound ? "NULL" : "valid"));
        }

        if (nullptr != this->sound)
        {
            if (true == this->activated->getBool())
            {
                if (true == this->sound->isPlaying())
                {
                    this->sound->stop();
                }
                this->stopLoopCrossfade();

                this->sound->play();

                // FIX: The effective volume (local * global, see calculateEffectiveGain())
                // must be known BEFORE fadeIn() is called, and OgreAL::Sound::fadeIn()
                // always animates the gain towards its internal mMaxGain member, which
                // defaults to 1.0 (100%) and is never otherwise touched by this component.
                // That is exactly why a music track configured at e.g. 10% volume used to
                // fade all the way up to 100%: fadeIn() had no way of knowing the intended
                // target. Pointing mMaxGain at the actual effective gain via setMaxGain()
                // before starting the fade makes OgreAL::Sound::fadeIn()'s own existing
                // ramp logic animate towards the correct value - no engine-side change
                // needed. As a side effect this also correctly caps this source's real
                // OpenAL AL_MAX_GAIN at the configured volume.
                const Ogre::Real effectiveGain = this->calculateEffectiveGain();
                this->sound->setMaxGain(effectiveGain);

                if (this->fadeInFadeOut->getVector2().x > 0)
                {
                    this->sound->fadeIn(this->fadeInFadeOut->getVector2().x);
                }
                else
                {
                    // Not fading in: apply the configured volume immediately. Note this
                    // must NOT be called when a fade is in progress (see above), because
                    // it would instantly snap the gain to its target and skip the fade.
                    this->sound->setGain(effectiveGain);
                }

                this->sound->setPitch(this->speed->getReal());
                this->sound->setStream(this->stream->getBool());
                // FIX: was passing the bare `loop` identifier, which resolves to the
                // Variant* member `this->loop`, not its bool value. A Variant* is never
                // null here, so it always implicitly converted to `true` - every sound
                // looped regardless of the configured "Loop" setting.
                // Loop region: OpenAL does not loop, the crossfade in update() loops the region until setActivated(false), see updateLoopRegionCrossfade().
                this->sound->setLoop(true == this->loop->getBool() && false == this->isLoopRegionUsed());
                this->sound->setRelativeToListener(this->relativeToListener->getBool());
            }
            else
            {
                if (true == this->bShowDebugData)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SimpleSoundComponent] setupSound() -> activated=false, stop+destroy");
                }
                this->sound->stop();
                this->stopLoopCrossfade();
                // this->destroySound();
            }
        }
    }

    Ogre::Real SimpleSoundComponent::calculateEffectiveGain(void) const
    {
        // stream == true  -> this component plays a streamed track, treated as music
        // stream == false -> this component plays a buffered sound effect
        int globalVolumePercent = true == this->stream->getBool() ? OgreALModule::getInstance()->getMusicVolume() : OgreALModule::getInstance()->getSoundVolume();

        Ogre::Real localVolumeFraction = this->volume->getReal() * 0.01f;
        Ogre::Real globalVolumeFraction = static_cast<Ogre::Real>(globalVolumePercent) * 0.01f;

        Ogre::Real resultVolume = localVolumeFraction * globalVolumeFraction * this->distanceFactor;

        return resultVolume;
    }

    void SimpleSoundComponent::updateDistanceFactor(void)
    {
        Ogre::Real newDistanceFactor = 1.0f;

        // Never for music, it must not get quieter, when the camera moves
        if (true == this->distanceVolume->getBool() && false == this->stream->getBool())
        {
            bool hasListener = false;
            bool onlyXY = false;
            Ogre::Vector3 listenerPosition = Ogre::Vector3::ZERO;

            const unsigned long targetId = this->distanceTargetId->getULong();
            if (0 != targetId)
            {
                GameObjectPtr targetGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(targetId);
                if (nullptr != targetGameObjectPtr)
                {
                    listenerPosition = targetGameObjectPtr->getPosition();
                    hasListener = true;
                }
            }
            else
            {
                Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
                if (nullptr != camera)
                {
                    listenerPosition = camera->getDerivedPosition();
                    // The camera of a 2.5D side view is far away in z, that distance would make every sound quiet
                    onlyXY = true;
                    hasListener = true;
                }
            }

            if (true == hasListener)
            {
                // Distance from the listener to the bounding box of this game object, so a big sound source like a waterfall is loud along its whole size
                const Ogre::Vector3 halfSize = this->gameObjectPtr->getSize() * 0.5f;
                const Ogre::Vector3 delta = listenerPosition - this->gameObjectPtr->getPosition();
                const Ogre::Vector3 outside(std::max(std::abs(delta.x) - halfSize.x, 0.0f), std::max(std::abs(delta.y) - halfSize.y, 0.0f), true == onlyXY ? 0.0f : std::max(std::abs(delta.z) - halfSize.z, 0.0f));
                const Ogre::Real distance = outside.length();

                const Ogre::Vector2 range = this->distanceRange->getVector2();
                const Ogre::Real t = Ogre::Math::Clamp((distance - range.x) / std::max(range.y - range.x, 0.001f), 0.0f, 1.0f);
                // Squared, sounds more natural than a linear fall off: quickly quieter when going away, long quiet tail
                newDistanceFactor = (1.0f - t) * (1.0f - t);
            }
        }

        // Only when it changed noticeably, but always exactly reach full volume and silence
        const bool reachedEnd = newDistanceFactor != this->distanceFactor && (0.0f == newDistanceFactor || 1.0f == newDistanceFactor);
        if (std::abs(newDistanceFactor - this->distanceFactor) < 0.01f && false == reachedEnd)
        {
            return;
        }

        this->distanceFactor = newDistanceFactor;

        if (nullptr != this->sound)
        {
            // Same as in setVolume: keep the fade target in sync, and do not snap the gain while a fade animates it
            const Ogre::Real effectiveGain = this->calculateEffectiveGain();
            this->sound->setMaxGain(effectiveGain);
            if (false == this->sound->isFading() && false == this->isLoopCrossfading)
            {
                this->sound->setGain(effectiveGain);
            }
        }
    }

    void SimpleSoundComponent::setDistanceVolume(bool distanceVolume)
    {
        this->distanceVolume->setValue(distanceVolume);
        if (false == distanceVolume && nullptr != this->gameObjectPtr)
        {
            // Back to the full volume at once, update() is only called while simulating
            this->updateDistanceFactor();
        }
    }

    bool SimpleSoundComponent::getDistanceVolume(void) const
    {
        return this->distanceVolume->getBool();
    }

    void SimpleSoundComponent::setDistanceTargetId(unsigned long distanceTargetId)
    {
        this->distanceTargetId->setValue(distanceTargetId);
    }

    unsigned long SimpleSoundComponent::getDistanceTargetId(void) const
    {
        return this->distanceTargetId->getULong();
    }

    void SimpleSoundComponent::setDistanceRange(const Ogre::Vector2& distanceRange)
    {
        Ogre::Vector2 tempDistanceRange = distanceRange;
        if (tempDistanceRange.x < 0.0f)
        {
            tempDistanceRange.x = 0.0f;
        }
        if (tempDistanceRange.y < tempDistanceRange.x)
        {
            tempDistanceRange.y = tempDistanceRange.x;
        }
        this->distanceRange->setValue(tempDistanceRange);
    }

    Ogre::Vector2 SimpleSoundComponent::getDistanceRange(void) const
    {
        return this->distanceRange->getVector2();
    }

    void SimpleSoundComponent::setUseLoopRegion(bool useLoopRegion)
    {
        this->useLoopRegion->setValue(useLoopRegion);
        this->applyLoopRegion();
    }

    bool SimpleSoundComponent::getUseLoopRegion(void) const
    {
        return this->useLoopRegion->getBool();
    }

    void SimpleSoundComponent::setLoopRegion(const Ogre::Vector2& loopRegion)
    {
        Ogre::Vector2 tempLoopRegion = loopRegion;
        if (tempLoopRegion.x < 0.0f)
        {
            tempLoopRegion.x = 0.0f;
        }
        this->loopRegion->setValue(tempLoopRegion);
        this->applyLoopRegion();
    }

    Ogre::Vector2 SimpleSoundComponent::getLoopRegion(void) const
    {
        return this->loopRegion->getVector2();
    }

    bool SimpleSoundComponent::isLoopRegionUsed(void) const
    {
        const Ogre::Vector2 region = this->loopRegion->getVector2();
        return true == this->useLoopRegion->getBool() && false == this->stream->getBool() && region.y > region.x;
    }

    void SimpleSoundComponent::applyLoopRegion(void)
    {
        if (nullptr == this->sound)
        {
            return;
        }

        // The loop region is no longer looped by OpenAL (AL_SOFT_loop_points jumps hard from the end back to the start, which is audible).
        // It is looped with a crossfade of two voices in updateLoopRegionCrossfade(). So OpenAL plays the whole sound without loop points.
        this->sound->setLoopRegion(0.0f, 0.0f);
    }

    OgreAL::Sound* SimpleSoundComponent::getSound(void) const
    {
        return this->sound;
    }

}; // namespace end
