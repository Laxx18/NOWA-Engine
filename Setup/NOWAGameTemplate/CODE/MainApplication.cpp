#include "NOWAPrecompiled.h"
#include "MainApplication.h"
#include "main/AppStateManager.h"
#include "GameState.h"
#include "main/Core.h"

#if OGRE_PLATFORM == OGRE_PLATFORM_WIN32
#include "../res/resource.h"
#endif

MainApplication::MainApplication()
{
}

MainApplication::~MainApplication()
{
	// Applictation state manager must always be deleted before core will be deleted in order to avoid ugly side effects
	if (NOWA::AppStateManager::getSingletonPtr())
	{
		// delete core singleton
		delete NOWA::AppStateManager::getSingletonPtr();
	}
	if (NOWA::Core::getSingletonPtr())
	{
		// delete core singleton
		delete NOWA::Core::getSingletonPtr();
	}
}

void MainApplication::startSimulation(const Ogre::String& configName)
{
	// Create framework singleton
	new NOWA::Core();

	// Second the application state manager
	new NOWA::AppStateManager();
	// Note: This are special case singletons, since they are created and deleted manually, to avoid side effects when e.g. core would be else maybe deleted before AppStateManager

	// Feed core configuration with some information
	NOWA::CoreConfiguration coreConfiguration;
	coreConfiguration.configName = "MysticLaxGraphics.cfg"; // transmitted via args in main, since may variate when used network scenario
	coreConfiguration.wndTitle = "MysticLax";
	coreConfiguration.resourcesName = "MysticLax.cfg";
	// Initialize ogre
	bool isInitializedCorrectly = NOWA::Core::getSingletonPtr()->initialize(coreConfiguration);
	if (false == isInitializedCorrectly)
	{
		return;
	}

	// Add application icon
	NOWA::Core::getSingletonPtr()->createApplicationIcon(IDI_ICON1);

	Ogre::LogManager::getSingletonPtr()->logMessage("Mystic Lax initialized!");

	NOWA::AppStateManager::restrictFPS(true);

	// Create states
	// Attention: always use NOWA:: + name of the state
	GameState::create(NOWA::AppStateManager::getSingletonPtr(), "GameState", "GameState");

	// Lets start with the Game
#ifdef _DEBUG
	NOWA::AppStateManager::getSingletonPtr()->start("DesignState", false, NOWA::AppStateManager::RESTRICTED);
#else
	NOWA::AppStateManager::getSingletonPtr()->start("DesignState", false, NOWA::AppStateManager::RESTRICTED_INTERPOLATED);
#endif
}