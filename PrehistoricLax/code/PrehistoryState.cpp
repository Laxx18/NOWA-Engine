#include "NOWAPrecompiled.h"
#include "PrehistoryState.h"

PrehistoryState::PrehistoryState()
	: NOWA::AppState()
{
	// Do not initialize here anything! Do it in the 'start' function, because due to performance reasons, an AppState will not be destroyed when changed to another one.
}

void PrehistoryState::enter(void)
{
	this->currentSceneName = "PrehistoricLax/Prehistory/Prehistory.scene";
	
	NOWA::AppState::enter();
	
	NOWA::FaderProcess::showBlackScreenImmediate();
}

void PrehistoryState::start(const NOWA::SceneParameter& sceneParameter)
{
	// Scene loaded finished. Get scene manager, camera, ogrenewt etc. from scene parameter here for custom functionality
	// and are handed back here via sceneParameter - do not create them again.
	this->sceneManager = sceneParameter.sceneManager;
	this->camera = sceneParameter.mainCamera;

	NOWA::ProcessManager::getInstance()->attachProcess(NOWA::ProcessPtr(new NOWA::FaderProcess(NOWA::FaderProcess::FadeOperation::FADE_IN, 2.0f, NOWA::Interpolator::EaseInCubic)));
}

void PrehistoryState::exit(void)
{
	NOWA::AppState::exit();
}

void PrehistoryState::notifyMessageBoxEnd(MyGUI::Message* _sender, MyGUI::MessageBoxStyle _result)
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

void PrehistoryState::update(Ogre::Real dt)
{
	NOWA::AppState::update(dt);
}

void PrehistoryState::renderUpdate(Ogre::Real dt)
{
	this->processUnbufferedKeyInput(dt);
	this->processUnbufferedMouseInput(dt);

	NOWA::AppState::renderUpdate(dt);
}

bool PrehistoryState::keyPressed(const OIS::KeyEvent &keyEventRef)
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
			MyGUI::PointerManager::getInstancePtr()->setVisible(true);
			NOWA::AppState* menuState = this->findByName("MenuState");
			if (nullptr != menuState)
			{
				this->pushAppState(menuState);
			}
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

bool PrehistoryState::keyReleased(const OIS::KeyEvent &keyEventRef)
{
	if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
	{
		return true;
	}
	return true;
}

void PrehistoryState::processUnbufferedKeyInput(Ogre::Real dt)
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

void PrehistoryState::processUnbufferedMouseInput(Ogre::Real dt)
{

}

bool PrehistoryState::mouseMoved(const OIS::MouseEvent& evt)
{
	return true;
}

bool PrehistoryState::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
	return true;
}

bool PrehistoryState::mouseReleased(const OIS::MouseEvent &evt, OIS::MouseButtonID id)
{
	return true;
}

bool PrehistoryState::axisMoved(const OIS::JoyStickEvent& evt, int axis)
{

	return true;
}

bool PrehistoryState::buttonPressed(const OIS::JoyStickEvent& evt, int button)
{
	return true;
}

bool PrehistoryState::buttonReleased(const OIS::JoyStickEvent& evt, int button)
{
	return true;
}