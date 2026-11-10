#include "NOWAPrecompiled.h"
#include "AiNavChaseComponent2D.h"

// Plugin Code
NOWA::AiNavChaseComponent2D* pAiNavChaseComponent2D;

extern "C" EXPORTED void dllStartPlugin()
{
	pAiNavChaseComponent2D = new NOWA::AiNavChaseComponent2D();
	Ogre::Root::getSingleton().installPlugin(pAiNavChaseComponent2D, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pAiNavChaseComponent2D);
	delete pAiNavChaseComponent2D;
	pAiNavChaseComponent2D = static_cast<NOWA::AiNavChaseComponent2D*>(0);
}