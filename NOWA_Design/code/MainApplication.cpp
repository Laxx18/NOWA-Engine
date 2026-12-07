#include "NOWAPrecompiled.h"
#include "MainApplication.h"
#include "DesignState.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "modules/GraphicsModule.h"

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
        delete NOWA::AppStateManager::getSingletonPtr();
    }

    NOWA::GraphicsModule::getInstance()->doCleanup();

    if (NOWA::Core::getSingletonPtr())
    {
        delete NOWA::Core::getSingletonPtr();
    }
}

void MainApplication::startSimulation(const Ogre::String& configName)
{
    this->configName = configName;

    // Create framework singleton
    new NOWA::Core();

    // Second the application state manager
    new NOWA::AppStateManager();
    // Note: This are special case singletons, since they are created and deleted manually, to avoid side effects when e.g. core would be else maybe deleted before AppStateManager

    // Feed core configuration with some information
    NOWA::CoreConfiguration coreConfiguration;
    coreConfiguration.graphicsConfigName = this->configName; // transmitted via args in main, since may variate when used network scenario
    coreConfiguration.wndTitle = "NOWA_Design";
    coreConfiguration.resourcesName = "NOWA_Design.cfg";
    coreConfiguration.customConfigName = "defaultConfig.xml";
    coreConfiguration.isGame = false;

    bool isInitializedCorrectly = NOWA::Core::getSingletonPtr()->initialize(coreConfiguration);
    if (false == isInitializedCorrectly)
    {
        return;
    }

    NOWA::Core::getSingletonPtr()->createApplicationIcon(IDI_ICON1);

    Ogre::LogManager::getSingletonPtr()->logMessage("Simulation initialized!");

    // Create states
    // Attention: always use NOWA:: + name of the state
    DesignState::create(NOWA::AppStateManager::getSingletonPtr(), "DesignState", "DesignState");

    // The editor shows the shadow far distance of the scene (project settings). With adaptive quality it was overwritten with 500/300/150/80,
    // so shadow settings could not be judged in the editor.
    NOWA::AppStateManager::getSingletonPtr()->setAdaptiveQualityEnabled(false);

    // Lets start with the Design state
    NOWA::AppStateManager::getSingletonPtr()->start("DesignState", false);
}