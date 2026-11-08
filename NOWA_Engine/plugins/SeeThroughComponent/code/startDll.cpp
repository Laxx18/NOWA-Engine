#include "NOWAPrecompiled.h"
#include "SeeThroughComponent.h"

// Plugin Code
NOWA::SeeThroughComponent* pSeeThroughComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pSeeThroughComponent = new NOWA::SeeThroughComponent();
	Ogre::Root::getSingleton().installPlugin(pSeeThroughComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pSeeThroughComponent);
	delete pSeeThroughComponent;
	pSeeThroughComponent = static_cast<NOWA::SeeThroughComponent*>(0);
}