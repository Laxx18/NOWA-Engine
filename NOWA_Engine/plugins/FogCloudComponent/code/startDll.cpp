#include "NOWAPrecompiled.h"
#include "FogCloudComponent.h"

// Plugin Code
NOWA::FogCloudComponent* pFogCloudComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pFogCloudComponent = new NOWA::FogCloudComponent();
	Ogre::Root::getSingleton().installPlugin(pFogCloudComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pFogCloudComponent);
	delete pFogCloudComponent;
	pFogCloudComponent = static_cast<NOWA::FogCloudComponent*>(0);
}