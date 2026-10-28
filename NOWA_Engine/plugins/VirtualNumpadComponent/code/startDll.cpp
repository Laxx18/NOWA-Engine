#include "NOWAPrecompiled.h"
#include "VirtualNumpadComponent.h"

// Plugin Code
NOWA::VirtualNumpadComponent* pVirtualNumpadComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pVirtualNumpadComponent = new NOWA::VirtualNumpadComponent();
	Ogre::Root::getSingleton().installPlugin(pVirtualNumpadComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pVirtualNumpadComponent);
	delete pVirtualNumpadComponent;
	pVirtualNumpadComponent = static_cast<NOWA::VirtualNumpadComponent*>(0);
}