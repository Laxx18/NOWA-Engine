#include "NOWAPrecompiled.h"
#include "OgreALModule.h"
#include "OgreResourceGroupManager.h"
#include "DeployResourceModule.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/Events.h"
#include "modules/GraphicsModule.h"

namespace NOWA
{
    OgreALModule::OgreALModule() :
        soundManager(nullptr), // at this time, only one sound manager instance is supported
        soundVolume(100),
        musicVolume(100),
        sceneManager(nullptr),
        bContinue(false) // Was not initialized before
    {
    }

    OgreALModule::~OgreALModule()
    {
    }

    OgreALModule* OgreALModule::getInstance()
    {
        static OgreALModule instance;

        return &instance;
    }

    void OgreALModule::init(Ogre::SceneManager* sceneManager)
    {
        // Runs on main thread!

        // Do not change scene manager if sounds shall continue
        if (true == this->bContinue)
        {
            return;
        }

        if (this->soundManager == nullptr)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[OgreALModule] Module created");
            Ogre::LogManager::getSingletonPtr()->logMessage("*** Initializing OgreAL ***");
            this->sceneManager = sceneManager;
            this->soundManager = new OgreAL::SoundManager(sceneManager);
            // Music files of a deployed game are encrypted (see DeployResourceModule), they are decrypted when opened
            OgreAL::SoundManager::setSoundStreamFilter(&OgreALModule::decryptSoundStream);
            Ogre::LogManager::getSingletonPtr()->logMessage("*** Finished: Initializing OgreAL ***");
        }
        else
        {
            this->sceneManager = sceneManager;
            this->soundManager->init(sceneManager);
        }
    }

    Ogre::DataStreamPtr OgreALModule::decryptSoundStream(const Ogre::DataStreamPtr& soundStream)
    {
        if (nullptr == soundStream)
        {
            return soundStream;
        }

        // Only the header is checked, so plain sound files (development, sound effects) cost nothing extra
        const char* const encryptedMagic = "NOWAENC1";
        const size_t encryptedMagicLength = 8;
        char header[encryptedMagicLength] = {0};
        const size_t readBytes = soundStream->read(header, encryptedMagicLength);
        soundStream->seek(0);

        if (readBytes < encryptedMagicLength || 0 != std::memcmp(header, encryptedMagic, encryptedMagicLength))
        {
            return soundStream;
        }

        const Ogre::String plainContent = NOWA::Core::getSingletonPtr()->decryptContent(soundStream->getAsString());
        if (true == plainContent.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[OgreALModule] Error: Could not decrypt sound file: '" + soundStream->getName() + "'");
            soundStream->seek(0);
            return soundStream;
        }

        // Same name as the file, because OgreAL re-opens e.g. the spectrum stream by the stream name
        Ogre::MemoryDataStream* memoryStream = OGRE_NEW Ogre::MemoryDataStream(soundStream->getName(), plainContent.size(), true);
        std::memcpy(memoryStream->getPtr(), plainContent.data(), plainContent.size());
        soundStream->close();
        return Ogre::DataStreamPtr(memoryStream);
    }

    void OgreALModule::destroySounds(Ogre::SceneManager* sceneManager)
    {
        if (nullptr == this->soundManager || nullptr == sceneManager)
        {
            return;
        }

        // Do not destroy sounds if sounds shall continue, when switching back to the origin AppState
        if (this->bContinue)
        {
            return;
        }

        // Note: The sounds are stored per scene manager in the sound manager, so the sounds of any app state can be destroyed,
        // not only the ones of the most recently initialized scene manager (e.g. the menu closes while the game state continues).
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[OgreALModule] Destroying sounds of scene manager: " + sceneManager->getName());

        // On the render thread, because SoundManager::frameStarted iterates the sounds there, see deleteSound
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, sceneManager]()
        {
            this->soundManager->destroyAllSounds(sceneManager);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OgreALModule::destroySounds");

        std::lock_guard<std::mutex> lock(this->soundNamesMutex);
        this->soundNames.erase(sceneManager);
        this->pausedSoundNames.erase(sceneManager);
    }

    void OgreALModule::destroyContent(void)
    {
        {
            std::lock_guard<std::mutex> lock(this->soundNamesMutex);
            this->soundNames.clear();
            this->pausedSoundNames.clear();
        }

        this->sceneManager = nullptr;
        if (this->soundManager)
        {
            delete this->soundManager;
            this->soundManager = 0;
        }
    }

    void OgreALModule::setContinue(bool bContinue)
    {
        this->bContinue = bContinue;
    }

    bool OgreALModule::getIsContinued(void) const
    {
        return this->bContinue;
    }

    void OgreALModule::setupVolumes(int soundVolume, int musicVolume)
    {
        this->soundVolume = soundVolume;
        this->musicVolume = musicVolume;
    }

    void OgreALModule::deleteSound(Ogre::SceneManager* sceneManager, OgreAL::Sound*& sound)
    {
        if (nullptr == sound)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[OgreALModule] The committed pointer to the sound is already null");
            return;
        }

        if (nullptr == this->soundManager)
        {
            sound = nullptr;
            return;
        }

        OgreAL::Sound* soundToDestroy = sound;
        const Ogre::String name = sound->getName();
        const Ogre::String fileName = sound->getFileName();

        // The caller does not know the sound anymore from here on
        sound = nullptr;

        // Remove resource
        DeployResourceModule::getInstance()->removeResource(name);

        {
            std::lock_guard<std::mutex> lock(this->soundNamesMutex);
            auto foundSceneManager = this->soundNames.find(sceneManager);
            if (this->soundNames.end() != foundSceneManager)
            {
                foundSceneManager->second.erase(name);
            }
        }

        // Attention: OgreAL is built without its mutex (OGREAL_THREADED 0). SoundManager::frameStarted runs on the render thread
        // (Root::renderOneFrame) and iterates the sound map and the delete queue. Destroying a sound from the logic thread erased the
        // map entry while the render thread was iterating it -> sporadic crash in OgreAL, e.g. when an enemy dies and its sounds are destroyed.
        // Hence everything that changes the sound manager runs on the render thread. Inline, if already on the render thread.
        //
        // Attention: NOT enqueueAndWait. A dying enemy destroys several sound components and each wait costs up to a whole render frame
        // -> visible hang. Also NOT enqueueDestroy: its ring-buffer delays by several frames and does not keep the order with the command queue.
        // A createSound with the same name (e.g. the same game object creates the sound again) would then find the sound, which is about to be
        // destroyed and get a dangling pointer. The plain enqueue keeps the order of the logic thread (FIFO), so a later createSound always
        // runs after this destroy. OpenAL sources are no GPU resources, so no frames in flight have to be waited for.
        // Nothing is captured, which may die meanwhile: no component, no game object, the sound manager is fetched when executed.
        NOWA::GraphicsModule::RenderCommand renderCommand = [sceneManager, soundToDestroy, name, fileName]()
        {
            OgreAL::SoundManager* soundManager = OgreALModule::getInstance()->soundManager;
            if (nullptr == soundManager)
            {
                return;
            }

            // Already destroyed, e.g. by destroyAllSounds or deleteSound called twice for the same sound
            if (false == soundManager->hasSound(sceneManager, name) || soundToDestroy != soundManager->getSound(sceneManager, name))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[OgreALModule] The soundname: " + fileName + " has already been deleted!");
                return;
            }

            // Detach from the scene node, the node is still alive, because its destruction is delayed by the destroy ring-buffer
            if (true == soundToDestroy->isAttached())
            {
                Ogre::SceneNode* parentSceneNode = soundToDestroy->getParentSceneNode();
                if (nullptr != parentSceneNode)
                {
                    parentSceneNode->detachObject(soundToDestroy);
                }
            }

            // Stop sound
            soundToDestroy->stop();

            // Release sound source (without deleting to prevent crashes)
            soundManager->_releaseSource(soundToDestroy);

            // Destroy the sound
            soundManager->destroySound(sceneManager, soundToDestroy);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[OgreALModule] SoundObject: " + fileName + " destroyed.");
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "OgreALModule::deleteSound");
    }

    OgreAL::Sound* OgreALModule::createSound(Ogre::SceneManager* sceneManager, const Ogre::String& name, const Ogre::String& resourceName, bool loop, bool stream)
    {
        if (!this->soundManager)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[OgreALModule] The SoundManager does not exist. Have you forgotten to create one? Call ' NOWA::Core::getSingletonPtr()->createOgreAL(void)' first.");
            return nullptr;
        }

        OgreAL::Sound* sound = nullptr;

        try
        {
            // On the render thread, because SoundManager::frameStarted iterates the sound map there, see deleteSound.
            // Ogre exceptions are caught inside and thrown again here, so that the catch below still works.
            // Attention: the check whether the sound already exists is done in here as well. The map is changed on the render thread, and a deleteSound
            // of the same name, which is still in the queue, runs before this command (FIFO), so the sound about to be destroyed is not returned.
            bool alreadyExisting = false;
            bool createFailed = false;
            Ogre::String createErrorDescription;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, &sound, &alreadyExisting, &createFailed, &createErrorDescription, sceneManager, name, resourceName, loop, stream]()
            {
                if (true == this->soundManager->hasSound(sceneManager, name))
                {
                    sound = this->soundManager->getSound(sceneManager, name);
                    alreadyExisting = true;
                    return;
                }

                try
                {
                    sound = this->soundManager->createSound(sceneManager, name, resourceName, loop, stream);
                }
                catch (const Ogre::Exception& exception)
                {
                    createFailed = true;
                    createErrorDescription = exception.getDescription();
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OgreALModule::createSound");

            if (true == alreadyExisting)
            {
                return sound;
            }

            if (true == createFailed || nullptr == sound)
            {
                OGRE_EXCEPT(Ogre::Exception::ERR_INTERNAL_ERROR, createErrorDescription, "OgreALModule::createSound");
            }

            // Remembered for pauseSounds/resumeSounds
            {
                std::lock_guard<std::mutex> lock(this->soundNamesMutex);
                this->soundNames[sceneManager].insert(name);
            }

            // Set volume
            if (true == stream)
            {
                sound->setGain(Ogre::Real(this->musicVolume) / 100.0f);
            }
            else
            {
                sound->setGain(Ogre::Real(this->soundVolume) / 100.0f);
            }

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[OgreALModule] Sound: " + name + " created.");
        }
        catch (const Ogre::Exception& exception)
        {
            Ogre::String message = "[OgreALModule] Could not create sound : " + name + " description : " + exception.getDescription();
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, message);
            boost::shared_ptr<EventDataFeedback> eventDataNavigationMeshFeedback(new EventDataFeedback(false, message));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataNavigationMeshFeedback);
        }

        return sound; // This will now return after the promise is resolved
    }

    OgreAL::Sound* OgreALModule::playVoice(const Ogre::String& uniqueName, const Ogre::String& fileName, Ogre::Real& durationSeconds)
    {
        durationSeconds = 0.0f;

        if (nullptr == this->soundManager || nullptr == this->sceneManager)
        {
            return nullptr;
        }

        // Not every line has a voice (NoTTS, not generated yet): no error, the text is just shown without voice
        if (false == Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(fileName))
        {
            return nullptr;
        }

        // Directly on the sound manager, not via createSound: this is called on the render thread, like the body of the render command there.
        OgreAL::Sound* sound = nullptr;
        try
        {
            sound = this->soundManager->createSound(this->sceneManager, uniqueName, fileName, false, false);
        }
        catch (const Ogre::Exception& exception)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[OgreALModule] Could not create voice: " + fileName + " description: " + exception.getDescription());
            return nullptr;
        }

        if (nullptr == sound)
        {
            return nullptr;
        }

        // Remembered for pauseSounds/resumeSounds, so the voice stops with the menu
        {
            std::lock_guard<std::mutex> lock(this->soundNamesMutex);
            this->soundNames[this->sceneManager].insert(uniqueName);
        }

        // A voice does not depend on a position: always at the same volume. Always at full volume, independent of the sound volume option,
        // so the spoken lines are never drowned by effects.
        sound->setRelativeToListener(true);
        sound->setGain(1.0f);
        sound->play();

        durationSeconds = sound->getSecondDuration();

        return sound;
    }

    void OgreALModule::stopVoice(OgreAL::Sound*& sound)
    {
        if (nullptr == sound)
        {
            return;
        }

        if (nullptr == this->sceneManager)
        {
            sound = nullptr;
            return;
        }

        this->deleteSound(this->sceneManager, sound);
    }

    void OgreALModule::setSoundDopplerEffect(Ogre::Real value)
    {
        assert((this->soundManager != nullptr) && "[OgreALModule::setSoundDopplerEffect] SoundManager is already NULL");

        this->soundManager->setDopplerFactor(value);
    }

    void OgreALModule::setSoundSpeed(Ogre::Real speed)
    {
        assert((this->soundManager != nullptr) && "[OgreALModule::setSoundSpeed] SoundManager is already NULL");

        this->soundManager->setSpeedOfSound(speed);
    }

    void OgreALModule::setSoundCullDistance(Ogre::SceneManager* sceneManager, Ogre::Real distance)
    {
        assert((this->soundManager != nullptr) && "[OgreALModule::setSoundCullDistance] SoundManager is already NULL");

        this->soundManager->setCullDistance(sceneManager, distance);
    }

    OgreAL::SoundManager* OgreALModule::getSoundManager(void) const
    {
        assert((this->soundManager != nullptr) && "[OgreALModule::getSoundManager] SoundManager is already NULL");
        return this->soundManager;
    }

    void OgreALModule::setSoundVolume(int soundVolume)
    {
        this->soundVolume = soundVolume;
    }

    void OgreALModule::setMusicVolume(int musicVolume)
    {
        this->musicVolume = musicVolume;
    }

    OgreAL::Sound* OgreALModule::getSound(Ogre::SceneManager* sceneManager, const Ogre::String& soundName)
    {
        assert((this->soundManager != nullptr) && "[OgreALModule::getSound] SoundManager is already NULL");
        if (this->soundManager->hasSound(sceneManager, soundName))
        {
            return this->soundManager->getSound(sceneManager, soundName);
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[OgreALModule] There is no such sound");
            return nullptr;
        }
    }

    void OgreALModule::pauseSounds(Ogre::SceneManager* sceneManager)
    {
        // Sounds that shall continue across app states (setContinue(true)) are not paused
        if (nullptr == this->soundManager || nullptr == sceneManager || true == this->bContinue)
        {
            return;
        }

        std::lock_guard<std::mutex> lock(this->soundNamesMutex);

        std::vector<Ogre::String>& pausedNames = this->pausedSoundNames[sceneManager];
        pausedNames.clear();

        auto foundSceneManager = this->soundNames.find(sceneManager);
        if (this->soundNames.end() == foundSceneManager)
        {
            return;
        }

        for (const Ogre::String& soundName : foundSceneManager->second)
        {
            // The sound may have been destroyed without deleteSound (e.g. directly via the sound manager)
            if (false == this->soundManager->hasSound(sceneManager, soundName))
            {
                continue;
            }

            OgreAL::Sound* sound = this->soundManager->getSound(sceneManager, soundName);
            if (nullptr != sound && true == sound->isPlaying())
            {
                sound->pause();
                pausedNames.emplace_back(soundName);
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[OgreALModule] Paused " + Ogre::StringConverter::toString(pausedNames.size()) + " sounds.");
    }

    void OgreALModule::resumeSounds(Ogre::SceneManager* sceneManager)
    {
        if (nullptr == this->soundManager || nullptr == sceneManager)
        {
            return;
        }

        std::lock_guard<std::mutex> lock(this->soundNamesMutex);

        auto foundPaused = this->pausedSoundNames.find(sceneManager);
        if (this->pausedSoundNames.end() == foundPaused)
        {
            return;
        }

        // Only the sounds that were playing when the state has been paused, so that sounds stopped on purpose stay stopped
        for (const Ogre::String& soundName : foundPaused->second)
        {
            if (false == this->soundManager->hasSound(sceneManager, soundName))
            {
                continue;
            }

            OgreAL::Sound* sound = this->soundManager->getSound(sceneManager, soundName);
            if (nullptr != sound && true == sound->isPaused())
            {
                sound->play();
            }
        }

        this->pausedSoundNames.erase(foundPaused);
    }

    int OgreALModule::getSoundVolume(void) const
    {
        return this->soundVolume;
    }

    int OgreALModule::getMusicVolume(void) const
    {
        return this->musicVolume;
    }

} // namespace end