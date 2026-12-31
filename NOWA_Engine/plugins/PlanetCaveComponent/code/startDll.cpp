#include "NOWAPrecompiled.h"
#include "PlanetCaveComponent.h"

// Plugin Code
NOWA::PlanetCaveComponent* pPlanetCaveComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pPlanetCaveComponent = new NOWA::PlanetCaveComponent();
	Ogre::Root::getSingleton().installPlugin(pPlanetCaveComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pPlanetCaveComponent);
	delete pPlanetCaveComponent;
	pPlanetCaveComponent = static_cast<NOWA::PlanetCaveComponent*>(0);
}