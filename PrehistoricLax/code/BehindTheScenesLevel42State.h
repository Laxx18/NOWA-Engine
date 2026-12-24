#ifndef BEHIND_THE_SCENES_LEVEL42_STATE_H
#define BEHIND_THE_SCENES_LEVEL42_STATE_H

#include "NOWA.h"

/**
 * @class	BehindTheScenesLevel42State
 * @brief	Behind the scenes cutscene of Level42 (Level42BehindTheScenes.scene, see Level42BehindTheScenes_MainGameObject.lua): the elder's revelation.
 *			Pushed by EmmaFightLevel42.lua on top of the GameState, after Lax pushed the hypnotized Emma into the pool and the screen went dark.
 *			The elder comes down to Lax and Emma and tells where he comes from. For the planet and the spaceship the script pushes the
 *			BehindTheScenesLevel42SpaceState on top of this state and goes on with the talk, when that one is popped again. At the end the script
 *			fades out and pops this state, the GameState continues with Emma's karate lesson.
 */
class BehindTheScenesLevel42State : public NOWA::AppState
{
public:
	DECLARE_APPSTATE_CLASS(BehindTheScenesLevel42State)

	BehindTheScenesLevel42State();

	virtual ~BehindTheScenesLevel42State()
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
	 * @brief		Actions on key pressed event.
	 * @see			OIS::KeyListener::keyPressed()
	 * @param[in]	keyEventRef		The key event
	 * @return		true			if other key listener successors shall have the chance to react or not.
	 */
	virtual bool keyPressed(const OIS::KeyEvent& keyEventRef) override;

	/**
	 * @brief		Actions on key released event.
	 * @see			OIS::KeyListener::keyReleased()
	 * @param[in]	keyEventRef		The key event
	 * @return		true			if other key listener successors shall have the chance to react or not.
	 */
	virtual bool keyReleased(const OIS::KeyEvent& keyEventRef) override;

	/**
	 * @brief		Actions on mouse moved event.
	 * @see			OIS::MouseListener::mouseMoved()
	 * @param[in]	evt		The mouse event
	 * @return		true			if other key listener successors shall have the chance to react or not.
	 */
	virtual bool mouseMoved(const OIS::MouseEvent& evt) override;

	/**
	 * @brief		Actions on mouse pressed event.
	 * @see			OIS::MouseListener::mousePressed()
	 * @param[in]	evt		The mouse event
	 * @return		true			if other key listener successors shall have the chance to react or not.
	 */
	virtual bool mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

	/**
	 * @brief		Actions on mouse released event.
	 * @see			OIS::MouseListener::mouseReleased()
	 * @param[in]	evt		The mouse event
	 * @return		true			if other key listener successors shall have the chance to react or not.
	 */
	virtual bool mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

	/**
	 * @brief		Actions on joyStick axis moved event.
	 * @see			OIS::JoyStickListener::axisMoved()
	 * @param[in]	evt		The joyStick event
	 * @return		true			if other key listener successors shall have the chance to react or not.
	 */
	virtual bool axisMoved(const OIS::JoyStickEvent& evt, int axis) override;

	/**
	 * @brief		Actions on joyStick button pressed event.
	 * @see			OIS::JoyStickListener::buttonPressed()
	 * @param[in]	evt		The joyStick event
	 * @return		true			if other key listener successors shall have the chance to react or not.
	 */
	virtual bool buttonPressed(const OIS::JoyStickEvent& evt, int button) override;

	/**
	 * @brief		Actions on joyStick button released event.
	 * @see			OIS::JoyStickListener::buttonReleased()
	 * @param[in]	evt		The joyStick event
	 * @return		true			if other key listener successors shall have the chance to react or not.
	 */
	virtual bool buttonReleased(const OIS::JoyStickEvent& evt, int button) override;

private:
	void processUnbufferedKeyInput(Ogre::Real dt);

	void processUnbufferedMouseInput(Ogre::Real dt);

	/**
	 * @brief	Remembers the skip. The state is popped in update, not in the input callback.
	 */
	void requestSkip(void);
private:
	bool skipRequested;
	bool stateChangeRequested;
	// Seconds since the scene started. A skip is accepted only after a short moment, so the button press that ended the fight lines
	// can never skip the cutscene right away.
	Ogre::Real runningTime;
};

#endif
