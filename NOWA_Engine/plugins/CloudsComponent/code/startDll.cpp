#include "NOWAPrecompiled.h"
#include "CloudsComponent.h"

// Plugin Code
NOWA::CloudsComponent* pCloudsComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pCloudsComponent = new NOWA::CloudsComponent();
	Ogre::Root::getSingleton().installPlugin(pCloudsComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pCloudsComponent);
	delete pCloudsComponent;
	pCloudsComponent = static_cast<NOWA::CloudsComponent*>(0);
}