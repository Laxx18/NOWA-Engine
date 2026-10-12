#include "NOWAPrecompiled.h"
#include "GameState.h"

GameState::GameState()
	: NOWA::AppState(),
	backgroundMusicPausedByMenu(false)
{
	// Do not initialize here anything! Do it in the 'start' function, because due to performance reasons, an AppState will not be destroyed when changed to another one.
}

void GameState::enter(void)
{
	this->currentSceneName = "PrehistoricLax/Prehistory/Prehistory.scene";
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