#include "NOWAPrecompiled.h"
#include "BehindTheScenesLevel5State.h"

namespace
{
	// A skip is accepted only after this many seconds, see runningTime
	const Ogre::Real SKIP_GRACE_TIME = 0.75f;
}

BehindTheScenesLevel5State::BehindTheScenesLevel5State()
	: NOWA::AppState(),
	skipRequested(false),
	stateChangeRequested(false),
	runningTime(0.0f)
{
	// Do not initialize here anything! Do it in the 'start' function, because due to performance reasons, an AppState will not be destroyed when changed to another one.
}

void BehindTheScenesLevel5State::enter(void)
{
	this->currentSceneName = "PrehistoricLax/Level5BehindTheScenes/Level5BehindTheScenes.scene";

	this->skipRequested = false;
	this->stateChangeRequested = false;
	this->runningTime = 0.0f;

	NOWA::FaderProcess::showBlackScreenImmediate();

	NOWA::AppState::enter();
}

void BehindTheScenesLevel5State::start(const NOWA::SceneParameter& sceneParameter)
{
	// Scene loaded finished. Get scene manager, camera, ogrenewt etc. from scene parameter here for custom functionality
	// and are handed back here via sceneParameter - do not create them again.
	this->sceneManager = sceneParameter.sceneManager;
	this->camera = sceneParameter.mainCamera;

	NOWA::ProcessManager::getInstance()->attachProcess(NOWA::ProcessPtr(new NOWA::FaderProcess(NOWA::FaderProcess::FadeOperation::FADE_IN, 2.0f, NOWA::Interpolator::EaseInCubic)));
}

void BehindTheScenesLevel5State::exit(void)
{
	NOWA::AppState::exit();
}

void BehindTheScenesLevel5State::update(Ogre::Real dt)
{
	NOWA::AppState::update(dt);

	this->runningTime += dt;

	if (true == this->skipRequested)
	{
		this->skipRequested = false;

		// Popping goes back to the paused GameState. The Lua script pops at the end of the cutscene too, after its fade out. Whoever comes
		// first wins, the AppStateManager ignores a second pop while the first transition is still running (bStall).
		if (false == this->stateChangeRequested && this->runningTime >= SKIP_GRACE_TIME)
		{
			this->stateChangeRequested = true;
			NOWA::AppStateManager::getSingletonPtr()->popAppState();
		}
	}
}

void BehindTheScenesLevel5State::requestSkip(void)
{
	this->skipRequested = true;
}

void BehindTheScenesLevel5State::renderUpdate(Ogre::Real dt)
{
	this->processUnbufferedKeyInput(dt);
	this->processUnbufferedMouseInput(dt);

	NOWA::AppState::renderUpdate(dt);
}

bool BehindTheScenesLevel5State::keyPressed(const OIS::KeyEvent& keyEventRef)
{
	if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
	{
		return true;
	}

	switch (keyEventRef.key)
	{
	// No menu in the cutscene: it is pushed on top of the GameState, a menu on top of it would stack a third state. Escape skips instead.
	case OIS::KC_ESCAPE:
	case OIS::KC_RETURN:
	case OIS::KC_NUMPADENTER:
	case OIS::KC_SPACE:
	{
		this->requestSkip();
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

bool BehindTheScenesLevel5State::keyReleased(const OIS::KeyEvent& keyEventRef)
{
	if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
	{
		return true;
	}
	return true;
}

void BehindTheScenesLevel5State::processUnbufferedKeyInput(Ogre::Real dt)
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

void BehindTheScenesLevel5State::processUnbufferedMouseInput(Ogre::Real dt)
{

}

bool BehindTheScenesLevel5State::mouseMoved(const OIS::MouseEvent& evt)
{
	return true;
}

bool BehindTheScenesLevel5State::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
	return true;
}

bool BehindTheScenesLevel5State::mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
	return true;
}

bool BehindTheScenesLevel5State::axisMoved(const OIS::JoyStickEvent& evt, int axis)
{
	return true;
}

bool BehindTheScenesLevel5State::buttonPressed(const OIS::JoyStickEvent& evt, int button)
{
	// A (confirm), B (action) and Start skip the cutscene, like the intro in the PrehistoryState.
	// The raw OIS index is translated by the layout of the pad and compared with the mapped buttons, so a remapping works too.
	NOWA::InputDeviceModule* inputDeviceModule = NOWA::InputDeviceCore::getSingletonPtr()->getInputDeviceModuleFromDeviceObject(evt.device);
	if (nullptr != inputDeviceModule)
	{
		const NOWA::InputDeviceModule::JoyStickButton pressedButton = inputDeviceModule->translateRawButton(button);
		if (NOWA::InputDeviceModule::BUTTON_NONE != pressedButton
			&& (pressedButton == inputDeviceModule->getMappedButton(NOWA::InputDeviceModule::JUMP)
			|| pressedButton == inputDeviceModule->getMappedButton(NOWA::InputDeviceModule::ACTION)
			|| pressedButton == inputDeviceModule->getMappedButton(NOWA::InputDeviceModule::START)))
		{
			this->requestSkip();
		}
	}
	return true;
}

bool BehindTheScenesLevel5State::buttonReleased(const OIS::JoyStickEvent& evt, int button)
{
	return true;
}
