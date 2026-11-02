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
	 * @note	Additionally pauses the level music, when the menu is opened.
	 */
	virtual bool pause(void) override;

	/**
	 * @see AppState::resume()
	 * @note	Additionally resumes the level music, if it has been paused by pause().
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
	 * @brief	Gets the level music, which is currently playing. May be null, e.g. if LEVEL_MUSIC in init.lua has no entry for the scene.
	 * @note	Available in Lua as the global function getLevelMusic(). Do not keep the pointer in Lua, get it again each time,
	 *			because the sound is destroyed, when another music starts.
	 */
	OgreAL::Sound* getLevelMusic(void) const;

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
	 * @brief	Shows or hides the Lua console (like ^ on the keyboard), if the console is enabled.
	 */
	void toggleLuaConsole(void);

	/**
	 * @brief	Toggles the Lua console, when LT and RT have just been pressed together. Returns true, if it was toggled.
	 */
	bool updateConsoleCombo(void);

	/**
	 * @brief	Registers the global Lua function getLevelMusic().
	 */
	void registerLuaFunctions(void);

	/**
	 * @brief	Reads the music file name of the given scene from the table LEVEL_MUSIC in init.lua.
	 * @param[in]	sceneName		The scene name, e.g. "Level1"
	 * @param[out]	outFileName		The music file name, empty if the scene has no entry (silence)
	 * @return		true, if the table LEVEL_MUSIC exists
	 */
	bool readLevelMusicFileName(const Ogre::String& sceneName, Ogre::String& outFileName);

	/**
	 * @brief	Looks up the music of the current scene and starts, keeps or fades it out. Returns false, if LEVEL_MUSIC is not available yet.
	 */
	bool resolveLevelMusic(void);

	/**
	 * @brief	Called each frame: resolves the music after a scene load and destroys the old music, when its fade out is done.
	 */
	void updateLevelMusic(Ogre::Real dt);

	/**
	 * @brief	Creates the given music as stream, loops it and fades it in.
	 */
	void playLevelMusic(const Ogre::String& fileName);

	/**
	 * @brief	Fades the current music out. It is destroyed in updateLevelMusic, when the fade out is done.
	 */
	void fadeOutLevelMusic(void);

	/**
	 * @brief	Destroys the music, which is fading out right now.
	 */
	void destroyOutgoingLevelMusic(void);

	/**
	 * @brief	Destroys all level music immediately, e.g. when the game state is left.
	 */
	void destroyLevelMusic(void);

	/**
	 * @brief	Sets the gain of the level music to the music volume of the configuration menu.
	 */
	void applyLevelMusicVolume(void);

	/**
	 * @brief	Switches the SSAOComponent and the HdrEffectComponent of the game object "GameCamera" according to the effect settings.
	 *			Called after each scene load and when the game goes on after the menu, so a change in the configuration menu is visible at once.
	 */
	void applyEffectSettings(void);

	/**
	 * @brief	Development tool (F3): pictures of the whole current level for the map / walkthrough, in three sizes:
	 *			<Level>_0.png (small), <Level>_1.png (medium), <Level>_2.png (large), in the working directory like the print screen.
	 *			The rectangle is the ProceduralPlatformBoundaryComponent of the level, the player is not in the picture.
	 */
	void createLevelMapScreenshots(void);
private:
	// The level music lives in the game state and not in a scene, so it goes on, when the next scene uses the same music
	OgreAL::Sound* levelMusic;
	// The prior music, while it is fading out
	OgreAL::Sound* outgoingLevelMusic;
	Ogre::String levelMusicFileName;
	// After a scene load the music is looked up in update, until LEVEL_MUSIC is available
	bool levelMusicPending;
	Ogre::Real levelMusicPendingTime;
	bool levelMusicPausedByMenu;
	// Each created music gets an own name, so that a music, which is still fading out, is never taken again
	unsigned int levelMusicCounter;
	// The Lua console on the pad: LT and RT together. LT alone sneaks and zooms the map, and on the Steam Deck it opened the console at
	// the same time. XInput and the Steam Deck deliver the triggers as axis (many events while held), other pads as buttons.
	// The axis, that holds LT or RT down right now, -1: released.
	int leftTriggerAxis;
	int rightTriggerAxis;
	bool leftTriggerButtonDown;
	bool rightTriggerButtonDown;
	// Both still held: no second toggle, until one of them is released.
	bool consoleComboDown;
	// F3 pressed (render thread), the pictures are made in update (logic thread), see createLevelMapScreenshots
	bool levelMapScreenshotRequested;
};

#endif
