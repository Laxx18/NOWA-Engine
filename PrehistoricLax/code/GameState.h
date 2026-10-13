#ifndef GAME_STATE_H
#define GAME_STATE_H

#include "NOWA.h"

class GameState : public NOWA::AppState
{
public:
	DECLARE_APPSTATE_CLASS(GameState)

	GameState();

	virtual ~GameState()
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
	 * @see AppState::beforeSceneLoaded()
	 */
	virtual void beforeSceneLoaded(void) override;

	/**
	 * @see AppState::exit()
	 */
	virtual void exit(void) override;

	/**
	 * @see AppState::pause()
	 * @note	Additionally pauses the background music of the level, when the menu is opened.
	 */
	virtual bool pause(void) override;

	/**
	 * @see AppState::resume()
	 * @note	Additionally resumes the background music, if it has been paused by pause().
	 */
	virtual void resume(void) override;

	/**
	 * @brief	Reads the effect settings (SSAO, HDR) of the configuration menu. Missing file or entry: SSAO off, HDR on.
	 * @note	Stored in an own small file in the save folder of the project, not in the save games, because it belongs to the player's machine.
	 */
	static void loadEffectSettings(bool& outSsao, bool& outHdr);

	/**
	 * @brief	Writes the effect settings (SSAO, HDR) of the configuration menu.
	 */
	static void saveEffectSettings(bool ssao, bool hdr);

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
	void notifyMessageBoxEnd(MyGUI::Message* sender, MyGUI::MessageBoxStyle result);

	void processUnbufferedKeyInput(Ogre::Real dt);

	void processUnbufferedMouseInput(Ogre::Real dt);

	/**
	 * @brief	Opens the menu (Escape or Start on the gamepad), if it is not locked, e.g. while an intro is running.
	 */
	void openMenu(void);

	/**
	 * @brief	Whether the menu may not be opened right now. Set by Lua via the global value "MenuLocked", e.g. in the connect of an intro scene.
	 */
	bool isMenuLocked(void);

	/**
	 * @brief	Gets the background music of the level: the SimpleSoundComponent "BackgroundMusic" on a game object with the tag "Boundary". May be null.
	 */
	NOWA::SimpleSoundComponent* getBackgroundMusic(void);

	/**
	 * @brief	Debug: Logs where the background music is and whether it plays.
	 */
	void logBackgroundMusic(const Ogre::String& where);

	/**
	 * @brief	Switches the SSAOComponent and the HdrEffectComponent of the game object "GameCamera" according to the effect settings.
	 *			Called after each scene load and when the game goes on after the menu, so a change in the configuration menu is visible at once.
	 */
	void applyEffectSettings(void);
private:
	bool backgroundMusicPausedByMenu;
};

#endif
