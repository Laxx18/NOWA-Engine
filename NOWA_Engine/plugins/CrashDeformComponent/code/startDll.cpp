#include "NOWAPrecompiled.h"
#include "CrashDeformComponent.h"

// Plugin Code
NOWA::CrashDeformComponent* pCrashDeformComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pCrashDeformComponent = new NOWA::CrashDeformComponent();
	Ogre::Root::getSingleton().installPlugin(pCrashDeformComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pCrashDeformComponent);
	delete pCrashDeformComponent;
	pCrashDeformComponent = static_cast<NOWA::CrashDeformComponent*>(0);
}