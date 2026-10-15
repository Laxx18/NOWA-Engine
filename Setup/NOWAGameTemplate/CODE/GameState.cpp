#include "NOWAPrecompiled.h"
#include "GameState.h"

GameState::GameState()
	: NOWA::AppState()
{

}

void GameState::enter(void)
{
	this->ogreNewt = nullptr;
	this->canUpdate = true;
	// React when world has been loaded to get data
	NOWA::EventManager::getInstance()->addListener(fastdelegate::MakeDelegate(this, &GameState::handleWorldLoaded), NOWA::EventDataWorldLoaded::getStaticEventType());

	this->createScene();
}

void GameState::exit(void)
{
	NOWA::EventManager::getInstance()->removeListener(fastdelegate::MakeDelegate(this, &GameState::handleWorldLoaded), NOWA::EventDataWorldLoaded::getStaticEventType());
	NOWA::GameObjectController::getInstance()->stop();
	this->canUpdate = false;
	this->destroyModules();
}

void GameState::createScene(void)
{
	this->initializeModules(true, true);

	// Attention: Load world is loaded at an different frame, so after that camera, etc is not available, use EventDataWorldChanged event to get data
	NOWA::GameProgressModule::getInstance()->loadWorld("MysticLax/Level4");

	MyGUI::PointerManager::getInstancePtr()->setVisible(false);
	
	NOWA::ProcessManager::getInstance()->attachProcess(NOWA::ProcessPtr(new NOWA::FaderProcess(NOWA::FaderProcess::FadeOperation::FADE_IN, 10.0f)));
}

void GameState::handleWorldLoaded(NOWA::EventDataPtr eventData)
{
	boost::shared_ptr<NOWA::EventDataWorldLoaded> castEventData = boost::static_pointer_cast<NOWA::EventDataWorldLoaded>(eventData);

	if (true == castEventData->getWorldChanged())
	{
		this->camera = NOWA::GameProgressModule::getInstance()->getData().mainCamera;
		// Start game
		NOWA::GameObjectController::getInstance()->start();
		// Set the start position for the player
		NOWA::GameProgressModule::getInstance()->determinePlayerStartLocation(castEventData->getProjectParameter().sceneName);
		// Activate player controller, so that user can move player
		NOWA::GameObjectPtr player = NOWA::GameObjectController::getInstance()->getGameObjectFromName(NOWA::GameProgressModule::getInstance()->getPlayerName());
		if (nullptr != player)
		{
			NOWA::GameObjectController::getInstance()->activatePlayerController(true, player->getId(), true);
		}
	}
}

// void GameState::setupMyGUIWidgets(void)
// {
// Attention: Is this required?
	// Load images for buttons
	// MyGUI::ResourceManager::getInstance().load("ButtonsImages.xml");
	// Load skin for +- expand button for each panel cell
	// MyGUI::ResourceManager::getInstance().load("ButtonExpandSkin.xml");
// }

void GameState::notifyMessageBoxEnd(MyGUI::Message* _sender, MyGUI::MessageBoxStyle _result)
{
	if (_result == MyGUI::MessageBoxStyle::Yes)
	{
		this->bQuit = true;
	}
	else
	{
		this->canUpdate = true;
		MyGUI::PointerManager::getInstancePtr()->setVisible(false);
	}
}

void GameState::update(Ogre::Real dt)
{
	this->processUnbufferedKeyInput(dt);
	this->processUnbufferedMouseInput(dt);

	if (true == canUpdate)
		this->updateModules(dt);

	if (true == this->bQuit)
	{
		this->shutdown();
	}
	
	NOWA::CameraManager::getInstance()->moveCamera(dt);
}

bool GameState::keyPressed(const OIS::KeyEvent &keyEventRef)
{
	NOWA::Core::getSingletonPtr()->keyPressed(keyEventRef);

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
			MyGUI::PointerManager::getInstancePtr()->setVisible(true);
			this->canUpdate = false;
			// Stop simulation if simulating
			// Ask user whether he really wants to quit the application
			MyGUI::Message* messageBox = MyGUI::Message::createMessageBox("Menue", MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{Quit_Application}"),
				MyGUI::MessageBoxStyle::IconWarning | MyGUI::MessageBoxStyle::Yes | MyGUI::MessageBoxStyle::No, "Popup", true);

			messageBox->eventMessageBoxResult += MyGUI::newDelegate(this, &GameState::notifyMessageBoxEnd);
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

bool GameState::keyReleased(const OIS::KeyEvent &keyEventRef)
{
	NOWA::Core::getSingletonPtr()->keyReleased(keyEventRef);

	if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
	{
		return true;
	}
	return true;
}

void GameState::processUnbufferedKeyInput(Ogre::Real dt)
{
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
	NOWA::Core::getSingletonPtr()->mouseMoved(evt);
	
	return true;
}

bool GameState::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
	NOWA::Core::getSingletonPtr()->mousePressed(evt, id);

	return true;
}

bool GameState::mouseReleased(const OIS::MouseEvent &evt, OIS::MouseButtonID id)
{
	NOWA::Core::getSingletonPtr()->mouseReleased(evt, id);
	

	return true;
}

bool GameState::axisMoved(const OIS::JoyStickEvent& evt, int axis)
{

	return true;
}

bool GameState::buttonPressed(const OIS::JoyStickEvent& evt, int button)
{
	return true;
}

bool GameState::buttonReleased(const OIS::JoyStickEvent& evt, int button)
{
	return true;
}