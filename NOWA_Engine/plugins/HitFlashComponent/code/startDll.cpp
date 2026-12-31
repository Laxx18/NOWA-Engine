#include "NOWAPrecompiled.h"
#include "HitFlashComponent.h"

// Plugin Code
NOWA::HitFlashComponent* pHitFlashComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pHitFlashComponent = new NOWA::HitFlashComponent();
	Ogre::Root::getSingleton().installPlugin(pHitFlashComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pHitFlashComponent);
	delete pHitFlashComponent;
	pHitFlashComponent = static_cast<NOWA::HitFlashComponent*>(0);
}