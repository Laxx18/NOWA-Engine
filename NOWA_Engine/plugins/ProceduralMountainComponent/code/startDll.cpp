#include "NOWAPrecompiled.h"
#include "ProceduralMountainComponent.h"

// Plugin Code
NOWA::ProceduralMountainComponent* pProceduralMountainComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pProceduralMountainComponent = new NOWA::ProceduralMountainComponent();
	Ogre::Root::getSingleton().installPlugin(pProceduralMountainComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pProceduralMountainComponent);
	delete pProceduralMountainComponent;
	pProceduralMountainComponent = static_cast<NOWA::ProceduralMountainComponent*>(0);
}