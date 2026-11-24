#include "NOWAPrecompiled.h"
#include "RopeBridgeComponent.h"

// Plugin Code
NOWA::RopeBridgeComponent* pRopeBridgeComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pRopeBridgeComponent = new NOWA::RopeBridgeComponent();
	Ogre::Root::getSingleton().installPlugin(pRopeBridgeComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pRopeBridgeComponent);
	delete pRopeBridgeComponent;
	pRopeBridgeComponent = static_cast<NOWA::RopeBridgeComponent*>(0);
}