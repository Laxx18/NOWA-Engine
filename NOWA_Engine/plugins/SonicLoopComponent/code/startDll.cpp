#include "NOWAPrecompiled.h"
#include "SonicLoopComponent.h"

// Plugin Code
NOWA::SonicLoopComponent* pSonicLoopComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pSonicLoopComponent = new NOWA::SonicLoopComponent();
	Ogre::Root::getSingleton().installPlugin(pSonicLoopComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pSonicLoopComponent);
	delete pSonicLoopComponent;
	pSonicLoopComponent = static_cast<NOWA::SonicLoopComponent*>(0);
}