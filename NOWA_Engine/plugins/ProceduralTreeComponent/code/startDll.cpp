#include "NOWAPrecompiled.h"
#include "ProceduralTreeComponent.h"

// Plugin Code
NOWA::ProceduralTreeComponent* pProceduralTreeComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pProceduralTreeComponent = new NOWA::ProceduralTreeComponent();
	Ogre::Root::getSingleton().installPlugin(pProceduralTreeComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pProceduralTreeComponent);
	delete pProceduralTreeComponent;
	pProceduralTreeComponent = static_cast<NOWA::ProceduralTreeComponent*>(0);
}