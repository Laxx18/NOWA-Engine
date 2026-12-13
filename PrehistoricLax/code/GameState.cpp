#include "NOWAPrecompiled.h"
#include "GameState.h"

#include <fstream>
#include <random>

namespace
{
	// A random piece of a LEVEL_MUSIC list. With 'except' (the piece that just ended) another one than that, so no piece plays twice in a row.
	size_t randomPlaylistIndex(size_t count, size_t except)
	{
		static std::mt19937 generator(std::random_device{}());
		if (count <= 1)
		{
			return 0;
		}
		if (except >= count)
		{
			return std::uniform_int_distribution<size_t>(0, count - 1)(generator);
		}
		// One of the other count - 1 pieces
		size_t index = std::uniform_int_distribution<size_t>(0, count - 2)(generator);
		if (index >= except)
		{
			index++;
		}
		return index;
	}
}

namespace
{
	Ogre::String getEffectSettingsFilePathName(void)
	{
		return NOWA::Core::getSingletonPtr()->getSaveFilePathName("EffectSettings", ".cfg");
	}

	// Seconds for the fade in of a new music and the fade out of the old one, so a change of the music is a cross fade
	const Ogre::Real LEVEL_MUSIC_FADE_TIME = 2.0f;
	// If LEVEL_MUSIC is still not available after that many seconds after a scene load, it is given up (missing in init.lua)
	const Ogre::Real LEVEL_MUSIC_PENDING_MAX_TIME = 5.0f;
	// The next piece of a music list comes in quickly, the old one has already ended
	const Ogre::Real LEVEL_MUSIC_NEXT_FADE_TIME = 0.3f;
	// The end of a piece is only checked after it played that long (the stream needs a few frames to start)
	const Ogre::Real LEVEL_MUSIC_MIN_PLAY_TIME = 1.0f;

	// Level pictures (F3, see GameState::createLevelMapScreenshots): pixels per meter of the three sizes, longest side at most
	const Ogre::Real LEVEL_MAP_PIXELS_PER_METER[] = { 8.0f, 16.0f, 32.0f };
	const unsigned int LEVEL_MAP_MAX_SIZE = 8192u;

	// Lua: getLevelMusic()
	OgreAL::Sound* getLevelMusicForLua(void)
	{
		GameState* gameState = dynamic_cast<GameState*>(NOWA::AppStateManager::getSingletonPtr()->findByName("GameState"));
		if (nullptr == gameState)
		{
			return nullptr;
		}
		return gameState->getLevelMusic();
	}
}

GameState::GameState()
	: NOWA::AppState(),
	levelMusic(nullptr),
	outgoingLevelMusic(nullptr),
	levelMusicPending(false),
	levelMusicPendingTime(0.0f),
	levelMusicPausedByMenu(false),
	levelMusicCounter(0),
	levelMusicPlaylistIndex(0),
	levelMusicPlayTime(0.0f),
	leftTriggerAxis(-1),
	rightTriggerAxis(-1),
	leftTriggerButtonDown(false),
	rightTriggerButtonDown(false),
	consoleComboDown(false),
	levelMapScreenshotRequested(false)
{
	// Do not initialize here anything! Do it in the 'start' function, because due to performance reasons, an AppState will not be destroyed when changed to another one.
}

void GameState::enter(void)
{
	// The intro (Prehistory -> Level1Sector -> EvilMagic) runs in its own app states. EvilMagic hands over to the GameState at the end,
	// so the GameState starts with the first level. A save game is loaded from there via loadGameOnStart in MainGameObject.lua.
	this->currentSceneName = "PrehistoricLax/Level1/Level1.scene";

	// A save game chosen in the load menu: prepareGameStart in init.lua has already read it and handed over the scene of its save point.
	// The GameState starts directly there. Before, Level1 was always loaded first and loadGameOnStart changed the scene from there:
	// two scene loads, and the Level1 music faded into the music of the save point.
	Ogre::String startLocationName;
	NOWA::Variant* startSceneValue = NOWA::AppStateManager::getSingletonPtr()->getGlobalValue("StartScene");
	if (nullptr != startSceneValue && false == startSceneValue->getString().empty())
	{
		const Ogre::String startSceneName = startSceneValue->getString();
		this->currentSceneName = "PrehistoricLax/" + startSceneName + "/" + startSceneName + ".scene";

		NOWA::Variant* startLocationValue = NOWA::AppStateManager::getSingletonPtr()->getGlobalValue("StartLocation");
		if (nullptr != startLocationValue)
		{
			startLocationName = startLocationValue->getString();
		}

		// Only for this one start: a later enter (e.g. a new game from the menu) begins with Level1 again
		NOWA::AppStateManager::getSingletonPtr()->setGlobalStringValue("StartScene", "");
		NOWA::AppStateManager::getSingletonPtr()->setGlobalStringValue("StartLocation", "");

		Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[GameState] Save game start: scene '" + startSceneName + "' at '" + startLocationName + "'.");
	}

	this->levelMusic = nullptr;
	this->outgoingLevelMusic = nullptr;
	this->levelMusicFileName.clear();
	this->levelMusicPending = false;
	this->levelMusicPendingTime = 0.0f;
	this->levelMusicPausedByMenu = false;
	this->leftTriggerAxis = -1;
	this->rightTriggerAxis = -1;
	this->leftTriggerButtonDown = false;
	this->rightTriggerButtonDown = false;
	this->consoleComboDown = false;

	NOWA::AppState::enter();

	// The GameProgressModule exists only after AppState::enter. The scene is parsed later (loadScene runs as a delay process),
	// then the PlayerStartComponent of the save point picks up the requested location, like after changeScene in loadGame.
	if (false == startLocationName.empty())
	{
		NOWA::GameProgressModule* gameProgressModule = NOWA::AppStateManager::getSingletonPtr()->getGameProgressModule("GameState");
		if (nullptr != gameProgressModule)
		{
			gameProgressModule->setRequestedTargetLocationName(startLocationName);
		}
	}

	NOWA::FaderProcess::showBlackScreenImmediate();
}

void GameState::start(const NOWA::SceneParameter& sceneParameter)
{
	// Scene loaded finished. Get scene manager, camera, ogrenewt etc. from scene parameter here for custom functionality
	// and are handed back here via sceneParameter - do not create them again.
	this->sceneManager = sceneParameter.sceneManager;
	this->camera = sceneParameter.mainCamera;

	// Every level: HDR as set in the configuration menu
	this->applyEffectSettings();

	this->registerLuaFunctions();

	// The music of this scene from LEVEL_MUSIC in init.lua. Same music as before: it just goes on. If init.lua has not run yet, update tries again.
	this->levelMusicPendingTime = 0.0f;
	this->levelMusicPending = false == this->resolveLevelMusic();

	NOWA::ProcessManager::getInstance()->attachProcess(NOWA::ProcessPtr(new NOWA::FaderProcess(NOWA::FaderProcess::FadeOperation::FADE_IN, 2.0f, NOWA::Interpolator::EaseInCubic)));
}

void GameState::beforeSceneLoaded(void)
{
	NOWA::FaderProcess::showBlackScreenImmediate();
}

void GameState::exit(void)
{
	// Attention: The menu sets OgreALModule:setContinue(true), then AppState::exit does not destroy any sound. So the level music is destroyed here itself.
	this->destroyLevelMusic();

	NOWA::AppState::exit();
}

bool GameState::pause(void)
{
	bool success = NOWA::AppState::pause();

	// The menu is on top now: The level music pauses and goes on at the same position, when the game is continued.
	// Attention: The menu sets OgreALModule:setContinue(true), then the generic pause in AppState::pause does not pause any sound. So the level music is paused here itself.
	// If AppState::pause has already paused it, it is not playing here anymore and the generic resume does the rest.
	this->levelMusicPausedByMenu = false;

	// A music, which is still fading out, is not needed anymore
	this->destroyOutgoingLevelMusic();

	if (nullptr != this->levelMusic && true == this->levelMusic->isPlaying())
	{
		this->levelMusic->pause();
		this->levelMusicPausedByMenu = true;
	}

	return success;
}

void GameState::resume(void)
{
	NOWA::AppState::resume();

	// The music volume might have been changed in the configuration menu meanwhile
	this->applyLevelMusicVolume();

	if (true == this->levelMusicPausedByMenu)
	{
		this->levelMusicPausedByMenu = false;

		if (nullptr != this->levelMusic && true == this->levelMusic->isPaused())
		{
			this->levelMusic->play();
		}
	}

	// The effects might have been switched in the configuration menu meanwhile
	this->applyEffectSettings();
}

void GameState::loadEffectSettings(bool& outHdr, bool& outDynamicCamera)
{
	// Defaults
	outHdr = true;
	outDynamicCamera = true;

	Ogre::String filePathName = getEffectSettingsFilePathName();
	if (true == filePathName.empty())
	{
		return;
	}

	std::ifstream file(filePathName.c_str());
	if (false == file.good())
	{
		return;
	}

	// Format: one "Name=0/1" per line. An old "SSAO=" line (SSAO has been removed) is ignored.
	Ogre::String line;
	while (std::getline(file, line))
	{
		Ogre::StringUtil::trim(line);
		size_t separatorPos = line.find('=');
		if (Ogre::String::npos == separatorPos)
		{
			continue;
		}

		Ogre::String name = line.substr(0, separatorPos);
		Ogre::String value = line.substr(separatorPos + 1);
		Ogre::StringUtil::trim(name);
		Ogre::StringUtil::trim(value);

		bool enabled = ("1" == value || "true" == value);
		if ("HDR" == name)
		{
			outHdr = enabled;
		}
		// "Dynamic" or "2.5D", anything unknown stays at the default "Dynamic"
		else if ("CameraMode" == name)
		{
			outDynamicCamera = ("2.5D" != value);
		}
	}
}

void GameState::saveEffectSettings(bool hdr, bool dynamicCamera)
{
	Ogre::String filePathName = getEffectSettingsFilePathName();
	if (true == filePathName.empty())
	{
		Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameState] saveEffectSettings: No save folder, effect settings not saved.");
		return;
	}

	std::ofstream file(filePathName.c_str(), std::ios::out | std::ios::trunc);
	if (false == file.good())
	{
		Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameState] saveEffectSettings: Could not write: " + filePathName);
		return;
	}

	file << "HDR=" << (true == hdr ? "1" : "0") << "\n";
	file << "CameraMode=" << (true == dynamicCamera ? "Dynamic" : "2.5D") << "\n";
}

void GameState::applyEffectSettings(void)
{
	if (nullptr == this->gameObjectController)
	{
		return;
	}

	bool hdr = true;
	bool dynamicCamera = true;
	GameState::loadEffectSettings(hdr, dynamicCamera);

	// Camera mode: "Dynamic" = orthographic morph at the left / right edge of a level, "2.5D" = always perspective. The 2D the player switches on
	// with the CAMERA_MODE key (setForcedOrthographic, PrehistoricLax.lua) is independent of it and works in both modes.
	// Attention: before the "GameCamera" check below, the follow behavior sits on the player, not on the camera.
	std::vector<NOWA::GameObjectPtr> followGameObjects = this->gameObjectController->getGameObjectsFromComponent(NOWA::CameraBehaviorFollow2DComponent::getStaticClassName());
	for (const auto& followGameObject : followGameObjects)
	{
		auto followCompPtr = NOWA::makeStrongPtr(followGameObject->getComponent<NOWA::CameraBehaviorFollow2DComponent>());
		if (nullptr != followCompPtr && dynamicCamera != followCompPtr->getEdgeOrthographic())
		{
			followCompPtr->setEdgeOrthographic(dynamicCamera);
		}
	}

	NOWA::GameObjectPtr cameraGameObject = this->gameObjectController->getGameObjectFromName("GameCamera");
	if (nullptr == cameraGameObject)
	{
		return;
	}

	// Attention: The component lives in a plugin, so it is found by class name and switched via the virtual GameObjectComponent::setActivated.
	// setActivated does nothing, if the state does not change, so the workspace is only rebuilt, when something really changed.
	NOWA::GameObjectComponents* components = cameraGameObject->getComponents();
	for (auto it = components->cbegin(); it != components->cend(); ++it)
	{
		NOWA::GameObjectCompPtr component = std::get<NOWA::COMPONENT>(*it);
		if (nullptr == component)
		{
			continue;
		}

		Ogre::String className = component->getClassName();
		if ("HdrEffectComponent" == className)
		{
			component->setActivated(hdr);
		}
	}

	Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameState] Effect settings applied: HDR " + Ogre::StringConverter::toString(hdr) + ", camera mode " + (true == dynamicCamera ? "Dynamic" : "2.5D"));
}

void GameState::openMenu(void)
{
	// E.g. while the intro is running, the menu must not be opened
	if (true == this->isMenuLocked())
	{
		Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameState] openMenu: Menu is locked (MenuLocked), not opened.");
		return;
	}

	MyGUI::PointerManager::getInstancePtr()->setVisible(true);
	NOWA::AppState* menuState = this->findByName("MenuState");
	if (nullptr != menuState)
	{
		this->pushAppState(menuState);
	}
}

bool GameState::isMenuLocked(void)
{
	if (nullptr == this->gameProgressModule)
	{
		return false;
	}

	// Set by Lua: AppStateManager:getGameProgressModule():setGlobalNumberValue("MenuLocked", 1), and 0 again in disconnect
	NOWA::Variant* menuLocked = this->gameProgressModule->getGlobalValue("MenuLocked");
	return nullptr != menuLocked && menuLocked->getReal() > 0.0f;
}

OgreAL::Sound* GameState::getLevelMusic(void) const
{
	return this->levelMusic;
}

void GameState::registerLuaFunctions(void)
{
	lua_State* lua = NOWA::LuaScriptApi::getInstance()->getLua();
	if (nullptr == lua)
	{
		return;
	}

	// Only once per Lua state: luabind::def does not replace an existing function, it adds another overload. After some scene loads
	// the call became ambiguous ("Ambiguous, candidates: Sound* getLevelMusic()" in SavePoint.lua). A new Lua state has no such global yet.
	lua_getglobal(lua, "getLevelMusic");
	const bool alreadyRegistered = (false == lua_isnil(lua, -1));
	lua_pop(lua, 1);
	if (true == alreadyRegistered)
	{
		return;
	}

	luabind::module(lua)
		[
			luabind::def("getLevelMusic", &getLevelMusicForLua)
		];
}

bool GameState::readLevelMusicPlaylist(const Ogre::String& sceneName, std::vector<Ogre::String>& outPlaylist)
{
	outPlaylist.clear();

	lua_State* lua = NOWA::LuaScriptApi::getInstance()->getLua();
	if (nullptr == lua)
	{
		return false;
	}

	// Attention: Always check is_valid before luabind::type, an unassigned object has no interpreter
	luabind::object levelMusicTable = luabind::globals(lua)["LEVEL_MUSIC"];
	if (false == levelMusicTable.is_valid() || LUA_TTABLE != luabind::type(levelMusicTable))
	{
		return false;
	}

	luabind::object entry = levelMusicTable[sceneName];
	if (false == entry.is_valid())
	{
		return true;
	}

	// One file name
	if (LUA_TSTRING == luabind::type(entry))
	{
		outPlaylist.emplace_back(luabind::object_cast<Ogre::String>(entry));
		return true;
	}

	// A list of file names, played in this order
	if (LUA_TTABLE == luabind::type(entry))
	{
		for (int i = 1; ; i++)
		{
			luabind::object fileName = entry[i];
			if (false == fileName.is_valid() || LUA_TSTRING != luabind::type(fileName))
			{
				break;
			}
			outPlaylist.emplace_back(luabind::object_cast<Ogre::String>(fileName));
		}
	}
	return true;
}

bool GameState::resolveLevelMusic(void)
{
	const Ogre::String sceneName = NOWA::Core::getSingletonPtr()->getSceneName();

	std::vector<Ogre::String> playlist;
	if (false == this->readLevelMusicPlaylist(sceneName, playlist))
	{
		return false;
	}

	if (true == playlist.empty())
	{
		// No entry: silence in this scene
		if (nullptr != this->levelMusic)
		{
			Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[GameState] Level music: Scene '" + sceneName + "' has no entry in LEVEL_MUSIC, music '" + this->levelMusicFileName + "' fades out.");
			this->fadeOutLevelMusic();
		}
		this->levelMusicPlaylist.clear();
		this->levelMusicPlaylistIndex = 0;
		return true;
	}

	// The music that plays right now is in the list of this scene too: it just goes on, and the list goes on from there
	if (nullptr != this->levelMusic)
	{
		for (size_t i = 0; i < playlist.size(); i++)
		{
			if (playlist[i] == this->levelMusicFileName)
			{
				Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[GameState] Level music: Scene '" + sceneName + "' continues music '" + this->levelMusicFileName + "'.");
				this->levelMusicPlaylist = playlist;
				this->levelMusicPlaylistIndex = i;
				// One piece loops, a piece of a list plays to its end and the next one follows
				this->levelMusic->setLoop(1 == playlist.size());
				if (false == this->levelMusic->isPlaying() && false == this->levelMusic->isPaused())
				{
					this->applyLevelMusicVolume();
					this->levelMusic->play();
				}
				return true;
			}
		}
	}

	// Several pieces: a random one starts, see updateLevelMusic for the next one
	const size_t startIndex = randomPlaylistIndex(playlist.size(), playlist.size());

	Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[GameState] Level music: Scene '" + sceneName + "' changes music to '" + playlist[startIndex] + "'"
		+ (playlist.size() > 1 ? " (random out of a list of " + Ogre::StringConverter::toString(playlist.size()) + " pieces)." : "."));

	this->levelMusicPlaylist = playlist;
	this->levelMusicPlaylistIndex = startIndex;
	this->fadeOutLevelMusic();
	this->playLevelMusic(playlist[startIndex], 1 == playlist.size(), LEVEL_MUSIC_FADE_TIME);
	return true;
}

void GameState::updateLevelMusic(Ogre::Real dt)
{
	if (true == this->levelMusicPending)
	{
		this->levelMusicPendingTime += dt;
		if (true == this->resolveLevelMusic())
		{
			this->levelMusicPending = false;
		}
		else if (this->levelMusicPendingTime > LEVEL_MUSIC_PENDING_MAX_TIME)
		{
			this->levelMusicPending = false;
			Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameState] Level music: No table LEVEL_MUSIC in init.lua found, no music is played.");
		}
	}

	// A list of music (LEVEL_MUSIC): when a piece has ended, a random other one of the list follows. Not while the menu has paused it.
	if (nullptr != this->levelMusic && this->levelMusicPlaylist.size() > 1 && false == this->levelMusicPausedByMenu)
	{
		this->levelMusicPlayTime += dt;
		if (this->levelMusicPlayTime > LEVEL_MUSIC_MIN_PLAY_TIME && false == this->levelMusic->isPlaying() && false == this->levelMusic->isPaused())
		{
			this->levelMusicPlaylistIndex = randomPlaylistIndex(this->levelMusicPlaylist.size(), this->levelMusicPlaylistIndex);
			const Ogre::String& nextFileName = this->levelMusicPlaylist[this->levelMusicPlaylistIndex];
			Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[GameState] Level music: '" + this->levelMusicFileName + "' has ended, next: '" + nextFileName + "'.");

			// The ended piece is destroyed as soon as possible (fadeOutLevelMusic just stops it, it does not play anymore)
			this->fadeOutLevelMusic();
			this->playLevelMusic(nextFileName, false, LEVEL_MUSIC_NEXT_FADE_TIME);
		}
	}

	// The fade out stops the sound, when it is done, see OgreAL::Sound::_updateFading
	if (nullptr != this->outgoingLevelMusic && false == this->outgoingLevelMusic->isPlaying() && false == this->outgoingLevelMusic->isPaused())
	{
		this->destroyOutgoingLevelMusic();
	}
}

void GameState::playLevelMusic(const Ogre::String& fileName, bool loop, Ogre::Real fadeInTime)
{
	this->levelMusicCounter++;
	const Ogre::String soundName = "LevelMusic_" + Ogre::StringConverter::toString(this->levelMusicCounter) + "_" + fileName;

	// Streamed. Looped, if it is the only piece of the scene, a piece of a list plays once.
	OgreAL::Sound* sound = NOWA::OgreALModule::getInstance()->createSound(this->sceneManager, soundName, fileName, loop, true);
	if (nullptr == sound)
	{
		Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameState] Level music: Could not create music: " + fileName);
		return;
	}

	// Not a 3D sound: always at the listener with full volume
	sound->setRelativeToListener(true);
	sound->setPosition(Ogre::Vector3::ZERO);

	this->levelMusic = sound;
	this->levelMusicFileName = fileName;
	this->levelMusicPlayTime = 0.0f;

	this->levelMusic->setMaxGain(static_cast<Ogre::Real>(NOWA::OgreALModule::getInstance()->getMusicVolume()) * 0.01f);
	// Attention: fadeIn does not play the sound, it only sets the gain to the min gain and ramps it up, so first fadeIn, then play
	this->levelMusic->fadeIn(fadeInTime);
	this->levelMusic->play();
}

void GameState::fadeOutLevelMusic(void)
{
	if (nullptr == this->levelMusic)
	{
		return;
	}

	// Only one music fades out at a time
	this->destroyOutgoingLevelMusic();

	// fadeOut does nothing, if the sound does not play, e.g. paused or already at the min gain
	if (false == this->levelMusic->fadeOut(LEVEL_MUSIC_FADE_TIME))
	{
		this->levelMusic->stop();
	}

	this->outgoingLevelMusic = this->levelMusic;
	this->levelMusic = nullptr;
	this->levelMusicFileName.clear();
}

void GameState::destroyOutgoingLevelMusic(void)
{
	if (nullptr == this->outgoingLevelMusic)
	{
		return;
	}

	// The sound manager may already be gone, then there is nothing left to destroy
	if (nullptr != OgreAL::SoundManager::getSingletonPtr())
	{
		NOWA::OgreALModule::getInstance()->deleteSound(this->sceneManager, this->outgoingLevelMusic);
	}
	this->outgoingLevelMusic = nullptr;
}

void GameState::destroyLevelMusic(void)
{
	this->destroyOutgoingLevelMusic();

	if (nullptr != this->levelMusic)
	{
		if (nullptr != OgreAL::SoundManager::getSingletonPtr())
		{
			NOWA::OgreALModule::getInstance()->deleteSound(this->sceneManager, this->levelMusic);
		}
		this->levelMusic = nullptr;
	}

	this->levelMusicFileName.clear();
	this->levelMusicPlaylist.clear();
	this->levelMusicPlaylistIndex = 0;
	this->levelMusicPending = false;
	this->levelMusicPausedByMenu = false;
}

void GameState::applyLevelMusicVolume(void)
{
	if (nullptr == this->levelMusic)
	{
		return;
	}

	const Ogre::Real gain = static_cast<Ogre::Real>(NOWA::OgreALModule::getInstance()->getMusicVolume()) * 0.01f;
	this->levelMusic->setMaxGain(gain);
	// Do not snap the gain, while it fades in, else the fade would be cut short
	if (false == this->levelMusic->isFading())
	{
		this->levelMusic->setGain(gain);
	}
}

void GameState::notifyMessageBoxEnd(MyGUI::Message* _sender, MyGUI::MessageBoxStyle _result)
{
	if (_result == MyGUI::MessageBoxStyle::Yes)
	{
		this->bQuit = true;
	}
	else
	{
		this->canUpdate = true;
	}
}

void GameState::update(Ogre::Real dt)
{
	NOWA::AppState::update(dt);

	this->updateLevelMusic(dt);

	if (true == this->levelMapScreenshotRequested)
	{
		this->levelMapScreenshotRequested = false;
		this->createLevelMapScreenshots();
	}
}

void GameState::createLevelMapScreenshots(void)
{
	if (nullptr == this->gameObjectController)
	{
		return;
	}

	// The level name, e.g. "Level3" (without folder and ending)
	Ogre::String levelName = NOWA::AppStateManager::getSingletonPtr()->getGameProgressModule()->getCurrentSceneName();
	const size_t slash = levelName.find_last_of("/\\");
	if (Ogre::String::npos != slash)
	{
		levelName = levelName.substr(slash + 1);
	}
	const size_t dot = levelName.find_last_of('.');
	if (Ogre::String::npos != dot)
	{
		levelName = levelName.substr(0, dot);
	}
	if (true == levelName.empty())
	{
		levelName = "Level";
	}

	// The rectangle of the level: the ProceduralPlatformBoundaryComponent spans x 0 .. Boundary Width, y 0 .. Boundary Height from its game object.
	// It lives in a plugin, so it is found by class name and read via its attributes.
	bool foundBoundary = false;
	Ogre::Vector2 worldMin(Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY);
	Ogre::Vector2 worldMax(Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY);

	std::vector<NOWA::GameObjectPtr> boundaryGameObjects = this->gameObjectController->getGameObjectsFromComponent("ProceduralPlatformBoundaryComponent");
	for (const auto& boundaryGameObject : boundaryGameObjects)
	{
		NOWA::GameObjectComponents* components = boundaryGameObject->getComponents();
		for (auto it = components->cbegin(); it != components->cend(); ++it)
		{
			NOWA::GameObjectCompPtr component = std::get<NOWA::COMPONENT>(*it);
			if (nullptr == component || "ProceduralPlatformBoundaryComponent" != component->getClassName())
			{
				continue;
			}

			NOWA::Variant* widthAttribute = component->getAttribute("Boundary Width");
			NOWA::Variant* heightAttribute = component->getAttribute("Boundary Height");
			if (nullptr == widthAttribute || nullptr == heightAttribute)
			{
				continue;
			}

			const Ogre::Vector3 position = boundaryGameObject->getPosition();
			worldMin.x = std::min(worldMin.x, position.x);
			worldMin.y = std::min(worldMin.y, position.y);
			worldMax.x = std::max(worldMax.x, position.x + widthAttribute->getReal());
			worldMax.y = std::max(worldMax.y, position.y + heightAttribute->getReal());
			foundBoundary = true;
		}
	}

	if (false == foundBoundary)
	{
		Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameState] Level pictures: no ProceduralPlatformBoundaryComponent in level '" + levelName + "', nothing written.");
		return;
	}

	NOWA::WorkspaceBaseComponent* workspaceComponent = NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->getPrimaryWorkspaceComponent();
	if (nullptr == workspaceComponent)
	{
		Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameState] Level pictures: no workspace, nothing written.");
		return;
	}

	// The player (with his speech bubble and everything attached to him) is not on the map
	std::vector<Ogre::SceneNode*> hiddenNodes;
	NOWA::GameObjectPtr player = this->gameObjectController->getGameObjectFromName("PrehistoricLax");
	if (nullptr != player)
	{
		hiddenNodes.push_back(player->getSceneNode());
	}

	const size_t sizeCount = sizeof(LEVEL_MAP_PIXELS_PER_METER) / sizeof(LEVEL_MAP_PIXELS_PER_METER[0]);
	for (size_t i = 0; i < sizeCount; ++i)
	{
		const Ogre::String filePathName = levelName + "_" + Ogre::StringConverter::toString(i) + ".png";
		workspaceComponent->createOrthographicScreenshot(filePathName, worldMin, worldMax, LEVEL_MAP_PIXELS_PER_METER[i], LEVEL_MAP_MAX_SIZE, hiddenNodes);
	}
}

void GameState::renderUpdate(Ogre::Real dt)
{
	this->processUnbufferedKeyInput(dt);
	this->processUnbufferedMouseInput(dt);

	NOWA::AppState::renderUpdate(dt);
}

bool GameState::keyPressed(const OIS::KeyEvent& keyEventRef)
{
	// Prevent scene manipulation, when user does something in GUI
	/*if (nullptr != MyGUI::InputManager::getInstance().getMouseFocusWidget())
	{
		return true;
	}*/
	if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
	{
		return true;
	}

	switch (keyEventRef.key)
	{
	case OIS::KC_ESCAPE:
	{
		this->openMenu();
		return true;
	}
	case OIS::KC_F3:
	{
		// Pictures of the whole level for the map, made in update (logic thread), see createLevelMapScreenshots
		this->levelMapScreenshotRequested = true;
		return true;
	}
	case OIS::KC_TAB:
	{
		if (GetAsyncKeyState(KF_ALTDOWN))
		{
			NOWA::Core::getSingletonPtr()->moveWindowToTaskbar();
		}
		return true;
	}
	}

	return true;
}

bool GameState::keyReleased(const OIS::KeyEvent& keyEventRef)
{
	if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
	{
		return true;
	}
	return true;
}

void GameState::processUnbufferedKeyInput(Ogre::Real dt)
{
	const auto& keyboard = NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard();

	if (keyboard->isKeyDown(OIS::KC_F4) && keyboard->isKeyDown(OIS::KC_LMENU))
	{
		bQuit = true;
		return;
	}

	if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
	{
		return;
	}
}

void GameState::processUnbufferedMouseInput(Ogre::Real dt)
{

}

bool GameState::mouseMoved(const OIS::MouseEvent& evt)
{
	return true;
}

bool GameState::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
	return true;
}

bool GameState::mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
	return true;
}

bool GameState::axisMoved(const OIS::JoyStickEvent& evt, int axis)
{
	// The console on the pad: LT and RT together, see updateConsoleCombo. XInput and Linux deliver the triggers as axis.
	NOWA::InputDeviceModule* inputDeviceModule = NOWA::InputDeviceCore::getSingletonPtr()->getInputDeviceModuleFromDeviceObject(evt.device);
	if (nullptr == inputDeviceModule || axis < 0 || axis >= static_cast<int>(evt.state.mAxes.size()))
	{
		return true;
	}

	const NOWA::InputDeviceModule::JoyStickButton axisButton = inputDeviceModule->translateRawAxis(axis, evt.state.mAxes[axis].abs);
	if (NOWA::InputDeviceModule::BUTTON_LT == axisButton)
	{
		this->leftTriggerAxis = axis;
	}
	else if (axis == this->leftTriggerAxis)
	{
		this->leftTriggerAxis = -1;
	}
	if (NOWA::InputDeviceModule::BUTTON_RT == axisButton)
	{
		this->rightTriggerAxis = axis;
	}
	else if (axis == this->rightTriggerAxis)
	{
		this->rightTriggerAxis = -1;
	}

	this->updateConsoleCombo();
	return true;
}

bool GameState::buttonPressed(const OIS::JoyStickEvent& evt, int button)
{
	NOWA::InputDeviceModule* inputDeviceModule = NOWA::InputDeviceCore::getSingletonPtr()->getInputDeviceModuleFromDeviceObject(evt.device);
	if (nullptr == inputDeviceModule)
	{
		return true;
	}

	const NOWA::InputDeviceModule::JoyStickButton logicalButton = inputDeviceModule->translateRawButton(button);

	// Pads that deliver the triggers as buttons. Checked before the console test below, so the console can be closed again with the same buttons.
	if (NOWA::InputDeviceModule::BUTTON_LT == logicalButton)
	{
		this->leftTriggerButtonDown = true;
	}
	else if (NOWA::InputDeviceModule::BUTTON_RT == logicalButton)
	{
		this->rightTriggerButtonDown = true;
	}
	if (true == this->updateConsoleCombo())
	{
		return true;
	}

	if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
	{
		return true;
	}

	// Start on the gamepad opens the menu, like Escape on the keyboard. The raw OIS index is translated by the layout of the pad
	// (Xbox, PlayStation, Linux number their buttons differently) and compared with what is mapped to START, so a remapping works too.
	if (logicalButton == inputDeviceModule->getMappedButton(NOWA::InputDeviceModule::START))
	{
		this->openMenu();
	}
	return true;
}

bool GameState::buttonReleased(const OIS::JoyStickEvent& evt, int button)
{
	NOWA::InputDeviceModule* inputDeviceModule = NOWA::InputDeviceCore::getSingletonPtr()->getInputDeviceModuleFromDeviceObject(evt.device);
	if (nullptr == inputDeviceModule)
	{
		return true;
	}

	const NOWA::InputDeviceModule::JoyStickButton logicalButton = inputDeviceModule->translateRawButton(button);
	if (NOWA::InputDeviceModule::BUTTON_LT == logicalButton)
	{
		this->leftTriggerButtonDown = false;
	}
	else if (NOWA::InputDeviceModule::BUTTON_RT == logicalButton)
	{
		this->rightTriggerButtonDown = false;
	}
	this->updateConsoleCombo();
	return true;
}

void GameState::toggleLuaConsole(void)
{
	// The console only exists, if it is enabled in the configuration (Console="true")
	if (nullptr != NOWA::LuaConsole::getSingletonPtr())
	{
		NOWA::LuaConsole::getSingletonPtr()->setVisible(false == NOWA::LuaConsole::getSingletonPtr()->isVisible());
	}
}

bool GameState::updateConsoleCombo(void)
{
	// Attention: the action CONSOLE (default LT) is not used any more. LT alone sneaks and zooms the map, so a single trigger opened the console
	// in the middle of the game.
	const bool leftDown = (-1 != this->leftTriggerAxis || true == this->leftTriggerButtonDown);
	const bool rightDown = (-1 != this->rightTriggerAxis || true == this->rightTriggerButtonDown);
	const bool comboDown = (true == leftDown && true == rightDown);
	const bool pressed = (true == comboDown && false == this->consoleComboDown);
	this->consoleComboDown = comboDown;

	if (true == pressed)
	{
		this->toggleLuaConsole();
	}
	return pressed;
}
