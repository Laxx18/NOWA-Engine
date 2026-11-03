#include "NOWAPrecompiled.h"
#include "PhysicsCrumbleComponent.h"

// Plugin Code
NOWA::PhysicsCrumbleComponent* pPhysicsCrumbleComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pPhysicsCrumbleComponent = new NOWA::PhysicsCrumbleComponent();
	Ogre::Root::getSingleton().installPlugin(pPhysicsCrumbleComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pPhysicsCrumbleComponent);
	delete pPhysicsCrumbleComponent;
	pPhysicsCrumbleComponent = static_cast<NOWA::PhysicsCrumbleComponent*>(0);
}