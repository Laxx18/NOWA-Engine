#include "NOWAPrecompiled.h"
#include "WaterSurface2DComponent.h"

// Plugin Code
NOWA::WaterSurface2DComponent* pWaterSurface2DComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pWaterSurface2DComponent = new NOWA::WaterSurface2DComponent();
	Ogre::Root::getSingleton().installPlugin(pWaterSurface2DComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pWaterSurface2DComponent);
	delete pWaterSurface2DComponent;
	pWaterSurface2DComponent = static_cast<NOWA::WaterSurface2DComponent*>(0);
}