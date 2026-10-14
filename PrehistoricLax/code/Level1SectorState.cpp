#include "NOWAPrecompiled.h"
#include "Level1SectorState.h"

Level1SectorState::Level1SectorState()
	: NOWA::AppState()
{
	// Do not initialize here anything! Do it in the 'start' function, because due to performance reasons, an AppState will not be destroyed when changed to another one.
}

void Level1SectorState::enter(void)
{
	this->currentSceneName = "PrehistoricLax/Level1Sector/Level1Sector.scene";
	
	NOWA::FaderProcess::showBlackScreenImmediate();
	
	NOWA::AppState::enter();
}

void Level1SectorState::start(const NOWA::SceneParameter& sceneParameter)
{
	// Scene loaded finished. Get scene manager, camera, ogrenewt etc. from scene parameter here for custom functionality
	
	NOWA::ProcessManager::getInstance()->attachProcess(NOWA::ProcessPtr(new NOWA::FaderProcess(NOWA::FaderProcess::FadeOperation::FADE_IN, 2.0f, NOWA::Interpolator::Linear)));
}

void Level1SectorState::exit(void)
{
	NOWA::AppState::exit();
}

void Level1SectorState::notifyMessageBoxEnd(MyGUI::Message* _sender, MyGUI::MessageBoxStyle _result)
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

void Level1SectorState::update(Ogre::Real dt)
{
	NOWA::AppState::update(dt);
}

void Level1SectorState::renderUpdate(Ogre::Real dt)
{
	this->processUnbufferedKeyInput(dt);
	this->processUnbufferedMouseInput(dt);

	NOWA::AppState::renderUpdate(dt);
}

bool Level1SectorState::keyPressed(const OIS::KeyEvent &keyEventRef)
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
			NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
			{
				MyGUI::PointerManager::getInstancePtr()->setVisible(true);
				this->canUpdate = false;
				// Stop simulation if simulating
				// Ask user whether he really wants to quit the application
				MyGUI::Message* messageBox = MyGUI::Message::createMessageBox("Menue", MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{Quit_Application}"),
					MyGUI::MessageBoxStyle::IconWarning | MyGUI::MessageBoxStyle::Yes | MyGUI::MessageBoxStyle::No, "Popup", true);

				messageBox->eventMessageBoxResult += MyGUI::newDelegate(this, &Level1SectorState::notifyMessageBoxEnd);
			};
			NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "Level1SectorState::exit");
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

bool Level1SectorState::keyReleased(const OIS::KeyEvent &keyEventRef)
{
	if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
	{
		return true;
	}
	return true;
}

void Level1SectorState::processUnbufferedKeyInput(Ogre::Real dt)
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

void Level1SectorState::processUnbufferedMouseInput(Ogre::Real dt)
{

}

bool Level1SectorState::mouseMoved(const OIS::MouseEvent& evt)
{
	return true;
}

bool Level1SectorState::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
	return true;
}

bool Level1SectorState::mouseReleased(const OIS::MouseEvent &evt, OIS::MouseButtonID id)
{
	return true;
}

bool Level1SectorState::axisMoved(const OIS::JoyStickEvent& evt, int axis)
{

	return true;
}

bool Level1SectorState::buttonPressed(const OIS::JoyStickEvent& evt, int button)
{
	return true;
}

bool Level1SectorState::buttonReleased(const OIS::JoyStickEvent& evt, int button)
{
	return true;
}