#ifndef CREDITS_STATE_H
#define CREDITS_STATE_H

#include "NOWA.h"

/**
 * @class	CreditsState
 * @brief	Shows the credits as a roll from bottom to top. Pushed by the Credits button of the menu (Menu/Menu_MainGameObject.lua).
 *			Scene-less, pure MyGUI like ConfigurationState: the logo and the text lines are children of one canvas widget, which is moved upwards.
 *			The menu music keeps playing, because the menu has set OgreALModule::setContinue(true).
 *			Down or A (JUMP) held: faster, Up: backwards, mouse wheel: scrolls. Escape, Backspace, right mouse button or B (ACTION): back to the menu.
 *			At the end it goes back to the menu by itself.
 */
class CreditsState : public NOWA::AppState
{
public:
	DECLARE_APPSTATE_CLASS(CreditsState)

	CreditsState();

	virtual ~CreditsState()
	{
	}

	/**
	 * @see AppState::enter()
	 */
	virtual void enter(void) override;

	/**
	 * @see AppState::start()
	 */
	virtual void start(const NOWA::SceneParameter& sceneParameter) override;

	/**
	 * @see AppState::exit()
	 */
	virtual void exit(void) override;

	/**
	 * @see AppState::update()
	 */
	virtual void update(Ogre::Real dt) override;

	/**
	 * @see AppState::renderUpdate()
	 */
	virtual void renderUpdate(Ogre::Real dt) override;

	/**
	 * @see AppState::keyPressed()
	 */
	virtual bool keyPressed(const OIS::KeyEvent& keyEventRef) override;

	/**
	 * @see AppState::keyReleased()
	 */
	virtual bool keyReleased(const OIS::KeyEvent& keyEventRef) override;

	/**
	 * @see AppState::mousePressed()
	 */
	virtual bool mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

	/**
	 * @see AppState::mouseReleased()
	 */
	virtual bool mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

	/**
	 * @see AppState::mouseMoved()
	 */
	virtual bool mouseMoved(const OIS::MouseEvent& evt) override;

	/**
	 * @see AppState::axisMoved()
	 */
	virtual bool axisMoved(const OIS::JoyStickEvent& evt, int axis) override;

	/**
	 * @see AppState::buttonPressed()
	 */
	virtual bool buttonPressed(const OIS::JoyStickEvent& evt, int button) override;

	/**
	 * @see AppState::buttonReleased()
	 */
	virtual bool buttonReleased(const OIS::JoyStickEvent& evt, int button) override;

private:
	void setupWidgets(void);

	void destroyWidgets(void);

	/**
	 * @brief	Render thread. Reads the keys and the gamepads and returns the scroll speed factor (1 = normal, more = faster, negative = backwards).
	 */
	Ogre::Real readSpeedFactor(void);

	/**
	 * @brief	Render thread. True while B (ACTION) is held on any gamepad.
	 */
	bool readPadBack(void);
private:
	MyGUI::ImageBox* backgroundImage;
	MyGUI::Widget* canvas;
	int windowHeight;
	int canvasHeight;
	// Render thread only: the current top of the canvas in pixels and the time the end has been shown already
	Ogre::Real scrollY;
	Ogre::Real endTime;
	// Written by the input callbacks, read by renderUpdate
	std::atomic<int> wheelDelta;
	bool padBackWasDown;
	bool pointerWasVisible;
	// Set on the render thread / by input, the state change itself happens in update on the logic thread
	std::atomic<bool> backRequested;
	bool stateChangeRequested;
};

#endif
