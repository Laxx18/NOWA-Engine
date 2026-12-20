/*---------------------------------------------------------------------------*\
** This source file is part of OgreAL                                        **
** an OpenAL plugin for the Ogre Rendering Engine.                           **
**                                                                           **
** Copyright 2006 Casey Borders                                              **
**                                                                           **
** OgreAL is free software; you can redistribute it and/or modify it under   **
** the terms of the GNU Lesser General Public License as published by the    **
** Free Software Foundation; either version 2, or (at your option) any later **
** version.                                                                  **
**                                                                           **
** The developer really likes screenshots and while he recognises that the   **
** fact that this is an AUDIO plugin means that the fruits of his labor will **
** never been seen in these images he would like to kindly ask that you send **
** screenshots of your application using his library to                      **
** screenshots@mooproductions.org                                            **
**                                                                           **
** Please bear in mind that the sending of these screenshots means that you  **
** are agreeing to allow the developer to display them in the media of his   **
** choice.  They will, however, be fully credited to the person sending the  **
** email or, if you wish them to be credited differently, please state that  **
** in the body of the email.                                                 **
**                                                                           **
** OgreAL is distributed in the hope that it will be useful, but WITHOUT     **
** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or     **
** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for **
** more details.                                                             **
**                                                                           **
** You should have received a copy of the GNU General Public License along   **
** with OgreAL; see the file LICENSE.  If not, write to the                  **
** Free Software Foundation, Inc.,                                           **
** 59 Temple Place - Suite 330,                                              **
** Boston, MA 02111-1307, USA.                                               **
\*---------------------------------------------------------------------------*/

#include "OgreALException.h"
#include "OgreALSoundManager.h"
#include <sstream>
#include <atomic>
#include <thread>

#include <algorithm>
#include <execution>

template<> OgreAL::SoundManager* Ogre::Singleton<OgreAL::SoundManager>::msSingleton = 0;

#if OGREAL_THREADED
boost::thread* OgreAL::SoundManager::mOgreALThread = 0;
bool OgreAL::SoundManager::mShuttingDown = false;
#endif

// Diagnostic: logs (at most every 2 seconds) when a sound gets no OpenAL source, with the pool state and all sounds holding one.
// Only on that path, no per frame cost. Comment out, when not needed anymore.
#define NOWA_SOUND_DIAG

#ifdef NOWA_SOUND_DIAG
#include <chrono>
#endif

namespace
{
	// Distance of a sound to the listener. A sound relative to the listener has its offset as position.
	// Attention: formerly _requestSource always took the derived position, so it compared other values than the sorting and updateSourceAllocations.
	Ogre::Real distanceToListener(const OgreAL::Sound* sound)
	{
		if (true == sound->isRelativeToListener())
		{
			return sound->getPosition().length();
		}
		return sound->getDerivedPosition().distance(OgreAL::Listener::getSingleton().getDerivedPosition());
	}

	// A sound that holds a source but cannot be heard: stopped, or its gain is (almost) zero, e.g. a loop far away (SimpleSoundComponent distance volume)
	// or culled. Its source is the first one to give away.
	bool isSilent(const OgreAL::Sound* sound)
	{
		// Not while fading: a fade in starts at gain 0.
		return true == sound->isStopped() || (sound->getGain() <= 0.001f && false == sound->isFading());
	}

#ifdef NOWA_SOUND_DIAG
	void logNoSource(const OgreAL::Sound* sound, const char* what, int maxNumSources, size_t freeSources, const std::vector<OgreAL::Sound*>& activeSounds, size_t queuedSounds)
	{
		static std::chrono::steady_clock::time_point lastLogTime;
		const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
		if (now - lastLogTime < std::chrono::seconds(2))
		{
			return;
		}
		lastLogTime = now;

		Ogre::String line = "[SoundDiag] No source for '" + sound->getName() + "' (" + Ogre::String(what) + "). Sources: " + Ogre::StringConverter::toString(maxNumSources) +
			" free: " + Ogre::StringConverter::toString(freeSources) + " active: " + Ogre::StringConverter::toString(activeSounds.size()) +
			" queued: " + Ogre::StringConverter::toString(queuedSounds) + ". Holding a source:";
		for (const OgreAL::Sound* activeSound : activeSounds)
		{
			line += " " + activeSound->getName() + "(gain " + Ogre::StringConverter::toString(activeSound->getGain(), 2) + (activeSound->isLooping() ? " loop" : "") +
				(activeSound->isStopped() ? " stopped" : "") + ")";
		}
		Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, line);
	}
#endif
}

namespace
{
	// Owner and depth of the sound state lock, see OgreAL::_lockSoundState.
	std::atomic<std::thread::id> soundStateOwner{ std::thread::id() };
	// Only read and written by the thread that owns the lock.
	unsigned int soundStateDepth = 0;
}

namespace OgreAL
{
	// Attention: OgreAL is built without its mutex (OGREAL_THREADED 0), but it is used from two threads: the render thread updates all sounds every frame
	// (frameStarted -> updateSounds, a finished one-shot gives its source back in Sound::updateSound) and destroys them (OgreALModule::deleteSound), while
	// the logic thread plays and stops them (SimpleSoundComponent::setActivated from Lua, the step and jump sound of the player controller).
	// Both changed the source pool and the lists of active and queued sounds at the same time. The typical case: Lua plays a one-shot "off and on again"
	// (setActivated(false), setActivated(true)) at the moment it ends by itself. Both threads read the same source of the sound, before one of them set
	// it to AL_NONE, and gave it back to the pool TWICE. From then on two sounds got the same OpenAL source: the jump of the player played on the source
	// of an egg of the pterodactyl, the hit of the cudgel stopped another sound, for the rest of the game. Lots of sounds start and end at the death of a
	// boss (death sound, its sounds destroyed, the eggs destroyed), so it showed up right after the pterodactyl of Level5.
	// Hence one lock for the whole sound state. No std::mutex: an atomic owner, recursive (play of a queued sound inside _releaseSource, stop inside
	// ~Sound inside performDeleteQueueCycle). Not contended it costs one atomic operation. Contended, the logic thread waits until the render thread has
	// updated the sounds (a few microseconds, at most the decoding of a streamed chunk), only when it plays or stops a sound in exactly that moment.
	void _lockSoundState(void)
	{
		const std::thread::id self = std::this_thread::get_id();
		if (soundStateOwner.load(std::memory_order_acquire) == self)
		{
			++soundStateDepth;
			return;
		}

		unsigned int spins = 0;
		std::thread::id expected;
		while (false == soundStateOwner.compare_exchange_weak(expected, self, std::memory_order_acquire, std::memory_order_relaxed))
		{
			expected = std::thread::id();
			if (++spins > 64)
			{
				std::this_thread::yield();
			}
		}
		soundStateDepth = 1;
	}

	void _unlockSoundState(void)
	{
		if (0 == --soundStateDepth)
		{
			soundStateOwner.store(std::thread::id(), std::memory_order_release);
		}
	}

	namespace
	{
		struct SoundStateLock
		{
			SoundStateLock()
			{
				_lockSoundState();
			}
			~SoundStateLock()
			{
				_unlockSoundState();
			}
			SoundStateLock(const SoundStateLock&) = delete;
			SoundStateLock& operator=(const SoundStateLock&) = delete;
		};
	}

	const Ogre::String SoundManager::SOUND_FILE = "SoundFile";
	const Ogre::String SoundManager::LOOP_STATE = "LoopState";
	const Ogre::String SoundManager::STREAM = "Stream";

	const ALenum SoundManager::xRamAuto = alGetEnumValue("AL_STORAGE_AUTO");
	const ALenum SoundManager::xRamHardware = alGetEnumValue("AL_STORAGE_HARDWARE");
	const ALenum SoundManager::xRamAccessible = alGetEnumValue("AL_STORAGE_ACCESSIBLE");

	SoundManager::SoundManager(Ogre::SceneManager* sceneMgr, const Ogre::String& deviceName, int maxNumSources) :
		mEAXSupport(false),
		mEAXVersion(0),
		mXRAMSupport(false),
		mEFXSupport(false),
		mSendsPerSource(10),
		mContext(0),
		mDevice(0),
		mDopplerFactor(1.0),
		mSpeedOfSound(343.3),
		mCullDistance(-1.0),
		mMaxNumSources(maxNumSources),
		mMajorVersion(0),
		mMinorVersion(0),
		mLastDeltaTime(0.0),
		mRenderQueueId(0)
	{
		Ogre::LogManager::getSingleton().logMessage("*-*-* OgreAL Initialization");

		mSoundContainer.emplace(sceneMgr, std::map<Ogre::String, Sound*>());

		// Create and register Sound and Listener Factories
		mSoundFactory = new SoundFactory();
		mListenerFactory = new ListenerFactory();

		Ogre::Root::getSingleton().addMovableObjectFactory(mSoundFactory);
		Ogre::Root::getSingleton().addMovableObjectFactory(mListenerFactory);

		Ogre::LogManager::getSingleton().logMessage("*-*-* Creating OpenAL");

		initializeDevice(deviceName);

		checkFeatureSupport();

		createListener(sceneMgr);

#if OGREAL_THREADED
		// Kick off the update thread
		Ogre::LogManager::getSingleton().logMessage("Creating OgreAL Thread");
		mOgreALThread = new boost::thread(boost::function0<void>(&SoundManager::threadUpdate));
#else
		// Register for frame events
		Ogre::Root::getSingleton().addFrameListener(this);
#endif
	}

	SoundManager::~SoundManager()
	{
		Ogre::LogManager::getSingleton().logMessage("*-*-* OgreAL Shutdown");

#if OGREAL_THREADED
		// Clean up the threading
		Ogre::LogManager::getSingleton().logMessage("Shutting Down OgreAL Thread");
		mShuttingDown = true;
		mOgreALThread->join();
		delete mOgreALThread;
		mOgreALThread = 0;
#else
		// Unregister for frame events
		Ogre::Root::getSingleton().removeFrameListener(this);
#endif

		// delete all Sound pointers in the SoundMap
		// destroyAllSounds();

		// Destroy the Listener and all Sounds
		Listener* listener = Listener::getSingletonPtr();
		if (nullptr != listener)
		{
			delete listener;
			listener = nullptr;
		}

		// Clean out mActiveSounds and mQueuedSounds
		mActiveSounds.clear();
		mQueuedSounds.clear();

		// Clean up the SourcePool
		while (!mSourcePool.empty())
		{
			alDeleteSources(1, &mSourcePool.front());
			CheckError(alGetError(), "Failed to destroy source");
			mSourcePool.pop();
		}

		// delete all FormatData pointers in the FormatMap;
		std::for_each(mSupportedFormats.begin(), mSupportedFormats.end(), DeleteSecond());
		mSupportedFormats.clear();

		// Unregister the Sound and Listener Factories
		Ogre::Root::getSingleton().removeMovableObjectFactory(mSoundFactory);
		Ogre::Root::getSingleton().removeMovableObjectFactory(mListenerFactory);
		delete mListenerFactory;
		delete mSoundFactory;

		Ogre::LogManager::getSingleton().logMessage("*-*-* Releasing OpenAL");

		// Release the OpenAL Context and the Audio device
		alcMakeContextCurrent(NULL);
		alcDestroyContext(mContext);
		alcCloseDevice(mDevice);
	}

	SoundManager* SoundManager::getSingletonPtr(void)
	{
		return msSingleton;
	}

	SoundManager& SoundManager::getSingleton(void)
	{
		assert(msSingleton);  return (*msSingleton);
	}

	void SoundManager::init(Ogre::SceneManager* sceneMgr)
	{
		mSoundContainer.emplace(sceneMgr, std::map<Ogre::String, Sound*>());

		createListener(sceneMgr);
	}

	Sound* SoundManager::createSound(Ogre::SceneManager* sceneMgr, const Ogre::String& name,
		const Ogre::String& fileName, bool loop, bool stream)
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			bool soundExists = this->hasSound(sceneMgr, name);
		CheckCondition(!soundExists, 13, "A Sound with name '" + name + "' already exists.");

		Ogre::NameValuePairList fileTypePair;
		fileTypePair[SOUND_FILE] = fileName;
		fileTypePair[LOOP_STATE] = Ogre::StringConverter::toString(loop);
		fileTypePair[STREAM] = Ogre::StringConverter::toString(stream);
		fileTypePair["name"] = name;

		Sound* newSound = static_cast<Sound*>(mSoundFactory->createInstance(
			Ogre::Id::generateNewId<Ogre::MovableObject>(),
			&sceneMgr->_getEntityMemoryManager(Ogre::SCENE_DYNAMIC),
			sceneMgr, &fileTypePair));

		// mSoundMap[name] = newSound;

		const auto it = mSoundContainer.find(sceneMgr);
		if (it != mSoundContainer.cend())
		{
			it->second.insert(std::make_pair(name, newSound));
		}

		return newSound;
	}

	Sound* SoundManager::getSound(Ogre::SceneManager* sceneMgr, const Ogre::String& name) const
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			SoundContainer::const_iterator soundItr = mSoundContainer.find(sceneMgr);
		if (soundItr == mSoundContainer.cend())
		{
			throw Ogre::Exception(Ogre::Exception::ERR_ITEM_NOT_FOUND,
				"SceneManager does not exist.",
				"SceneManager::getMovableObject");
		}

		auto subIt = soundItr->second.find(name);
		if (subIt == soundItr->second.cend())
		{
			throw Ogre::Exception(Ogre::Exception::ERR_ITEM_NOT_FOUND,
				"Object named '" + name + "' does not exist.",
				"SceneManager::getMovableObject");
		}

		return subIt->second;
	}

	bool SoundManager::hasSound(Ogre::SceneManager* sceneMgr, const Ogre::String& name) const
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			SoundContainer::const_iterator soundItr = mSoundContainer.find(sceneMgr);
		if (soundItr != mSoundContainer.cend())
		{
			auto subIt = soundItr->second.find(name);
			if (subIt != soundItr->second.cend())
			{
				return true;
			}
		}
		return false;
	}

	SoundContainerIterPair SoundManager::getSoundIterator()
	{
		return SoundContainerIterPair(mSoundContainer.begin(), mSoundContainer.end());
	}

	void SoundManager::destroySound(Ogre::SceneManager* sceneMgr, Sound* sound)
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			destroySound(sceneMgr, sound->getName());
	}

	void SoundManager::destroySound(Ogre::SceneManager* sceneMgr, const Ogre::String& name)
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX
			SoundStateLock soundStateLock;

		const auto soundItr = mSoundContainer.find(sceneMgr);
		if (soundItr != mSoundContainer.cend())
		{
			const auto subIt = soundItr->second.find(name);
			if (subIt != soundItr->second.end())
			{
				mSoundsToDestroy.push_back(subIt->second);
				std::map<Ogre::String, Sound*>& soundMap = soundItr->second;
				soundMap.erase(subIt->first);
			}
		}
	}

	void SoundManager::destroyAllSounds(Ogre::SceneManager* sceneMgr)
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			const auto soundItr = mSoundContainer.find(sceneMgr);
		if (soundItr != mSoundContainer.cend())
		{
			// Delete all Sound pointers in the SoundMap.
			std::map<Ogre::String, Sound*>& soundMap = soundItr->second;
			std::for_each(soundMap.begin(), soundMap.end(), DeleteSecond());
			soundMap.clear();
			mSoundContainer.erase(sceneMgr);
		}

		// Delete all Sounds scheduled for deletion.
		performDeleteQueueCycle();

		// Also flush gain values.
		mSoundGainMap.clear();

		// Destroy the Listener and all Sounds
		Listener* listener = Listener::getSingletonPtr();
		if (nullptr != listener)
		{
			delete listener;
			listener = nullptr;
		}
	}

	void SoundManager::pauseAllSounds(Ogre::SceneManager* sceneMgr)
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			SoundContainer::const_iterator soundItr = mSoundContainer.find(sceneMgr);
		if (soundItr != mSoundContainer.cend())
		{
			const std::map<Ogre::String, Sound*>& soundMap = soundItr->second;
			for (auto subIt = soundMap.cbegin(); subIt != soundMap.cend(); ++subIt)
			{
				if (subIt->second->isPlaying())
				{
					subIt->second->pause();
					mPauseResumeAll.push_back(subIt->second);
				}
			}
		}
	}

	void SoundManager::resumeAllSounds()
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			SoundList::iterator soundItr;
		for (soundItr = mPauseResumeAll.begin(); soundItr != mPauseResumeAll.end(); ++soundItr)
		{
			(*soundItr)->play();
		}
		mPauseResumeAll.clear();
	}

	void SoundManager::createListener(Ogre::SceneManager* sceneMgr)
	{
		Listener* listener = Listener::getSingletonPtr();
		if (nullptr != listener)
		{
			delete listener;
			listener = nullptr;
		}

		Ogre::NameValuePairList fileTypePair;
		fileTypePair["name"] = "Default_Listener";

		listener = static_cast<Listener*>
			(mListenerFactory->createInstance(
			Ogre::Id::generateNewId<Ogre::MovableObject>(),
			&sceneMgr->_getEntityMemoryManager(Ogre::SCENE_DYNAMIC),
			sceneMgr, &fileTypePair));
	}

	Listener* SoundManager::getListener() const
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			return Listener::getSingletonPtr();
	}


	struct SoundManager::SortLowToHigh
	{
		bool operator()(const Sound* sound1, const Sound* sound2)const
		{
			// First we see if either sound has stopped and not given up its source
			if (sound1->isStopped() && !sound2->isStopped())
				return true;
			else if (sound2->isStopped() && !sound1->isStopped())
				return false;
			else if (sound1->isStopped() && sound2->isStopped())
				return sound1 < sound2;

			// If they are both playing we'll test priority
			if (sound1->getPriority() < sound2->getPriority())
				return true;
			else if (sound1->getPriority() > sound2->getPriority())
				return false;

			// If they are the same priority we'll test against the
			// distance from the listener
			Ogre::Real distSound1, distSound2;
			Ogre::Vector3 listenerPos = Listener::getSingleton().getDerivedPosition();
			if (sound1->isRelativeToListener())
			{
				distSound1 = sound1->getPosition().length();
			}
			else
			{
				distSound1 = sound1->getDerivedPosition().distance(listenerPos);
			}

			if (sound2->isRelativeToListener())
			{
				// Attention: was sound1 (copy and paste). The order was not consistent anymore (a < b and b < a at the same time), which std::sort
				// does not allow: the sounds were sorted at random, so a random sound had to give away its source.
				distSound2 = sound2->getPosition().length();
			}
			else
			{
				distSound2 = sound2->getDerivedPosition().distance(listenerPos);
			}

			if (distSound1 > distSound2)
				return true;
			else if (distSound1 < distSound2)
				return false;

			// If they are at the same priority and distance from the listener then
			// they are both equally well suited to being sacrificed so we compare
			// their pointers since it really doesn't matter
			return sound1 < sound2;
		}
	};

	struct SoundManager::SortHighToLow
	{
		bool operator()(const Sound* sound1, const Sound* sound2)const
		{
			// First we'll test priority
			if (sound1->getPriority() > sound2->getPriority())
				return true;
			else if (sound1->getPriority() < sound2->getPriority())
				return false;

			// If they are the same priority we'll test against the
			// distance from the listener
			Ogre::Real distSound1, distSound2;
			Ogre::Vector3 listenerPos = Listener::getSingleton().getDerivedPosition();
			if (sound1->isRelativeToListener())
			{
				distSound1 = sound1->getPosition().length();
			}
			else
			{
				distSound1 = sound1->getDerivedPosition().distance(listenerPos);
			}

			if (sound2->isRelativeToListener())
			{
				// Attention: was sound1 (copy and paste). The order was not consistent anymore (a < b and b < a at the same time), which std::sort
				// does not allow: the sounds were sorted at random, so a random sound had to give away its source.
				distSound2 = sound2->getPosition().length();
			}
			else
			{
				distSound2 = sound2->getDerivedPosition().distance(listenerPos);
			}

			if (distSound1 < distSound2)
				return true;
			else if (distSound1 > distSound2)
				return false;

			// If they are at the same priority and distance from the listener then
			// they are both equally well suited to stealing a source so we compare
			// their pointers since it really doesn't matter
			return sound1 < sound2;
		}
	};

	bool SoundManager::frameStarted(const Ogre::FrameEvent& evt)
	{
		// Do this before any fading gets updated
		mLastDeltaTime = evt.timeSinceLastFrame;

		// See _lockSoundState.
		SoundStateLock soundStateLock;

		// If there are sounds to delete, do so now.
		if (mSoundsToDestroy.size() > 0)
		{
			performDeleteQueueCycle();
		}

		updateSounds();
		return true;
	}

	void SoundManager::setDopplerFactor(Ogre::Real dopplerFactor)
	{
		// Negative values are invalid
		if (dopplerFactor < 0) return;

		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			mDopplerFactor = dopplerFactor;
		alDopplerFactor(mDopplerFactor);
		CheckError(alGetError(), "Failed to set Doppler Factor");
	}

	void SoundManager::setSpeedOfSound(Ogre::Real speedOfSound)
	{
		// Negative values are invalid
		if (speedOfSound < 0) return;

		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			mSpeedOfSound = speedOfSound;
		alSpeedOfSound(mSpeedOfSound);
		CheckError(alGetError(), "Failed to set Speed of Sound");
	}

	Ogre::Real SoundManager::getCullDistance() const
	{
		return mCullDistance;
	}

	void SoundManager::setCullDistance(Ogre::SceneManager* sceneMgr, Ogre::Real distance)
	{
		// Assign new cull distance.
		mCullDistance = distance;

		SoundContainer::const_iterator soundItr = mSoundContainer.find(sceneMgr);
		if (soundItr != mSoundContainer.cend())
		{
			const std::map<Ogre::String, Sound*>& soundMap = soundItr->second;
			// Go over all sounds.
			for (auto subIt = soundMap.cbegin(); subIt != soundMap.cend(); ++subIt)
			{
				// Perform a cull cycle on the sound, redoing all culls based on the 
				// newly set cull distance.
				performSoundCull(subIt->second);
			}
		}
	}

	namespace
	{
		SoundManager::SoundStreamFilter& soundStreamFilterInstance()
		{
			static SoundManager::SoundStreamFilter filter;
			return filter;
		}
	}

	void SoundManager::setSoundStreamFilter(const SoundStreamFilter& filter)
	{
		soundStreamFilterInstance() = filter;
	}

	Ogre::DataStreamPtr SoundManager::openSoundStream(const Ogre::String& fileName)
	{
		Ogre::ResourceGroupManager* groupManager = Ogre::ResourceGroupManager::getSingletonPtr();
		const Ogre::String group = groupManager->findGroupContainingResource(fileName);
		Ogre::DataStreamPtr soundStream = groupManager->openResource(fileName, group);

		const SoundStreamFilter& filter = soundStreamFilterInstance();
		if (filter && soundStream)
		{
			Ogre::DataStreamPtr filteredStream = filter(soundStream);
			if (filteredStream)
			{
				return filteredStream;
			}
		}
		return soundStream;
	}

	Ogre::StringVector SoundManager::getDeviceList()
	{
		const ALCchar* deviceList = alcGetString(NULL, ALC_DEVICE_SPECIFIER);

		Ogre::StringVector deviceVector;
		/*
		** The list returned by the call to alcGetString has the names of the
		** devices seperated by NULL characters and the list is terminated by
		** two NULL characters, so we can cast the list into a string and it
		** will automatically stop at the first NULL that it sees, then we
		** can move the pointer ahead by the lenght of that string + 1 and we
		** will be at the begining of the next string.  Once we hit an empty
		** string we know that we've found the double NULL that terminates the
		** list and we can stop there.
		*/
		while (*deviceList != '\0')
		{
			try
			{
				ALCdevice* device = alcOpenDevice(deviceList);

				if (device)
				{
					CheckError(alcGetError(device), "Unable to open device");

					// Device seems to be valid
					ALCcontext* context = alcCreateContext(device, NULL);
					CheckError(alcGetError(device), "Unable to create context");
					if (context)
					{
						// Context seems to be valid
						alcMakeContextCurrent(context);
						CheckError(alcGetError(device), "Unable to make context current");
						deviceVector.push_back(alcGetString(device, ALC_DEVICE_SPECIFIER));
						alcMakeContextCurrent(NULL);
						CheckError(alcGetError(device), "Unable to clear current context");
						alcDestroyContext(context);
						CheckError(alcGetError(device), "Unable to destroy context");
					}
					alcCloseDevice(device);
				}
				else
				{
					// There is a chance that because the device could not be
					// opened, the error flag was set, clear it.
					alcGetError(device);
				}
			}
			catch (...)
			{
				// Don't die here, we'll just skip this device.
			}

			deviceList += strlen(deviceList) + 1;
		}

		return deviceVector;
	}

	FormatMapIterator SoundManager::getSupportedFormatIterator()
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			return FormatMapIterator(mSupportedFormats.begin(), mSupportedFormats.end());
	}

	const FormatData* SoundManager::retrieveFormatData(AudioFormat format) const
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			FormatMap::const_iterator itr = mSupportedFormats.find(format);
		if (itr != mSupportedFormats.end())
			return itr->second;
		else
			return 0;
	}

	//ALboolean SoundManager::eaxSetBufferMode(Size numBuffers, BufferRef *buffers, EAXMode bufferMode)
	//{
	//	// Lock Mutex
	//	OGREAL_LOCK_AUTO_MUTEX

	//	Ogre::LogManager::getSingleton().logMessage(" === Setting X-RAM Buffer Mode");
	//	if(bufferMode == xRamHardware)
	//	{
	//		ALint size;
	//		alGetBufferi(*buffers, AL_SIZE, &size);
	//		// If the buffer won't fit in xram, return false
	//		if(mXRamSize < (mXRamFree + size)) return AL_FALSE;

	//		Ogre::LogManager::getSingleton().logMessage(" === Allocating " + Ogre::StringConverter::toString(size) +
	//			" bytes of X-RAM");
	//	}
	//	// Try setting the buffer mode, if it fails return false
	//	if(mSetXRamMode(numBuffers, buffers, bufferMode) == AL_FALSE) return AL_FALSE;

	//	mXRamFree = alGetEnumValue("AL_EAX_RAM_FREE");
	//	return AL_TRUE;
	//}
	//
	//ALenum SoundManager::eaxGetBufferMode(BufferRef buffer, ALint *reserved)
	//{
	//	// Lock Mutex
	//	OGREAL_LOCK_AUTO_MUTEX

	//	return mGetXRamMode(buffer, reserved);
	//}

	void SoundManager::_removeBufferRef(const Ogre::String& bufferName)
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			mSoundFactory->_removeBufferRef(bufferName);
	}

	void SoundManager::_addBufferRef(const Ogre::String& bufferName, BufferRef buffer)
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX

			mSoundFactory->_addBufferRef(bufferName, buffer);
	}

	bool SoundManager::isWorthQueueing(Sound* sound) const
	{
		// A looping sound or a stream (music) plays on, so it shall get the next free source. A one-shot sound only makes sense at the moment it was started.
		return true == sound->isLooping() || true == sound->isStreaming();
	}

	SourceRef SoundManager::_requestSource(Sound* sound)
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX
			SoundStateLock soundStateLock;

		if (sound->getSource() != AL_NONE)
		{
			// This sound already has a source, so we'll just return the same one
			return sound->getSource();
		}

		// Attention: a sound without a source must not be in the active list. It was, when two threads requested a source for it at the same time
		// (see _lockSoundState): it got two sources and stood in the list twice, so after its destruction a dangling pointer was left there.
		for (SoundList::iterator itr = mActiveSounds.begin(); itr != mActiveSounds.end(); ++itr)
		{
			if ((*itr) == sound)
			{
#ifdef NOWA_SOUND_DIAG
				Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[SoundDiag] '" + sound->getName() + "' was active without a source, removed from the active sounds.");
#endif
				mActiveSounds.erase(itr);
				break;
			}
		}

		SoundList::iterator soundItr;
		for (soundItr = mQueuedSounds.begin(); soundItr != mQueuedSounds.end(); ++soundItr)
		{
			if ((*soundItr) == sound)
			{
				// This sound has already requested a source
				return AL_NONE;
				break;
			}
		}

		if (!mSourcePool.empty())
		{
			mActiveSounds.push_back(sound);
			SourceRef source = mSourcePool.front();
			mSourcePool.pop();
#ifdef NOWA_SOUND_DIAG
			// Two sounds on the same OpenAL source: what the player heard as the wrong sound. Must never happen anymore, see _lockSoundState.
			// Attention: here inside the SoundManager, because Sound::getSource is only accessible for it.
			for (Sound* activeSound : mActiveSounds)
			{
				if (activeSound != sound && activeSound->getSource() == source)
				{
					Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[SoundDiag] Source " + Ogre::StringConverter::toString(static_cast<unsigned int>(source)) + " handed to '" + sound->getName() +
						"', but '" + activeSound->getName() + "' still plays on it.");
					break;
				}
			}
#endif
			// Set while the lock is held, not later by the caller (mSource = _requestSource(this)), see _lockSoundState.
			sound->setSource(source);
			return source;
		}
		// Beefed up check. Wasn't safe before.
		else if (!mActiveSounds.empty())
		{
			// Attention: a sound that cannot be heard (stopped, or a loop far away with gain 0) gives its source away first. Before only the
			// front of the sorted list was asked, and only by priority and distance: with the pool used up by silent loops (waterfall, water,
			// enemies far away), a one-shot like the hit of the cudgel lost against them and was dropped, it was never heard.
			SoundList::iterator victimItr = mActiveSounds.begin();
			bool victimIsSilent = false;
			for (SoundList::iterator itr = mActiveSounds.begin(); itr != mActiveSounds.end(); ++itr)
			{
				if ((*itr) != sound && true == isSilent(*itr))
				{
					victimItr = itr;
					victimIsSilent = true;
					break;
				}
			}

			Sound* activeSound = *victimItr;
			Ogre::Real distSound = distanceToListener(sound);
			Ogre::Real distActiveSound = distanceToListener(activeSound);

			if (true == victimIsSilent || sound->getPriority() > activeSound->getPriority() ||
				sound->getPriority() == activeSound->getPriority() && distSound < distActiveSound)
			{
				// Attention: the stolen sound must give up the source completely, exactly like updateSourceAllocations does. Before it kept
				// its mSource, so two sounds drove the SAME OpenAL source: every setPitch, play, stop and isPlaying of the old sound went to
				// the new one. With all sources in use (many looping sounds), e.g. the slow, deep pitch of the resting rolling stone ended up
				// on the player's step sound for good, and the stone's roll sound was heard although the stone lay still.
				activeSound->pause();
				activeSound->unqueueBuffers();
				SourceRef source = activeSound->getSource();
				activeSound->setSource(AL_NONE);
				mActiveSounds.erase(victimItr);
				// Attention: only a sound that keeps on playing (loop or music) waits for a new source. A one-shot sound waiting in the queue was played
				// much later at a random moment: whenever any other sound released its source (e.g. the step sound of the player at every step).
				if (true == isWorthQueueing(activeSound))
				{
					mQueuedSounds.push_back(activeSound);
				}

				mActiveSounds.push_back(sound);
				sound->setSource(source);
				return source;
			}
			else
			{
				// Same as above: a one-shot sound, which gets no source now, is dropped and not played later at a wrong moment.
				const bool queued = isWorthQueueing(sound);
				if (true == queued)
				{
					mQueuedSounds.push_back(sound);
				}
#ifdef NOWA_SOUND_DIAG
				logNoSource(sound, true == queued ? "queued" : "dropped", mMaxNumSources, mSourcePool.size(), mActiveSounds, mQueuedSounds.size());
#endif
				return AL_NONE;
			}
		}

		// No sources in the source pool, no active sounds to steal from.
#ifdef NOWA_SOUND_DIAG
		logNoSource(sound, "no source at all", mMaxNumSources, mSourcePool.size(), mActiveSounds, mQueuedSounds.size());
#endif
		return AL_NONE;
	}

	SourceRef SoundManager::_releaseSource(Sound* sound)
	{
		// Lock Mutex
		OGREAL_LOCK_AUTO_MUTEX
			SoundStateLock soundStateLock;

		bool soundFound = false;
		SoundList::iterator soundItr;
		// Look for the sound in the active sounds list.
		for (soundItr = mActiveSounds.begin(); soundItr != mActiveSounds.end(); ++soundItr)
		{
			// If we've found the sound.
			if ((*soundItr) == sound)
			{
				// Erase and flag as found.
				mActiveSounds.erase(soundItr);
				soundFound = true;
				break;
			}
		}

		// If it's not in the active list, check the queued list.
		if (!soundFound)
		{
			for (soundItr = mQueuedSounds.begin(); soundItr != mQueuedSounds.end(); ++soundItr)
			{
				if ((*soundItr) == sound)
				{
					mQueuedSounds.erase(soundItr);
					break;
				}
			}
		}

		// At this stage we're going to assume that we have found the sound in either
		// the active or queued sounds list and that we've removed it. If we've removed
		// it and it has a valid source, then this source can be assigned to the first
		// sound in line for a source (a sound in the queued sounds list).
		SourceRef source = sound->getSource();
		// If the sound released had a valid source.
		if (source != AL_NONE)
		{
			// Attention: taken away from the sound right here, while the lock is held, and not only by the caller afterwards (mSource = _releaseSource(this)).
			// Else a second release of the same sound (render thread: the sound has ended, logic thread: stop) found the source again and put it into the
			// pool a second time, see _lockSoundState.
			sound->setSource(AL_NONE);

			// Unbind the buffer from the source. This also decrements the reference count, 
			// which needs to be done before we try to release the buffer. In any case we
			// want the next sound to have a clean buffer.
			alSourcei(source, AL_BUFFER, 0);
			CheckError(alGetError(), "Failed to unbind buffer from source.");

			// If there are queued sounds.
			if (!mQueuedSounds.empty())
			{
				// Give the first queued sound the source.
				Sound* queuedSound = mQueuedSounds.front();
				mQueuedSounds.erase(mQueuedSounds.begin());

				queuedSound->setSource(source);
				queuedSound->play();
				mActiveSounds.push_back(queuedSound);

				// No queued sounds.
			}
			else
			{
				mSourcePool.push(source);
			}
		}

		return AL_NONE;
	}

	Ogre::ObjectMemoryManager* SoundManager::getDefaultMemoryManager() const
	{
		Ogre::SceneManager* sceneManager = mSoundContainer.begin()->first;
		return &sceneManager->_getEntityMemoryManager(Ogre::SCENE_DYNAMIC);
	}

	int SoundManager::createSourcePool()
	{
		SourceRef source;

		// Starting with no sources.
		int numSources = 0;
		// So 
		while (alGetError() == AL_NO_ERROR && numSources < mMaxNumSources)
		{
			// Clear source handle and generate the source.
			source = 0;
			alGenSources(1, &source);

			// If source creation worked.
			if (source != 0)
			{
				// Store the source in the list and keep track of count.
				mSourcePool.push(source);
				numSources++;

			}
			else
			{
				// Failed to generate all required sources. Clear state.
				alGetError();
				// Discontinue generation of sources.
				break;
			}
		}

		// If we could not generate all necessary sources.
		if (numSources != mMaxNumSources)
		{
			// Notify the user that they are limited.
			Ogre::LogManager::getSingleton().logMessage("OgreAL: Warning: Failed to generate all required sources.");
		}

		return numSources;
	}

	void SoundManager::initializeDevice(const Ogre::String& deviceName)
	{
		alcGetIntegerv(NULL, ALC_MAJOR_VERSION, sizeof(mMajorVersion), &mMajorVersion);
		CheckError(alcGetError(NULL), "Failed to retrieve version info");
		alcGetIntegerv(NULL, ALC_MINOR_VERSION, sizeof(mMinorVersion), &mMinorVersion);
		CheckError(alcGetError(NULL), "Failed to retrieve version info");

		Ogre::LogManager::getSingleton().logMessage("OpenAL Version: " +
			Ogre::StringConverter::toString(mMajorVersion) + "." +
			Ogre::StringConverter::toString(mMinorVersion));

		/*
		** OpenAL versions prior to 1.0 DO NOT support device enumeration, so we
		** need to test the current version and decide if we should try to find
		** an appropriate device or if we should just open the default device.
		*/
		bool deviceInList = false;
		if (mMajorVersion >= 1 && mMinorVersion >= 1)
		{
			Ogre::LogManager::getSingleton().logMessage("Available Devices");
			Ogre::LogManager::getSingleton().logMessage("-----------------");

			// List devices in log and see if the sugested device is in the list
			Ogre::StringVector deviceList = getDeviceList();
			std::stringstream ss;
			Ogre::StringVector::iterator deviceItr;
			for (deviceItr = deviceList.begin(); deviceItr != deviceList.end() && (*deviceItr).compare("") != 0; ++deviceItr)
			{
				deviceInList = (*deviceItr).compare(deviceName) == 0;
				ss << " * " << (*deviceItr);
				Ogre::LogManager::getSingleton().logMessage(ss.str());
				ss.clear(); ss.str("");
			}
		}

		// If the suggested device is in the list we use it, otherwise select the default device
		mDevice = alcOpenDevice(deviceInList ? deviceName.c_str() : NULL);
		CheckError(alcGetError(mDevice), "Failed to open Device");

		try
		{
			CheckCondition(mDevice != NULL, 13, "Failed to open audio device");
		}
		catch (...)
		{

		}

		Ogre::LogManager::getSingleton().logMessage("Choosing: " + Ogre::String(alcGetString(mDevice, ALC_DEVICE_SPECIFIER)));

		// Create OpenAL Context
		mContext = alcCreateContext(mDevice, NULL);
		CheckError(alcGetError(mDevice), "Failed to create Context");

		try
		{
			CheckCondition(mContext != NULL, 13, "Failed to create OpenAL Context");
		}
		catch (...)
		{

		}

		alcMakeContextCurrent(mContext);
		CheckError(alcGetError(mDevice), "Failed to set current context");
	}

	void SoundManager::checkFeatureSupport()
	{
		// Check for Supported Formats
		ALenum eBufferFormat = 0;
		eBufferFormat = alcGetEnumValue(mDevice, "AL_FORMAT_MONO16");
		if (eBufferFormat) mSupportedFormats[MONO_CHANNEL] =
			new FormatData(eBufferFormat, "AL_FORMAT_MONO16", "Monophonic Sound");
		eBufferFormat = alcGetEnumValue(mDevice, "AL_FORMAT_STEREO16");
		if (eBufferFormat) mSupportedFormats[STEREO_CHANNEL] =
			new FormatData(eBufferFormat, "AL_FORMAT_STEREO16", "Stereo Sound");
		eBufferFormat = alcGetEnumValue(mDevice, "AL_FORMAT_QUAD16");
		if (eBufferFormat) mSupportedFormats[QUAD_CHANNEL] =
			new FormatData(eBufferFormat, "AL_FORMAT_QUAD16", "4 Channel Sound");
		eBufferFormat = alcGetEnumValue(mDevice, "AL_FORMAT_51CHN16");
		if (eBufferFormat) mSupportedFormats[MULTI_CHANNEL_51] =
			new FormatData(eBufferFormat, "AL_FORMAT_51CHN16", "5.1 Surround Sound");
		eBufferFormat = alcGetEnumValue(mDevice, "AL_FORMAT_61CHN16");
		if (eBufferFormat) mSupportedFormats[MULTI_CHANNEL_61] =
			new FormatData(eBufferFormat, "AL_FORMAT_61CHN16", "6.1 Surround Sound");
		eBufferFormat = alcGetEnumValue(mDevice, "AL_FORMAT_71CHN16");
		if (eBufferFormat) mSupportedFormats[MULTI_CHANNEL_71] =
			new FormatData(eBufferFormat, "AL_FORMAT_71CHN16", "7.1 Surround Sound");

		// Log supported formats
		FormatMapIterator itr = getSupportedFormatIterator();
		Ogre::LogManager::getSingleton().logMessage("Supported Formats");
		Ogre::LogManager::getSingleton().logMessage("-----------------");
		while (itr.hasMoreElements())
		{
			Ogre::LogManager::getSingleton().logMessage(" * " + std::string(const_cast<char*>
				(itr.peekNextValue()->formatName)) + ", " + itr.peekNextValue()->formatDescription);
			itr.getNext();
		}

		// Check for EAX Support
		std::stringbuf versionString;
		for (int version = 5; version >= 2; version--)
		{
			versionString.str("EAX" + Ogre::StringConverter::toString(version) + ".0");
			if (alIsExtensionPresent(versionString.str().data()) == AL_TRUE)
			{
				mEAXSupport = true;
				mEAXVersion = version;
				versionString.str("EAX " + Ogre::StringConverter::toString(version) + ".0 Detected");
				Ogre::LogManager::getSingleton().logMessage(versionString.str());
				break;
			}
		}

		// Check for EFX Support
		if (alcIsExtensionPresent(mDevice, "ALC_EXT_EFX") == AL_TRUE)
		{
			Ogre::LogManager::getSingleton().logMessage("EFX Extension Found");
		}

		// Check for X-RAM extension
		/*if(alIsExtensionPresent("EAX-RAM") == AL_TRUE)
		{
			mXRAMSupport = true;
			Ogre::LogManager::getSingleton().logMessage("X-RAM Detected");

			EAXSetBufferMode setXRamMode = (EAXSetBufferMode)alGetProcAddress("EAXSetBufferMode");
			EAXGetBufferMode getXRamMode = (EAXGetBufferMode)alGetProcAddress("EAXGetBufferMode");
			mXRamSize = alGetEnumValue("AL_EAX_RAM_SIZE");
			mXRamFree = alGetEnumValue("AL_EAX_RAM_FREE");

			Ogre::LogManager::getSingleton().logMessage("X-RAM: " + Ogre::StringConverter::toString(mXRamSize) +
				" (" + Ogre::StringConverter::toString(mXRamFree) + " free)");
		}*/

		// Create our pool of sources
		mMaxNumSources = createSourcePool();
	}

	void SoundManager::updateSounds()
	{
		// Lock Mutex
		// OGREAL_LOCK_AUTO_MUTEX


		for (auto it = mSoundContainer.cbegin(); it != mSoundContainer.cend(); ++it)
		{
			const std::map<Ogre::String, Sound*>& soundMap = it->second;
			// Go over all sounds.
			for (auto subIt = soundMap.cbegin(); subIt != soundMap.cend(); ++subIt)
			{
				// Update the Sound and Listeners if necessary	

				// Perform a sound update.
				subIt->second->updateSound();

				// If culling is enabled, perform cull on the sound.
				if (mCullDistance > 0.0)
				{
					performSoundCull(subIt->second);
				}
			}
		}

		if (nullptr != Listener::getSingletonPtr())
			Listener::getSingletonPtr()->updateListener();

		// Before sorting, lock states to use cache. Otherwise it is possible for
		// a sound to change state in the middle of sorting and cause a segmentation
		// fault. It has happened to me on numerous occasions.
		for (auto it = mSoundContainer.cbegin(); it != mSoundContainer.cend(); ++it)
		{
			const std::map<Ogre::String, Sound*>& soundMap = it->second;
			// Go over all sounds.
			for (auto subIt = soundMap.cbegin(); subIt != soundMap.cend(); ++subIt)
			{
				subIt->second->setStateCached(true);
			}
		}
		// Sort the active and queued sounds
		// Attention: not parallel anymore. The comparators ask the sounds for their state, priority and position, and a handful of sounds is
		// sorted faster on one thread than the parallel sort can even start its workers.
		std::sort(mActiveSounds.begin(), mActiveSounds.end(), SortLowToHigh());
		std::sort(mQueuedSounds.begin(), mQueuedSounds.end(), SortHighToLow());
		// Revert back to live states.
		for (auto it = mSoundContainer.cbegin(); it != mSoundContainer.cend(); ++it)
		{
			const std::map<Ogre::String, Sound*>& soundMap = it->second;
			// Go over all sounds.
			for (auto subIt = soundMap.cbegin(); subIt != soundMap.cend(); ++subIt)
			{
				subIt->second->setStateCached(false);
			}
		}

		// Check to see if we should sacrifice any sounds
		updateSourceAllocations();
	}

	void SoundManager::updateSourceAllocations()
	{
		while (!mQueuedSounds.empty() && !mActiveSounds.empty())
		{
			Sound* queuedSound = mQueuedSounds.front();
			Sound* activeSound = mActiveSounds.front();

			Ogre::Real distQueuedSound, distActiveSound;
			Ogre::Vector3 listenerPos = Listener::getSingleton().getDerivedPosition();
			if (queuedSound->isRelativeToListener())
			{
				distQueuedSound = queuedSound->getPosition().length();
			}
			else
			{
				distQueuedSound = queuedSound->getDerivedPosition().distance(listenerPos);
			}

			if (activeSound->isRelativeToListener())
			{
				distActiveSound = activeSound->getPosition().length();
			}
			else
			{
				distActiveSound = activeSound->getDerivedPosition().distance(listenerPos);
			}

			if (queuedSound->getPriority() > activeSound->getPriority() ||
				queuedSound->getPriority() == activeSound->getPriority() &&
				distQueuedSound < distActiveSound)
			{
				// Remove the sounds from their respective lists
				mActiveSounds.erase(mActiveSounds.begin());
				mQueuedSounds.erase(mQueuedSounds.begin());

				// Steal the source from the currently active sound
				activeSound->pause();
				activeSound->unqueueBuffers();
				SourceRef source = activeSound->getSource();
				activeSound->setSource(AL_NONE);

				// Kickstart the currently queued sound
				queuedSound->setSource(source);
				queuedSound->play();

				// Add the sound back to the correct lists
				mActiveSounds.push_back(queuedSound);
				// Attention: a stolen one-shot sound is not queued again, else it is played again later at a random moment, see _requestSource.
				if (true == isWorthQueueing(activeSound))
				{
					mQueuedSounds.push_back(activeSound);
				}
			}
			else
			{
				// We have no more sounds that we can sacrifice
				break;
			}
		}
	}

	void SoundManager::performDeleteQueueCycle()
	{
		// Destroy any sounds that were queued last frame
		SoundList::iterator soundItr = mSoundsToDestroy.begin();
		while (!mSoundsToDestroy.empty())
		{
			// Grab the pointer to the sound.
			Sound* sound = *soundItr;

			// If the sound has stored gain for distance culling.
			SoundGainMap::iterator soundGainItr = mSoundGainMap.find(sound);
			if (soundGainItr != mSoundGainMap.end())
			{
				// Delete it along with the sound.
				mSoundGainMap.erase(soundGainItr);
			}

			// Free sound instance.
			delete sound;
			// Remove from sound list.
			soundItr = mSoundsToDestroy.erase(soundItr);
		}
	}

	void SoundManager::performSoundCull(Sound* sound)
	{
		// Get the distance between the sound and the listener.
		Ogre::Vector3 soundToListener = sound->getDerivedPosition() - getListener()->getPosition();
		// Attempt to get the iterator for the sound from the cull map.
		SoundGainMap::iterator soundGainItr = mSoundGainMap.find(sound);

		// If the sound is further than the cull distance from the listener and
		// is not already culled, cull it.
		if (soundToListener.length() > mCullDistance &&
			soundGainItr == mSoundGainMap.end())
		{
			cullSound(sound);

			// Or if the sound is closer than the cull distance to the listener,
			// or the culling has been turned off but the sound is culled, uncull.
		}
		else if ((soundToListener.length() <= mCullDistance ||
			mCullDistance <= 0.0) &&
			soundGainItr != mSoundGainMap.end())
		{
			uncullSound(soundGainItr);
		}
	}

	// Callers of this function must guarantee that the sound is valid and not 
	// already culled.
	void SoundManager::cullSound(Sound* sound)
	{
		// Add to the culling map.
		mSoundGainMap[sound] = sound->getGain();
		// Set gain of the sound to zero.
		sound->setGain(0.0);
	}

	// Callers of this function must guarantee that the sound is valid and that
	// it is already culled (ie. has an entry in the sound gain map.
	void SoundManager::uncullSound(Sound* sound)
	{
		// Attempt to find the sound.
		SoundGainMap::iterator i = mSoundGainMap.find(sound);
		// If the sound exists, uncull it.
		if (i != mSoundGainMap.end())
		{
			uncullSound(i);
		}
	}

	void SoundManager::uncullSound(SoundGainMap::iterator& soundGainItr)
	{
		// Restore the sound's gain.
		soundGainItr->first->setGain(soundGainItr->second);
		// Remove the entry from the gain map.
		mSoundGainMap.erase(soundGainItr);
	}

} // Namespace