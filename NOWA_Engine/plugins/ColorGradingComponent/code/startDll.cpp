#include "NOWAPrecompiled.h"
#include "ColorGradingComponent.h"

// Plugin Code
NOWA::ColorGradingComponent* pColorGradingComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pColorGradingComponent = new NOWA::ColorGradingComponent();
	Ogre::Root::getSingleton().installPlugin(pColorGradingComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pColorGradingComponent);
	delete pColorGradingComponent;
	pColorGradingComponent = static_cast<NOWA::ColorGradingComponent*>(0);
}