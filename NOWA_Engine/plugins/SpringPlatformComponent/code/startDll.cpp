#include "NOWAPrecompiled.h"
#include "SpringPlatformComponent.h"

// Plugin Code
NOWA::SpringPlatformComponent* pSpringPlatformComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pSpringPlatformComponent = new NOWA::SpringPlatformComponent();
	Ogre::Root::getSingleton().installPlugin(pSpringPlatformComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pSpringPlatformComponent);
	delete pSpringPlatformComponent;
	pSpringPlatformComponent = static_cast<NOWA::SpringPlatformComponent*>(0);
}