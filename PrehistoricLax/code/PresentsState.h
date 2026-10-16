#ifndef PRESENTS_STATE_H
#define PRESENTS_STATE_H

#include "NOWA.h"

/**
 * @class	PresentsState
 * @brief	Shows the opening slides ("Lax presents", "Powered by Ogre-Next and Newton Dynamics 4") after the IntroState (NOWA logo) and before the MenuState.
 *			Scene-less, pure MyGUI: each slide is a 1920x1080 image from MyGUI_Media, fitted into the window and faded in and out.
 *			Any key, mouse button or pad button skips the current slide, Escape skips all slides.
 */
class PresentsState : public NOWA::AppState
{
public:
	DECLARE_APPSTATE_CLASS(PresentsState)

	PresentsState();

	virtual ~PresentsState()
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
	enum class Phase
	{
		LEAD_IN,
		FADE_IN,
		HOLD,
		FADE_OUT,
		FINISHED
	};

	void setupWidgets(void);

	void destroyWidgets(void);

	void showSlide(size_t index);

	void setSlideAlpha(Ogre::Real alpha);

	void skipSlide(void);

	void skipAll(void);
private:
	MyGUI::ImageBox* backgroundImage;
	MyGUI::ImageBox* slideImage;
	std::vector<Ogre::String> slides;
	size_t currentSlide;
	Phase phase;
	Ogre::Real phaseTime;
	Ogre::Real fadeOutDuration;
	Ogre::Real lastAlpha;
	bool pointerWasVisible;
	bool stateChangeRequested;
};

#endif
