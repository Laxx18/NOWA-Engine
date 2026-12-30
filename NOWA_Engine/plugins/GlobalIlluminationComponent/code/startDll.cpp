#include "NOWAPrecompiled.h"
#include "GlobalIlluminationComponent.h"

// Plugin Code
NOWA::GlobalIlluminationComponent* pGlobalIlluminationComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pGlobalIlluminationComponent = new NOWA::GlobalIlluminationComponent();
	Ogre::Root::getSingleton().installPlugin(pGlobalIlluminationComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pGlobalIlluminationComponent);
	delete pGlobalIlluminationComponent;
	pGlobalIlluminationComponent = static_cast<NOWA::GlobalIlluminationComponent*>(0);
}