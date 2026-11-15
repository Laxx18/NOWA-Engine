#include "NOWAPrecompiled.h"
#include "RideSliderComponent.h"

// Plugin Code
NOWA::RideSliderComponent* pRideSliderComponent;

extern "C" EXPORTED void dllStartPlugin()
{
	pRideSliderComponent = new NOWA::RideSliderComponent();
	Ogre::Root::getSingleton().installPlugin(pRideSliderComponent, nullptr);
}

extern "C" EXPORTED void dllStopPlugin()
{
	Ogre::Root::getSingleton().uninstallPlugin(pRideSliderComponent);
	delete pRideSliderComponent;
	pRideSliderComponent = static_cast<NOWA::RideSliderComponent*>(0);
}