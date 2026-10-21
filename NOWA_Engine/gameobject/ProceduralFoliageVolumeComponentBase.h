#ifndef PROCEDURAL_FOLIAGE_COMPONENT_BASE_H
#define PROCEDURAL_FOLIAGE_COMPONENT_BASE_H

#include "GameObjectComponent.h"

namespace NOWA
{

	class EXPORTED ProceduralFoliageVolumeComponentBase : public GameObjectComponent
	{
	public:
        virtual void setDistanceMultiplier(Ogre::Real distanceMulitplier) = 0;
	};

}; //namespace end

#endif