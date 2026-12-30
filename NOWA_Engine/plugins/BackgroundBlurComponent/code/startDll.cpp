#include "NOWAPrecompiled.h"
#include "BackgroundBlurComponent.h"

// Plugin Code
NOWA::BackgroundBlurComponent* pBackgroundBlurComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pBackgroundBlurComponent = new NOWA::BackgroundBlurComponent();
	Ogre::Root::getSingleton().installPlugin(pBackgroundBlurComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pBackgroundBlurComponent);
	delete pBackgroundBlurComponent;
	pBackgroundBlurComponent = static_cast<NOWA::BackgroundBlurComponent*>(0);
}