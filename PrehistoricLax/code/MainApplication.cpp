#include "NOWAPrecompiled.h"
#include "MainApplication.h"
#include "main/AppStateManager.h"
#include "PresentsState.h"
#include "CreditsState.h"
#include "IntroState.h"
#include "MenuState.h"
#include "LoadMenuState.h"
#include "ConfigurationState.h"
#include "PrehistoryState.h"
#include "Level1SectorState.h"
#include "EvilMagicState.h"
#include "BehindTheScenesLevel5State.h"
#include "BehindTheScenesLevel10State.h"
#include "BehindTheScenesLevel38State.h"
#include "BehindTheScenesLevel42State.h"
#include "BehindTheScenesLevel42SpaceState.h"
#include "GameState.h"
#include "main/Core.h"
#include "modules/GraphicsModule.h"

#if OGRE_PLATFORM == OGRE_PLATFORM_WIN32
#include "../res/resource.h"
#endif

MainApplication::MainApplication()
	: renderInitialized(false)
{
}

MainApplication::~MainApplication()
{
	if (NOWA::AppStateManager::getSingletonPtr())
	{
		delete NOWA::AppStateManager::getSingletonPtr();
	}

	NOWA::GraphicsModule::getInstance()->doCleanup();

	if (NOWA::Core::getSingletonPtr())
	{
		delete NOWA::Core::getSingletonPtr();
	}
}

void MainApplication::startSimulation(const Ogre::String& graphicsConfigName)
{
	// Create framework singleton
	new NOWA::Core();

	// Second the application state manager
	new NOWA::AppStateManager();

	// The levels are small (2.5D): lowering the shadow far distance buys nothing here, but it is visible as flickering shadows.
	NOWA::AppStateManager::getSingletonPtr()->setAdaptiveQualityEnabled(false);

	// Feed core configuration with some information
	NOWA::CoreConfiguration coreConfiguration;
	if (true == graphicsConfigName.empty())
	{
		coreConfiguration.graphicsConfigName = "PrehistoricLaxGraphics.cfg";
	}
	else
	{
		coreConfiguration.graphicsConfigName = graphicsConfigName;  // transmitted via args in main, since may variate when used network scenario
	}
	coreConfiguration.wndTitle = "PrehistoricLax";
	// Note: The deploy (NOWA-Design -> Edit -> Deploy) writes the same cfg name into the deploy folder, so no switch is necessary anymore
	coreConfiguration.resourcesName = "PrehistoricLax.cfg";
	coreConfiguration.customConfigName = "PrehistoricLaxConfig.xml";
	coreConfiguration.isGame = true;
	// Never show Ogre's configuration dialog (a Win32 dialog is unusable on a Steam Deck and looks unprofessional on PC).
	// If no graphics config exists yet, a default profile is used: desktop resolution, fullscreen, VSync off (the engine paces the frames itself), MSAA if supported.
	// The player changes the settings later in the Configuration menu.
	coreConfiguration.useDefaultGraphicsOptions = true;

	bool isInitializedCorrectly = NOWA::Core::getSingletonPtr()->initialize(coreConfiguration);
	if (false == isInitializedCorrectly)
	{
		return;
	}
	// Add application icon
	NOWA::Core::getSingletonPtr()->createApplicationIcon(IDI_ICON1);

	Ogre::LogManager::getSingletonPtr()->logMessage("TemplateName initialized!");

	// Create states
	// Attention: always use NOWA:: + name of the state if the class is located in the NOWA workspace.
	// If another state shall be used, do e.g.:
	PresentsState::create(NOWA::AppStateManager::getSingletonPtr(), "PresentsState", "PresentsState");
	CreditsState::create(NOWA::AppStateManager::getSingletonPtr(), "CreditsState", "CreditsState");
	IntroState::create(NOWA::AppStateManager::getSingletonPtr(), "IntroState", "IntroState");
	MenuState::create(NOWA::AppStateManager::getSingletonPtr(), "MenuState", "MenuState");
	LoadMenuState::create(NOWA::AppStateManager::getSingletonPtr(), "LoadMenuState", "LoadMenuState");
	ConfigurationState::create(NOWA::AppStateManager::getSingletonPtr(), "ConfigurationState", "ConfigurationState");
	PrehistoryState::create(NOWA::AppStateManager::getSingletonPtr(), "PrehistoryState", "PrehistoryState");
	Level1SectorState::create(NOWA::AppStateManager::getSingletonPtr(), "Level1SectorState", "Level1SectorState");
	EvilMagicState::create(NOWA::AppStateManager::getSingletonPtr(), "EvilMagicState", "EvilMagicState");
	BehindTheScenesLevel5State::create(NOWA::AppStateManager::getSingletonPtr(), "BehindTheScenesLevel5State", "BehindTheScenesLevel5State");
	BehindTheScenesLevel10State::create(NOWA::AppStateManager::getSingletonPtr(), "BehindTheScenesLevel10State", "BehindTheScenesLevel10State");
	BehindTheScenesLevel38State::create(NOWA::AppStateManager::getSingletonPtr(), "BehindTheScenesLevel38State", "BehindTheScenesLevel38State");
	BehindTheScenesLevel42State::create(NOWA::AppStateManager::getSingletonPtr(), "BehindTheScenesLevel42State", "BehindTheScenesLevel42State");
	BehindTheScenesLevel42SpaceState::create(NOWA::AppStateManager::getSingletonPtr(), "BehindTheScenesLevel42SpaceState", "BehindTheScenesLevel42SpaceState");
	GameState::create(NOWA::AppStateManager::getSingletonPtr(), "GameState", "GameState");

	// Lets start with the Game
	NOWA::AppStateManager::getSingletonPtr()->start("IntroState", false);
}
