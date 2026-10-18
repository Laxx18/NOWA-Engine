#include "NOWAPrecompiled.h"
#include "PresentsState.h"

namespace
{
	// Durations in seconds
	const Ogre::Real LEAD_IN_DURATION = 0.5f;
	const Ogre::Real FADE_IN_DURATION = 1.0f;
	const Ogre::Real HOLD_DURATION = 2.5f;
	const Ogre::Real FADE_OUT_DURATION = 1.0f;
	const Ogre::Real SKIP_FADE_OUT_DURATION = 0.3f;

	// Size the slide images were made for. They are fitted into the window keeping this aspect ratio,
	// the remaining area is covered by the black background.
	const Ogre::Real SLIDE_WIDTH = 1920.0f;
	const Ogre::Real SLIDE_HEIGHT = 1080.0f;

	// The IntroState (NOWA logo) comes first and switches to this state in Intro/Logo.lua
	const Ogre::String NEXT_STATE_NAME = "MenuState";
}

PresentsState::PresentsState()
	: NOWA::AppState(),
	backgroundImage(nullptr),
	slideImage(nullptr),
	currentSlide(0),
	phase(Phase::LEAD_IN),
	phaseTime(0.0f),
	fadeOutDuration(FADE_OUT_DURATION),
	lastAlpha(-1.0f),
	pointerWasVisible(true),
	stateChangeRequested(false)
{
	// Do not initialize here anything! Do it in the 'start' function, because due to performance reasons, an AppState will not be destroyed when changed to another one.
}

void PresentsState::enter(void)
{
	this->backgroundImage = nullptr;
	this->slideImage = nullptr;
	// Order: who presents, then the game title, then the technology
	this->slides = { "Presents.png", "PresentsTitle.png", "PoweredBy.png" };
	this->currentSlide = 0;
	this->phase = Phase::LEAD_IN;
	this->phaseTime = 0.0f;
	this->fadeOutDuration = FADE_OUT_DURATION;
	this->lastAlpha = -1.0f;
	this->pointerWasVisible = true;
	this->stateChangeRequested = false;

	Ogre::LogManager::getSingletonPtr()->logMessage("Entering PresentsState...");

	// Attention: currentSceneName is intentionally left empty, like in ConfigurationState. AppState::enter() then takes the scene-less branch,
	// creates scene manager, camera and workspace and calls this->start(sceneParameter) on the logic thread.
	NOWA::AppState::enter();
}

void PresentsState::start(const NOWA::SceneParameter& sceneParameter)
{
	this->sceneManager = sceneParameter.sceneManager;
	this->camera = sceneParameter.mainCamera;

	NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
	{
		this->setupWidgets();
	};
	NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PresentsState::start");
}

void PresentsState::exit(void)
{
	Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PresentsState] Leaving...");

	NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
	{
		this->destroyWidgets();
	};
	NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PresentsState::exit");

	NOWA::AppState::exit();
}

void PresentsState::setupWidgets(void)
{
	NOWA::Core::getSingletonPtr()->setSceneManagerForMyGuiPlatform(this->sceneManager);

	const int windowWidth = static_cast<int>(NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getWidth());
	const int windowHeight = static_cast<int>(NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getHeight());

	this->backgroundImage = MyGUI::Gui::getInstancePtr()->createWidget<MyGUI::ImageBox>("ImageBox", MyGUI::IntCoord(0, 0, windowWidth, windowHeight), MyGUI::Align::Default, "Overlapped", "PresentsStateBackground");
	this->backgroundImage->setImageTexture("PresentsBackground.png");
	this->backgroundImage->setNeedMouseFocus(false);

	// Fit the slide into the window, keeping its aspect ratio
	const Ogre::Real scale = std::min(static_cast<Ogre::Real>(windowWidth) / SLIDE_WIDTH, static_cast<Ogre::Real>(windowHeight) / SLIDE_HEIGHT);
	const int slideWidth = static_cast<int>(SLIDE_WIDTH * scale);
	const int slideHeight = static_cast<int>(SLIDE_HEIGHT * scale);

	this->slideImage = this->backgroundImage->createWidget<MyGUI::ImageBox>("ImageBox", MyGUI::IntCoord((windowWidth - slideWidth) / 2, (windowHeight - slideHeight) / 2, slideWidth, slideHeight), MyGUI::Align::Default, "PresentsStateSlide");
	this->slideImage->setNeedMouseFocus(false);
	this->slideImage->setAlpha(0.0f);
	if (false == this->slides.empty())
	{
		this->slideImage->setImageTexture(this->slides[0]);
	}

	this->pointerWasVisible = MyGUI::PointerManager::getInstancePtr()->isVisible();
	MyGUI::PointerManager::getInstancePtr()->setVisible(false);
}

void PresentsState::destroyWidgets(void)
{
	if (nullptr != this->backgroundImage)
	{
		// Destroys the slide image too, because it is a child
		MyGUI::Gui::getInstancePtr()->destroyWidget(this->backgroundImage);
		this->backgroundImage = nullptr;
		this->slideImage = nullptr;
	}

	MyGUI::PointerManager::getInstancePtr()->setVisible(this->pointerWasVisible);
}

void PresentsState::showSlide(size_t index)
{
	const Ogre::String textureName = this->slides[index];

	NOWA::GraphicsModule::RenderCommand renderCommand = [this, textureName]()
	{
		if (nullptr != this->slideImage)
		{
			this->slideImage->setAlpha(0.0f);
			this->slideImage->setImageTexture(textureName);
		}
	};
	NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PresentsState::showSlide");

	this->lastAlpha = 0.0f;
}

void PresentsState::setSlideAlpha(Ogre::Real alpha)
{
	alpha = std::max(0.0f, std::min(1.0f, alpha));

	// Only send a command, if the value really changed
	if (std::abs(alpha - this->lastAlpha) < 0.001f)
	{
		return;
	}
	this->lastAlpha = alpha;

	NOWA::GraphicsModule::RenderCommand renderCommand = [this, alpha]()
	{
		if (nullptr != this->slideImage)
		{
			this->slideImage->setAlpha(alpha);
		}
	};
	NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PresentsState::setSlideAlpha");
}

void PresentsState::skipSlide(void)
{
	switch (this->phase)
	{
	case Phase::LEAD_IN:
	case Phase::FADE_IN:
	case Phase::HOLD:
	{
		// Fade out from the current alpha, so that the slide does not jump to full visibility. In the lead in the slide is still invisible,
		// so the fade out is over at once.
		this->phase = Phase::FADE_OUT;
		this->fadeOutDuration = SKIP_FADE_OUT_DURATION;
		this->phaseTime = (1.0f - std::max(0.0f, this->lastAlpha)) * SKIP_FADE_OUT_DURATION;
		break;
	}
	default:
		break;
	}
}

void PresentsState::skipAll(void)
{
	if (true == this->stateChangeRequested || Phase::FINISHED == this->phase)
	{
		return;
	}

	// The current slide is faded out quickly and treated as the last one, so the menu follows right after it
	if (false == this->slides.empty())
	{
		this->currentSlide = this->slides.size() - 1;
	}

	if (Phase::FADE_OUT == this->phase)
	{
		// Already fading out: just faster, from the current alpha
		this->fadeOutDuration = SKIP_FADE_OUT_DURATION;
		this->phaseTime = (1.0f - std::max(0.0f, this->lastAlpha)) * SKIP_FADE_OUT_DURATION;
	}
	else
	{
		this->skipSlide();
	}
}

void PresentsState::update(Ogre::Real dt)
{
	NOWA::AppState::update(dt);

	if (true == this->stateChangeRequested)
	{
		return;
	}

	this->phaseTime += dt;

	switch (this->phase)
	{
	case Phase::LEAD_IN:
	{
		if (this->phaseTime >= LEAD_IN_DURATION)
		{
			this->phase = Phase::FADE_IN;
			this->phaseTime = 0.0f;
		}
		break;
	}
	case Phase::FADE_IN:
	{
		this->setSlideAlpha(this->phaseTime / FADE_IN_DURATION);
		if (this->phaseTime >= FADE_IN_DURATION)
		{
			this->phase = Phase::HOLD;
			this->phaseTime = 0.0f;
		}
		break;
	}
	case Phase::HOLD:
	{
		if (this->phaseTime >= HOLD_DURATION)
		{
			this->phase = Phase::FADE_OUT;
			this->phaseTime = 0.0f;
			this->fadeOutDuration = FADE_OUT_DURATION;
		}
		break;
	}
	case Phase::FADE_OUT:
	{
		this->setSlideAlpha(1.0f - this->phaseTime / this->fadeOutDuration);
		if (this->phaseTime >= this->fadeOutDuration)
		{
			this->currentSlide++;
			if (this->currentSlide < this->slides.size())
			{
				this->showSlide(this->currentSlide);
				this->phase = Phase::LEAD_IN;
			}
			else
			{
				this->phase = Phase::FINISHED;
			}
			this->phaseTime = 0.0f;
		}
		break;
	}
	case Phase::FINISHED:
	{
		this->setSlideAlpha(0.0f);
		this->stateChangeRequested = true;
		NOWA::AppStateManager::getSingletonPtr()->changeAppState(NEXT_STATE_NAME);
		break;
	}
	}
}

void PresentsState::renderUpdate(Ogre::Real dt)
{
	const auto& keyboard = NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard();

	if (keyboard->isKeyDown(OIS::KC_F4) && keyboard->isKeyDown(OIS::KC_LMENU))
	{
		this->bQuit = true;
		return;
	}

	NOWA::AppState::renderUpdate(dt);
}

bool PresentsState::keyPressed(const OIS::KeyEvent& keyEventRef)
{
	NOWA::Core::getSingletonPtr()->keyPressed(keyEventRef);

	if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
	{
		return true;
	}

	switch (keyEventRef.key)
	{
		// Return, Space and Escape skip the whole presentation and go directly to the menu
	case OIS::KC_ESCAPE:
	case OIS::KC_RETURN:
	case OIS::KC_NUMPADENTER:
	case OIS::KC_SPACE:
	{
		this->skipAll();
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
	// Modifier keys alone do not skip, so that e.g. Alt+Tab or Alt+F4 do not skip a slide
	case OIS::KC_LMENU:
	case OIS::KC_RMENU:
	case OIS::KC_LCONTROL:
	case OIS::KC_RCONTROL:
	case OIS::KC_LSHIFT:
	case OIS::KC_RSHIFT:
	case OIS::KC_LWIN:
	case OIS::KC_RWIN:
	case OIS::KC_F4:
	{
		return true;
	}
	default:
	{
		this->skipSlide();
		return true;
	}
	}
}

bool PresentsState::keyReleased(const OIS::KeyEvent& keyEventRef)
{
	NOWA::Core::getSingletonPtr()->keyReleased(keyEventRef);
	return true;
}

bool PresentsState::mouseMoved(const OIS::MouseEvent& evt)
{
	NOWA::Core::getSingletonPtr()->mouseMoved(evt);
	return true;
}

bool PresentsState::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
	NOWA::Core::getSingletonPtr()->mousePressed(evt, id);

	this->skipSlide();
	return true;
}

bool PresentsState::mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
	NOWA::Core::getSingletonPtr()->mouseReleased(evt, id);
	return true;
}

bool PresentsState::axisMoved(const OIS::JoyStickEvent& evt, int axis)
{
	return true;
}

bool PresentsState::buttonPressed(const OIS::JoyStickEvent& evt, int button)
{
	// A (confirm), B (action) and Start skip the whole presentation and go directly to the menu. Every other pad button skips the current slide.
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
			this->skipAll();
			return true;
		}
	}

	this->skipSlide();
	return true;
}

bool PresentsState::buttonReleased(const OIS::JoyStickEvent& evt, int button)
{
	return true;
}
