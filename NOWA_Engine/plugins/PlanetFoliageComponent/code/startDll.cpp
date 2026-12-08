#include "NOWAPrecompiled.h"
#include "PlanetFoliageComponent.h"

// Plugin Code
NOWA::PlanetFoliageComponent* pPlanetFoliageComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pPlanetFoliageComponent = new NOWA::PlanetFoliageComponent();
	Ogre::Root::getSingleton().installPlugin(pPlanetFoliageComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pPlanetFoliageComponent);
	delete pPlanetFoliageComponent;
	pPlanetFoliageComponent = static_cast<NOWA::PlanetFoliageComponent*>(0);
}