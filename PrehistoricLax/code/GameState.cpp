#include "NOWAPrecompiled.h"
#include "GameState.h"

#include <fstream>

namespace
{
	Ogre::String getEffectSettingsFilePathName(void)
	{
		return NOWA::Core::getSingletonPtr()->getSaveFilePathName("EffectSettings", ".cfg");
	}
}

GameState::GameState()
	: NOWA::AppState(),
	backgroundMusicPausedByMenu(false)
{
	// Do not initialize here anything! Do it in the 'start' function, because due to performance reasons, an AppState will not be destroyed when changed to another one.
}

void GameState::enter(void)
{
	// The intro (Prehistory -> Level1Sector -> EvilMagic) runs in its own app states. EvilMagic hands over to the GameState at the end,
	// so the GameState starts with the first level. A save game is loaded from there via loadGameOnStart in MainGameObject.lua.
	this->currentSceneName = "PrehistoricLax/Level1/Level1.scene";
	this->backgroundMusicPausedByMenu = false;

	NOWA::AppState::enter();

	NOWA::FaderProcess::showBlackScreenImmediate();
}

void GameState::start(const NOWA::SceneParameter& sceneParameter)
{
	// Scene loaded finished. Get scene manager, camera, ogrenewt etc. from scene parameter here for custom functionality
	// and are handed back here via sceneParameter - do not create them again.
	this->sceneManager = sceneParameter.sceneManager;
	this->camera = sceneParameter.mainCamera;

	// Every level: SSAO and HDR as set in the configuration menu
	this->applyEffectSettings();

	NOWA::ProcessManager::getInstance()->attachProcess(NOWA::ProcessPtr(new NOWA::FaderProcess(NOWA::FaderProcess::FadeOperation::FADE_IN, 2.0f, NOWA::Interpolator::EaseInCubic)));
}

void GameState::beforeSceneLoaded(void)
{
	NOWA::FaderProcess::showBlackScreenImmediate();
}

void GameState::exit(void)
{
	NOWA::AppState::exit();
}

bool GameState::pause(void)
{
	// Debug: Music state before the generic pause of all sounds
	this->logBackgroundMusic("pause() before AppState::pause");

	bool success = NOWA::AppState::pause();

	this->logBackgroundMusic("pause() after AppState::pause");

	// The menu is on top now: The background music of the level pauses and goes on at the same position, when the game is continued.
	// Note: AppState::pause pauses all playing sounds too. If it has already paused the music, it is not playing here anymore and its resume does the rest.
	this->backgroundMusicPausedByMenu = false;
	NOWA::SimpleSoundComponent* backgroundMusic = this->getBackgroundMusic();
	if (nullptr != backgroundMusic && nullptr != backgroundMusic->getSound() && true == backgroundMusic->getSound()->isPlaying())
	{
		backgroundMusic->getSound()->pause();
		this->backgroundMusicPausedByMenu = true;
	}

	this->logBackgroundMusic("pause() after own pause, pausedByMenu: " + Ogre::StringConverter::toString(this->backgroundMusicPausedByMenu));

	return success;
}

void GameState::resume(void)
{
	this->logBackgroundMusic("resume() before AppState::resume");

	NOWA::AppState::resume();

	this->logBackgroundMusic("resume() after AppState::resume, pausedByMenu: " + Ogre::StringConverter::toString(this->backgroundMusicPausedByMenu));

	if (true == this->backgroundMusicPausedByMenu)
	{
		this->backgroundMusicPausedByMenu = false;

		// Found again, the game object might be gone in the meantime
		NOWA::SimpleSoundComponent* backgroundMusic = this->getBackgroundMusic();
		if (nullptr != backgroundMusic && nullptr != backgroundMusic->getSound() && true == backgroundMusic->getSound()->isPaused())
		{
			backgroundMusic->getSound()->play();
		}
	}

	// The effects might have been switched in the configuration menu meanwhile
	this->applyEffectSettings();
}

void GameState::loadEffectSettings(bool& outSsao, bool& outHdr)
{
	// Defaults
	outSsao = false;
	outHdr = true;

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

	// Format: one "Name=0/1" per line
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
		if ("SSAO" == name)
		{
			outSsao = enabled;
		}
		else if ("HDR" == name)
		{
			outHdr = enabled;
		}
	}
}

void GameState::saveEffectSettings(bool ssao, bool hdr)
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

	file << "SSAO=" << (true == ssao ? "1" : "0") << "\n";
	file << "HDR=" << (true == hdr ? "1" : "0") << "\n";
}

void GameState::applyEffectSettings(void)
{
	if (nullptr == this->gameObjectController)
	{
		return;
	}

	NOWA::GameObjectPtr cameraGameObject = this->gameObjectController->getGameObjectFromName("GameCamera");
	if (nullptr == cameraGameObject)
	{
		return;
	}

	bool ssao = false;
	bool hdr = true;
	GameState::loadEffectSettings(ssao, hdr);

	// Attention: Both components live in plugins, so they are found by class name and switched via the virtual GameObjectComponent::setActivated.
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
		if ("SSAOComponent" == className)
		{
			component->setActivated(ssao);
		}
		else if ("HdrEffectComponent" == className)
		{
			component->setActivated(hdr);
		}
	}

	Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameState] Effect settings applied: SSAO " + Ogre::StringConverter::toString(ssao)
		+ ", HDR " + Ogre::StringConverter::toString(hdr));
}

void GameState::openMenu(void)
{
	// E.g. while the intro is running, the menu must not be opened
	if (true == this->isMenuLocked())
	{
		Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameState] openMenu: Menu is locked (MenuLocked), not opened.");
		return;
	}

	this->logBackgroundMusic("openMenu() before pushAppState");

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

void GameState::logBackgroundMusic(const Ogre::String& where)
{
	// Debug output to find out, why the background music keeps playing in the menu. Can be removed again, if it works.
	Ogre::String message = "[GameState] BackgroundMusic " + where + ": ";

	if (nullptr == this->gameObjectController)
	{
		Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, message + "no game object controller");
		return;
	}

	const auto gameObjects = this->gameObjectController->getGameObjectsFromTagName("Boundary");
	message += "Boundary game objects: " + Ogre::StringConverter::toString(gameObjects.size());
	message += ", OgreALModule continued: " + Ogre::StringConverter::toString(NOWA::OgreALModule::getInstance()->getIsContinued());
	message += ", own scene manager: " + Ogre::String(nullptr != this->sceneManager ? this->sceneManager->getName() : "null");

	NOWA::SimpleSoundComponent* backgroundMusic = this->getBackgroundMusic();
	if (nullptr == backgroundMusic)
	{
		message += ", no SimpleSoundComponent 'BackgroundMusic' found";
	}
	else
	{
		message += ", game object: " + backgroundMusic->getOwner()->getName() + ", component activated: " + Ogre::StringConverter::toString(backgroundMusic->isActivated());

		OgreAL::Sound* sound = backgroundMusic->getSound();
		if (nullptr == sound)
		{
			message += ", sound: null";
		}
		else
		{
			message += ", sound: " + sound->getName() + ", isPlaying: " + Ogre::StringConverter::toString(sound->isPlaying()) + ", isPaused: " + Ogre::StringConverter::toString(sound->isPaused()) +
				", isStopped: " + Ogre::StringConverter::toString(sound->isStopped());
		}
	}

	Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, message);
}

NOWA::SimpleSoundComponent* GameState::getBackgroundMusic(void)
{
	if (nullptr == this->gameObjectController)
	{
		return nullptr;
	}

	const auto gameObjects = this->gameObjectController->getGameObjectsFromTagName("Boundary");
	for (const auto& gameObjectPtr : gameObjects)
	{
		if (nullptr == gameObjectPtr)
		{
			continue;
		}

		auto simpleSoundCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponentFromName<NOWA::SimpleSoundComponent>("BackgroundMusic"));
		if (nullptr != simpleSoundCompPtr)
		{
			return simpleSoundCompPtr.get();
		}
	}
	return nullptr;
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

	return true;
}

bool GameState::buttonPressed(const OIS::JoyStickEvent& evt, int button)
{
	if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
	{
		return true;
	}

	// Start on the gamepad opens the menu, like Escape on the keyboard. The raw OIS index is translated by the layout of the pad
	// (Xbox, PlayStation, Linux number their buttons differently) and compared with what is mapped to START, so a remapping works too.
	NOWA::InputDeviceModule* inputDeviceModule = NOWA::InputDeviceCore::getSingletonPtr()->getInputDeviceModuleFromDeviceObject(evt.device);
	if (nullptr == inputDeviceModule)
	{
		return true;
	}

	if (inputDeviceModule->translateRawButton(button) == inputDeviceModule->getMappedButton(NOWA::InputDeviceModule::START))
	{
		this->openMenu();
	}
	return true;
}

bool GameState::buttonReleased(const OIS::JoyStickEvent& evt, int button)
{
	return true;
}
