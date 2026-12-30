#include "NOWAPrecompiled.h"
#include "ContactShadowComponent.h"

// Plugin Code
NOWA::ContactShadowComponent* pContactShadowComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pContactShadowComponent = new NOWA::ContactShadowComponent();
	Ogre::Root::getSingleton().installPlugin(pContactShadowComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pContactShadowComponent);
	delete pContactShadowComponent;
	pContactShadowComponent = static_cast<NOWA::ContactShadowComponent*>(0);
}