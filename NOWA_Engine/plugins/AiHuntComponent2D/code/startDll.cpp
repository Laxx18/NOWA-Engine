#include "NOWAPrecompiled.h"
#include "AiHuntComponent2D.h"

// Plugin Code
NOWA::AiHuntComponent2D* pAiHuntComponent2D;

extern "C" EXPORTED void dllStartPlugin()
{
	pAiHuntComponent2D = new NOWA::AiHuntComponent2D();
	Ogre::Root::getSingleton().installPlugin(pAiHuntComponent2D, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pAiHuntComponent2D);
	delete pAiHuntComponent2D;
	pAiHuntComponent2D = static_cast<NOWA::AiHuntComponent2D*>(0);
}