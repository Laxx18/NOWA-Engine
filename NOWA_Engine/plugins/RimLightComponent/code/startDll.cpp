#include "NOWAPrecompiled.h"
#include "RimLightComponent.h"

// Plugin Code
NOWA::RimLightComponent* pRimLightComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pRimLightComponent = new NOWA::RimLightComponent();
	Ogre::Root::getSingleton().installPlugin(pRimLightComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pRimLightComponent);
	delete pRimLightComponent;
	pRimLightComponent = static_cast<NOWA::RimLightComponent*>(0);
}