#include "NOWAPrecompiled.h"
#include "GroundAlignComponent.h"

// Plugin Code
NOWA::GroundAlignComponent* pGroundAlignComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pGroundAlignComponent = new NOWA::GroundAlignComponent();
	Ogre::Root::getSingleton().installPlugin(pGroundAlignComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pGroundAlignComponent);
	delete pGroundAlignComponent;
	pGroundAlignComponent = static_cast<NOWA::GroundAlignComponent*>(0);
}