#include "NOWAPrecompiled.h"
#include "PlanetDigComponent.h"

// Plugin Code
NOWA::PlanetDigComponent* pPlanetDigComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pPlanetDigComponent = new NOWA::PlanetDigComponent();
	Ogre::Root::getSingleton().installPlugin(pPlanetDigComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pPlanetDigComponent);
	delete pPlanetDigComponent;
	pPlanetDigComponent = static_cast<NOWA::PlanetDigComponent*>(0);
}