#include "NOWAPrecompiled.h"
#include "SpeechDecisionComponent.h"

// Plugin Code
NOWA::SpeechDecisionComponent* pSpeechDecisionComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pSpeechDecisionComponent = new NOWA::SpeechDecisionComponent();
	Ogre::Root::getSingleton().installPlugin(pSpeechDecisionComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pSpeechDecisionComponent);
	delete pSpeechDecisionComponent;
	pSpeechDecisionComponent = static_cast<NOWA::SpeechDecisionComponent*>(0);
}