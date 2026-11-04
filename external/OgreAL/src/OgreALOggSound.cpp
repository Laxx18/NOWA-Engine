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
#include "OgreALOggSound.h"

/*
** These next four methods are custom accessor functions to allow the Ogg Vorbis
** libraries to be able to stream audio data directly from an Ogre::DataStreamPtr
*/
size_t OgreALOggStreamRead(void* ptr, size_t size, size_t nmemb, void* datasource)
{
	Ogre::DataStreamPtr dataStream = *reinterpret_cast<Ogre::DataStreamPtr*>(datasource);
	return dataStream->read(ptr, size);
}

int OgreALOggStreamSeek(void* datasource, ogg_int64_t offset, int whence)
{
	Ogre::DataStreamPtr dataStream = *reinterpret_cast<Ogre::DataStreamPtr*>(datasource);
	switch (whence)
	{
	case SEEK_SET:
		dataStream->seek(offset);
		break;
	case SEEK_END:
		dataStream->seek(dataStream->size() + 8000);
		// Falling through purposefully here
		break;
	case SEEK_CUR:
		dataStream->skip(offset);
		break;
	}

	return 0;
}

int OgreALOggStreamClose(void* datasource)
{
	return 0;
}

long OgreALOggStreamTell(void* datasource)
{
	Ogre::DataStreamPtr dataStream = *reinterpret_cast<Ogre::DataStreamPtr*>(datasource);
	return static_cast<long>(dataStream->tell());
}

/*
** End Custome Accessors
*/

namespace OgreAL
{
	OggSound::OggSound(Ogre::SceneManager* sceneMgr, const Ogre::String& name, const Ogre::DataStreamPtr& soundStream, bool loop, bool stream) :
		Sound(sceneMgr, name, soundStream->getName(), stream)
	{
		try
		{
			mSoundStream = soundStream;

			// Set up custom accessors
			ov_callbacks callbacks;
			callbacks.close_func = OgreALOggStreamClose;
			callbacks.tell_func = OgreALOggStreamTell;
			callbacks.read_func = OgreALOggStreamRead;
			callbacks.seek_func = OgreALOggStreamSeek;

			// Open the Ogre::DataStreamPtr
			CheckCondition(ov_open_callbacks(&mSoundStream, &mOggStream, NULL, 0, callbacks) >= 0, 1, "Could not open Ogg stream.");

			mVorbisInfo = ov_info(&mOggStream, -1);
			unsigned long channels = mVorbisInfo->channels;
			mFreq = mVorbisInfo->rate;
			mChannels = mVorbisInfo->channels;
			mBPS = 16;
			mLoop = loop;

			calculateFormatInfo();

			mDataSize = mOggStream.end;

			mLengthInSeconds = ov_time_total(&mOggStream, -1);
			// Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "Length: " + Ogre::StringConverter::toString(mLengthInSeconds));

			generateBuffers();
			mBuffersLoaded = loadBuffers();
		}
		catch (Ogre::Exception e)
		{
			for (int i = 0; i < mNumBuffers; i++)
			{
				if (mBuffers[i] && alIsBuffer(mBuffers[i]) == AL_TRUE)
				{
					alDeleteBuffers(1, &mBuffers[i]);
					CheckError(alGetError(), "Failed to delete Buffer");
				}
			}

			ov_clear(&mOggStream);

			throw (e);
		}
	}

	OggSound::~OggSound()
	{
		ov_clear(&mOggStream);
	}

	bool OggSound::loadBuffers()
	{
		for (int i = 0; i < mNumBuffers; i++)
		{
			CheckCondition(AL_NONE != mBuffers[i], 13, "Could not generate buffer");
			Buffer buffer = bufferData(&mOggStream, mStream ? mBufferSize : 0);
			alBufferData(mBuffers[i], mFormat, &buffer[0], static_cast<Size>(buffer.size()), mFreq);
			CheckError(alGetError(), "Could not load buffer data");
		}

		return true;
	}

	bool OggSound::unloadBuffers()
	{
		if (mStream)
		{
			ov_time_seek(&mOggStream, 0);
			return false;
		}
		else
		{
			return true;
		}
	}

	void OggSound::setSecondOffset(Ogre::Real seconds)
	{
		if (seconds < 0) return;

		if (!mStream)
		{
			Sound::setSecondOffset(seconds);
		}
		else
		{
			bool wasPlaying = isPlaying();

			pause();
			ov_time_seek(&mOggStream, seconds);

			if (wasPlaying) play();
		}
	}

	Ogre::Real OggSound::getSecondOffset()
	{
		if (!mStream)
		{
			return Sound::getSecondOffset();
		}
		else
		{
			/*
			** We know that we are playing a buffer and that we have another buffer loaded.
			** We also know that each buffer is 1/4 of a second when full.
			** We can get the current offset in the OggStream which will be after both bufers
			** and subtract from that 1/4 of a second for the waiting buffer and 1/4 of a second
			** minus the offset into the current buffer to get the current overall offset.
			*/

			Ogre::Real oggStreamOffset = ov_time_tell(&mOggStream);
			Ogre::Real bufferOffset = Sound::getSecondOffset();

			// All buffers but the playing one wait, each 1/4 of a second
			Ogre::Real totalOffset = oggStreamOffset - (static_cast<Ogre::Real>(mNumBuffers - 1) * 0.25f + (0.25f - bufferOffset));
			return totalOffset;
		}
	}

	void OggSound::enableSpectrumAnalysis(bool enable, int processingSize, int numberOfBands, MathWindows::WindowType windowType,
		AudioProcessor::SpectrumPreparationType spectrumPreparationType, Ogre::Real smoothFactor)
	{
		if (true == enable)
		{
			/*if (processingSize < 1024)
			{
				processingSize = 1024;

				Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
					"[OggSound] enableSpectrumAnalysis: Minimum processingSize is 1024! Adjusted to 1024 because of VSYNC which minimum dt is 16MS, "
					"a spectrum size of 512 will never work, because mTargetDeltaMS would result in 10MS, which cannot work! "
					"So minimum spectrum size is 1024, which will result in mTargetDeltaMS of 21MS!");
			}*/

			mSpectrumProcessingSize = processingSize;
			mSpectrumNumberOfBands = numberOfBands;
			mMathWindowType = windowType;
			mSpectrumPreparationType = spectrumPreparationType;

			// Reset timing state so spectrum / beat detection starts clean
			mFirstTimeReady = true;
			mFractionSum = 0.0f;
			mRenderDelta = 0;
			mTotalElapsedTime = 0.0f;
			mCurrentSpectrumPos = 0.0f;

			const unsigned int arraySize = mSpectrumProcessingSize * 2;

			if (nullptr == mSpectrumParameter)
			{
				Ogre::ResourceGroupManager* groupManager = Ogre::ResourceGroupManager::getSingletonPtr();
				Ogre::String group = groupManager->findGroupContainingResource(mSoundStream->getName());
				mSpectrumSoundStream = groupManager->openResource(mSoundStream->getName(), group);

				/*auto locations = groupManager->listResourceFileInfo(group);
				Ogre::String filePathName;

				for (size_t i = 0; i < locations->size(); i++)
				{
					if (locations->at(i).filename == mSoundStream->getName())
					{
						filePathName = locations->at(i).archive->getName() + "/" + locations->at(i).filename;
						break;
					}
				}

				// Open the Ogre::DataStreamPtr
				CheckCondition(ov_fopen(filePathName.c_str(), &mSpectrumOggStream) >= 0, 1, "Could not open Ogg spectrum stream.");*/

				// Set up custom accessors
				ov_callbacks callbacks;
				callbacks.close_func = OgreALOggStreamClose;
				callbacks.tell_func = OgreALOggStreamTell;
				callbacks.read_func = OgreALOggStreamRead;
				callbacks.seek_func = OgreALOggStreamSeek;

				// Open the Ogre::DataStreamPtr for spectrum
				CheckCondition(ov_open_callbacks(&mSpectrumSoundStream, &mSpectrumOggStream, nullptr, 0, callbacks) >= 0, 1,
					"Could not open Ogg spectrum stream.");

				// mBufferSize * 4 = samples per second
				mAudioProcessor = new AudioProcessor(static_cast<int>(arraySize), mFreq, mSpectrumNumberOfBands,
					mBufferSize * 4, mMathWindowType, mSpectrumPreparationType, smoothFactor);

				mSpectrumParameter = new SpectrumParameter;
				mSpectrumParameter->VUpoints.resize(arraySize, 0.0f);
				mSpectrumParameter->phase.resize(mSpectrumProcessingSize, 0.0f);
				mSpectrumParameter->frequency.resize(mSpectrumProcessingSize, 0.0f);
				mSpectrumParameter->amplitude.resize(mSpectrumProcessingSize, 0.0f);
				mSpectrumParameter->level.resize(mSpectrumNumberOfBands, 0.0f);
				mSpectrumParameter->actualSpectrumSize = mAudioProcessor->getLevelSpectrum().size();

				mLastTime = mTimer.getMilliseconds();

				// Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "sumSamplings: " + Ogre::StringConverter::toString(sumSamplings));
				// Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "targetDelta: " + Ogre::StringConverter::toString(mTargetDeltaSec));
			}
		}
		else
		{
			mSumDataRead = 0;
			mSpectrumProcessingSize = 0;
			mSpectrumNumberOfBands = 0;
			mDataRead = 0;
			mCurrentSpectrumPos = 0.0f;

			// Reset timing state for next enable
			mFirstTimeReady = true;
			mFractionSum = 0.0f;
			mRenderDelta = 0;
			mTotalElapsedTime = 0.0f;

			// FIX: this cleanup must NOT depend on mSpectrumCallback being set.
			// mSpectrumParameter is exactly what gates the normal loop-restart logic
			// down in updateSound() via `if (eof && !mSpectrumParameter)`. If
			// mSpectrumCallback happened to be null here (never set, or cleared
			// separately from disabling spectrum analysis), mSpectrumParameter was
			// NEVER reset to nullptr - it stayed a dangling non-null pointer forever.
			// That silently and permanently blocked the loop-restart branch below,
			// regardless of whether spectrum analysis was actually still in use.
			if (nullptr != mAudioProcessor)
			{
				delete mAudioProcessor;
				mAudioProcessor = nullptr;
			}

			if (nullptr != mSpectrumParameter)
			{
				delete mSpectrumParameter;
				mSpectrumParameter = nullptr;
			}
		}
	}

	bool OggSound::updateSound()
	{
		// FIX (root cause of loop never restarting): Sound::updateSound() (base class)
		// decides "finished" purely from the raw OpenAL source state (isStopped(), i.e.
		// AL_SOURCE_STATE == AL_STOPPED). OpenAL enters that exact state on EVERY buffer
		// underrun too - not just on genuine end-of-file - and the base class has no idea
		// mOggStream still has more data (or should loop). The old `buffersQueued > 0`
		// check below was meant to distinguish "recoverable underrun" from "really done",
		// but right at our own loop boundary (while THIS function's eof-handling further
		// down is mid-refill) that check can race: Sound::updateSound() runs first (it's
		// called unconditionally right here, before our own eof loop even executes), sees
		// isStopped()==true, and immediately releases mSource + sets mManualStop=true -
		// permanently, since nothing else ever calls play() again. Once that happens,
		// mSource is AL_NONE by the time we reach our own eof/loop code below, so it never
		// runs, and mLoopedCallback never fires again for this sound.
		//
		// The correct ownership split: for a STREAMING OggSound, only OggSound itself may
		// decide "really finished", using mOggStream.offset/.end - never the raw AL source
		// state. So for streaming sounds we treat every unexpected stop as a recoverable
		// underrun unconditionally, and never let Sound::updateSound() run its own
		// finished/release logic in that case. Only when we ourselves already detected a
		// genuine end (eof && !mLoop) do we call our own stop(), which already sets
		// mManualStop = true beforehand - so the base-class guard `!mManualStop` correctly
		// skips its own duplicate handling in that case, and Sound::updateSound() staying
		// unconditional there is fine and intentional.
		//
		// FIX: only AL_STOPPED is an underrun, NOT AL_PAUSED. This used to test !isPlaying(), which is also
		// true for a sound paused on purpose (e.g. the level music while the menu is open). Every frame
		// the paused stream was taken for an underrun and restarted below via alSourcePlay - pause() had
		// no effect on any streamed sound.
		bool wasUnderrun = false;
		if (mStream && (mSource != AL_NONE) && isStopped() && !mManualStop)
		{
			wasUnderrun = true;
		}

		// Skip the base class's "treat AL_STOPPED as finished" logic this frame
		// if this was an underrun -- we are about to resume playback below, not
		// release the source. Still call _update() so position/orientation stay current.
		if (!wasUnderrun)
		{
			Sound::updateSound();
		}
		else
		{
			_update();
		}

		bool eof = false;

		if (mStream && (mSource != AL_NONE) && (isPlaying() || wasUnderrun))
		{
			// Update the stream
			int processed;

			alGetSourcei(mSource, AL_BUFFERS_PROCESSED, &processed);
			CheckError(alGetError(), "Failed to get source");

			while (processed--)
			{
				ALuint buffer;

				alSourceUnqueueBuffers(mSource, 1, &buffer);
				CheckError(alGetError(), "Failed to unqueue buffers");

				bool chunkEof = false;
				Buffer data = bufferData(&mOggStream, mBufferSize, &chunkEof);

				if (!eof)
				{
					if (!data.empty())
					{
						alBufferData(buffer, mFormat, &data[0], static_cast<Size>(data.size()), mFreq);
					}
				}

				// FIX: real root cause of the loop never restarting. This used to be
				// `eof = (mOggStream.offset == mOggStream.end);` - comparing raw
				// libvorbisfile struct fields that never reliably reflected true
				// end-of-stream with our custom DataStreamPtr-backed callbacks. Now
				// driven directly by ov_read()'s own return value (0 == genuinely no
				// more data), captured in bufferData() above.
				eof = chunkEof;

				alSourceQueueBuffers(mSource, 1, &buffer);
				CheckError(alGetError(), "Failed to queue buffers");

				// FIX: this must run for the REAL playback stream (mOggStream)
				// regardless of whether spectrum analysis is active. It used to be
				// gated behind `!mSpectrumParameter`, deferring looping entirely to
				// the separate, wall-clock-paced spectrum stream below - which drifts
				// out of sync with actual playback whenever pitch/speed != 1.0 (AL_PITCH
				// affects real playback speed but not the spectrum timing model), so the
				// real stream could sit finished for a long time (or effectively forever)
				// before the spectrum side ever noticed and restarted it.
				if (eof)
				{
					if (mLoop)
					{
						eof = false;
						ov_time_seek(&mOggStream, 0);
						if (mLoopedCallback)
							mLoopedCallback->execute(static_cast<Sound*>(this));
					}
					else
					{
						stop();
						if (mFinishedCallback)
							mFinishedCallback->execute(static_cast<Sound*>(this));
					}
				}
			}

			// If this was an underrun (not genuine end-of-stream), explicitly
			// restart the source now that fresh data has been queued. Without
			// this, the source stays AL_STOPPED even though buffers are full.
			if (wasUnderrun && !eof)
			{
				alSourcePlay(mSource);
				CheckError(alGetError(), "Failed to resume sound after buffer underrun");
			}

			// FIX: the analysis used to run only with a spectrum callback, i.e. only if the SimpleSoundComponent had an
			// 'OnSpectrumAnalysisFunctionName'. Polling the results (getSpectrumAreaIntensity, isSpectrumArea, e.g. from another
			// game object's script) after enableSpectrumAnalysis therefore always got 0. The analysis now runs whenever it is
			// enabled, the callback stays optional (see analyseSpectrum).
			if (nullptr != mSpectrumParameter && nullptr != mAudioProcessor && mSpectrumProcessingSize > 0)
			{
				const unsigned int arraySize = mSpectrumProcessingSize * 2;

				if (mFirstTimeReady)
				{
					if (mSpectrumSoundStream.isNull())
					{
						stop();
						return true;
					}

					// FIX: ov_time_seek takes SECONDS. It got a byte count (e.g. 43008), returned OV_EINVAL and did not seek at all.
					// Start the analysis at the audible position and restart its clock, so the time between
					// enableSpectrumAnalysis and play() is not replayed as backlog.
					const Ogre::Real audibleOffset = this->getSecondOffset();
					ov_time_seek(&mSpectrumOggStream, audibleOffset > 0.0f ? static_cast<double>(audibleOffset) : 0.0);
					mLastTime = mTimer.getMilliseconds();
					mRenderDelta = 0;
					mFractionSum = 0.0f;
					mFirstTimeReady = false;
				}

				const Ogre::Real sumSamplingsPerSec = static_cast<Ogre::Real>(mBufferSize * 4.0f);
				const Ogre::Real samplesCount = sumSamplingsPerSec / static_cast<Ogre::Real>(arraySize * mChannels);
				Ogre::Real realTargetDeltaMS = (1.0f / samplesCount) * 1000.0f;
				mTargetDeltaMS = static_cast<unsigned int>(realTargetDeltaMS);

				Ogre::Real fraction;
				Ogre::Real intPart;
				fraction = modf(realTargetDeltaMS, &intPart);
				mFractionSum += fraction;

				if (mFractionSum >= 1.0f)
				{
					mTargetDeltaMS += 1;
					mFractionSum -= 1.0f;
				}

				unsigned long curtime = mTimer.getMilliseconds();
				int timediff = static_cast<int>(curtime - mLastTime);
				if (timediff < 0)
					timediff = 0;

				mTotalElapsedTime += static_cast<Ogre::Real>(timediff) * 0.001f;
				mCurrentSpectrumPos = mTotalElapsedTime;
				mLastTime = curtime;

				mRenderDelta += timediff;

				if (mTargetDeltaMS > 0 && mRenderDelta >= mTargetDeltaMS)
				{
					// FIX: consume ALL due chunks. Only one chunk per frame let the analysis fall behind the music below ~43 fps.
					// After a long hitch the analysis is resynced to the audible position instead.
					unsigned int dueChunks = mRenderDelta / mTargetDeltaMS;
					mRenderDelta -= dueChunks * mTargetDeltaMS;
					if (dueChunks > 16)
					{
						dueChunks = 1;
						mFirstTimeReady = true;
					}

					// FIX: raw interleaved 16 bit PCM. analyseSpectrum decodes the samples and downmixes the channels.
					// The old code averaged single BYTES (low and high byte of the same sample) here.
					mData = bufferDataSpectrum(&mSpectrumOggStream, static_cast<int>(dueChunks * arraySize * mChannels));

					mDataRead += mData.size();

					bool spectrumEof = (mSpectrumOggStream.offset == mSpectrumOggStream.end);

					if (!spectrumEof && !mData.empty())
					{
						this->analyseSpectrum(arraySize, mData);
					}
					else
					{
						// FIX: looping/stopping the REAL playback stream (mOggStream) and
						// firing mLoopedCallback/mFinishedCallback is now exclusively owned
						// by the eof-handling block above, which runs unconditionally for
						// every OggSound. Duplicating that here (as before) caused a second,
						// independently-timed ov_time_seek(&mOggStream, 0) and a second
						// callback firing, drifting further out of sync the longer playback
						// ran at pitch/speed != 1.0. This branch now ONLY resets state that
						// belongs to the separate analysis stream (mSpectrumOggStream) and
						// its own timing bookkeeping.
						if (mLoop)
						{
							spectrumEof = false;
							mFirstTimeReady = true;

							if (nullptr != mAudioProcessor)
							{
								mAudioProcessor->setProcessingSize(this->getSpectrumProcessingSize() * 2);
							}

							unsigned long loopResetTime = mTimer.getMilliseconds();
							ov_time_seek(&mSpectrumOggStream, 0);

							unsigned long timeSinceLastUpdate = loopResetTime - mLastTime;
							mTotalElapsedTime += static_cast<Ogre::Real>(timeSinceLastUpdate) * 0.001f;

							mCurrentSpectrumPos = 0;
							mLastTime = loopResetTime;
							mRenderDelta = 0;
						}
						// else: nothing to do here - the real stream's stop() and
						// mFinishedCallback were already handled above when mOggStream
						// itself reached eof. Analysis simply stops producing new frames
						// once spectrumEof stays true.
					}
				}
			}
		}

		return !eof;
	}

	// FIX (real root cause of loop never restarting): added an optional outEof
	// parameter that reports TRUE end-of-stream based on ov_read()'s own return
	// value (0 == genuinely no more data, per libvorbisfile's documented
	// contract) instead of the caller comparing mOggStream.offset/.end - which,
	// with our custom Ogre::DataStreamPtr-backed callbacks, never reliably
	// signalled real EOF, so OggSound::updateSound()'s loop/stop branch never
	// fired at all. Without this, once the real audio ran out, the last-filled
	// buffer just kept getting silently re-queued unchanged forever (repeating
	// the tail of the track), while the underrun-recovery path kept "resuming"
	// a source that had nothing new to play.
	Buffer OggSound::bufferData(OggVorbis_File* oggVorbisFile, int size, bool* outEof)
	{
		Buffer buffer;
		char* data = new char[mBufferSize];
		int section, sizeRead = 0;

		if (nullptr != outEof)
		{
			*outEof = false;
		}

		if (size == 0)
		{
			// Read the rest of the file
			do
			{
				sizeRead = ov_read(oggVorbisFile, data, mBufferSize, 0, 2, 1, &section);
				if (sizeRead > 0)
				{
					buffer.insert(buffer.end(), data, data + sizeRead);
				}
			} while (sizeRead > 0);

			if (nullptr != outEof && sizeRead == 0)
			{
				*outEof = true;
			}
		}
		else
		{
			// Read only what was asked for
			while (buffer.size() < size)
			{
				sizeRead = ov_read(oggVorbisFile, data, mBufferSize, 0, 2, 1, &section);
				if (sizeRead == 0)
				{
					if (nullptr != outEof)
					{
						*outEof = true;
					}
					break;
				}
				if (sizeRead < 0)
				{
					// Negative = recoverable stream error (e.g. OV_HOLE), not a
					// real end-of-stream - stop filling this cycle but do NOT
					// report eof, so the caller tries again next update.
					break;
				}
				buffer.insert(buffer.end(), data, data + sizeRead);
			}
		}

		delete[] data;
		return buffer;
	}

	Buffer OggSound::bufferDataSpectrum(OggVorbis_File* oggVorbisFile, int size)
	{
		Buffer buffer;
		if (size <= 0)
		{
			return buffer;
		}

		buffer.reserve(size);
		std::vector<char> data(size);
		int section = 0;

		while (static_cast<int>(buffer.size()) < size)
		{
			// FIX: request only what is still missing. The old code requested 'size' each time and could read up to
			// twice as much, so the analysis drifted ahead of the music.
			const long sizeRead = ov_read(oggVorbisFile, data.data(), size - static_cast<int>(buffer.size()), 0, 2, 1, &section);
			if (sizeRead <= 0)
			{
				// 0 = end of stream, < 0 = stream error
				break;
			}
			buffer.insert(buffer.end(), data.data(), data.data() + sizeRead);
		}

		return buffer;
	}
} // Namespace