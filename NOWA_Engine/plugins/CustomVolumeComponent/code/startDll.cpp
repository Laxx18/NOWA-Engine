#include "NOWAPrecompiled.h"
#include "CustomVolumeComponent.h"

// Plugin Code
NOWA::CustomVolumeComponent* pCustomVolumeComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pCustomVolumeComponent = new NOWA::CustomVolumeComponent();
	Ogre::Root::getSingleton().installPlugin(pCustomVolumeComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pCustomVolumeComponent);
	delete pCustomVolumeComponent;
	pCustomVolumeComponent = static_cast<NOWA::CustomVolumeComponent*>(0);
}