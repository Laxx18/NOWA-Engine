#ifndef GAME_STATE_H
#define GAME_STATE_H

#include "NOWA.h"

class GameState : public NOWA::AppState
{
public:
	DECLARE_APPSTATE_CLASS(GameState)

	GameState();

	virtual ~GameState() { }

	virtual void enter(void) override;

	virtual void exit(void) override;

	virtual void update(Ogre::Real dt) override;

	virtual bool keyPressed(const OIS::KeyEvent& keyEventRef) override;

	virtual bool keyReleased(const OIS::KeyEvent& keyEventRef) override;

	void processUnbufferedKeyInput(Ogre::Real dt);

	void processUnbufferedMouseInput(Ogre::Real dt);

	virtual bool mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

	virtual bool mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

	virtual bool mouseMoved(const OIS::MouseEvent& evt) override;

	virtual bool axisMoved(const OIS::JoyStickEvent& evt, int axis) override;

	virtual bool buttonPressed(const OIS::JoyStickEvent& evt, int button) override;

	virtual bool buttonReleased(const OIS::JoyStickEvent& evt, int button) override;

private:
	void createScene(void);

	void handleWorldLoaded(NOWA::EventDataPtr eventData);
private:
	void notifyMessageBoxEnd(MyGUI::Message* sender, MyGUI::MessageBoxStyle result);
private:
	OgreNewt::World* ogreNewt;
	bool canUpdate;
};

#endif
