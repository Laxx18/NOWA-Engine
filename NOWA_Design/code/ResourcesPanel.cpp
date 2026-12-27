#include "NOWAPrecompiled.h"
#include "ResourcesPanel.h"
#include "GuiEvents.h"
#include "MyGUIHelper.h"
#include "ProjectManager.h"
#include "TreeControl/TreeControl.h"
#include "TreeControl/TreeControlItem.h"
#include "main/EventManager.h"
#include "modules/GameProgressModule.h"

#include <atomic>
#include <filesystem>

namespace
{
    // See ResourcesPanelGameObjects::handleRefreshGameObjectsPanel: true while a rebuild of the game objects tree is enqueued and has not run yet.
    std::atomic<bool> gameObjectsTreeRebuildPending(false);
}

ResourcesPanel::ResourcesPanel(const MyGUI::FloatCoord& coords) :
    BaseLayout("ResourcesPanelView.layout"),
    editorManager(nullptr),
    resourcesPanelView1(nullptr),
    resourcesPanelView2(nullptr),
    resourcesPanelView3(nullptr),
    resourcesPanelView4(nullptr),
    resourcesPanelMeshes(nullptr),
	resourcesPanelMeshPreview(nullptr),
    resourcesPanelGameObjects(nullptr),
    resourcesPanelDataBlocks(nullptr),
    resourcesPanelTextures(nullptr),
    resourcesPanelProject(nullptr),
    resourcesPanelLuaScript(nullptr),
    resourcesPanelPlugins(nullptr)
{
    // Strategy as follows:
    // - In ResourcesPanelView.layout, there are two tab items, each one with a named scrollviewer
    // - A scroll viewer represents the view container for a list of panels
    // - All scroll viewer are belonging to one base ResourcesPanelView layout
    // - So two resourcesPanelView's are created resourcesPanelView1, resourcesPanelView2
    // - Each one is assigned with the corresponding names scroll viewer: resources1ScrollView, resources2ScrollView
    // - Now its possible to add panels to the wished resourcesPanel, to group them in tab items!

    this->mMainWidget->setRealCoord(coords);
    assignBase(this->resourcesPanelView1, "resources1ScrollView");

    this->resourcesPanelMeshes = new ResourcesPanelMeshes();
    this->resourcesPanelView1->addItem(this->resourcesPanelMeshes);
    // Preview of the mesh selected in the meshes tree or of the game object selected in the game objects tree
	this->resourcesPanelMeshPreview = new ResourcesPanelMeshPreview();
	this->resourcesPanelView1->addItem(this->resourcesPanelMeshPreview);

    this->resourcesPanelGameObjects = new ResourcesPanelGameObjects();
    this->resourcesPanelView1->addItem(this->resourcesPanelGameObjects);

    this->resourcesPanelMeshes->setMeshPreview(this->resourcesPanelMeshPreview);
    this->resourcesPanelGameObjects->setMeshPreview(this->resourcesPanelMeshPreview);

    assignBase(this->resourcesPanelView2, "resources2ScrollView");
    this->resourcesPanelDataBlocks = new ResourcesPanelDataBlocks();
    this->resourcesPanelView2->addItem(this->resourcesPanelDataBlocks);

    this->resourcesPanelTextures = new ResourcesPanelTextures();
    this->resourcesPanelView2->addItem(this->resourcesPanelTextures);

    assignBase(this->resourcesPanelView3, "resources3ScrollView");
    this->resourcesPanelProject = new ResourcesPanelProject();
    this->resourcesPanelView3->addItem(this->resourcesPanelProject);

    this->resourcesPanelLuaScript = new ResourcesPanelLuaScript();
    this->resourcesPanelView3->addItem(this->resourcesPanelLuaScript);

    assignBase(this->resourcesPanelView4, "resources4ScrollView");
    this->resourcesPanelPlugins = new ResourcesPanelPlugins();
    this->resourcesPanelView4->addItem(this->resourcesPanelPlugins);
}

void ResourcesPanel::setEditorManager(NOWA::EditorManager* editorManager)
{
    this->editorManager = editorManager;
    this->resourcesPanelMeshes->setEditorManager(this->editorManager);
	this->resourcesPanelMeshPreview->setEditorManager(this->editorManager);
    this->resourcesPanelGameObjects->setEditorManager(this->editorManager);
    this->resourcesPanelDataBlocks->setEditorManager(this->editorManager);
    this->resourcesPanelTextures->setEditorManager(this->editorManager);
    this->resourcesPanelProject->setEditorManager(this->editorManager);
    this->resourcesPanelLuaScript->setEditorManager(this->editorManager);
    this->resourcesPanelPlugins->setEditorManager(this->editorManager);
}

void ResourcesPanel::setProjectManager(ProjectManager* projectManager)
{
    this->resourcesPanelProject->setProjectManager(projectManager);
    this->resourcesPanelLuaScript->setProjectManager(projectManager);
    this->resourcesPanelPlugins->setProjectManager(projectManager);
}

void ResourcesPanel::destroyContent(void)
{
    // Threadsafe from the outside
    this->resourcesPanelView1->removeAllItems();

    if (this->resourcesPanelMeshes)
    {
        delete this->resourcesPanelMeshes;
        this->resourcesPanelMeshes = nullptr;
    }
	if (this->resourcesPanelMeshPreview)
	{
		delete this->resourcesPanelMeshPreview;
		this->resourcesPanelMeshPreview = nullptr;
	}
    if (this->resourcesPanelGameObjects)
    {
        delete this->resourcesPanelGameObjects;
        this->resourcesPanelGameObjects = nullptr;
    }

    this->resourcesPanelView2->removeAllItems();

    if (this->resourcesPanelDataBlocks)
    {
        delete this->resourcesPanelDataBlocks;
        this->resourcesPanelDataBlocks = nullptr;
    }
    if (this->resourcesPanelTextures)
    {
        delete this->resourcesPanelTextures;
        this->resourcesPanelTextures = nullptr;
    }

    this->resourcesPanelView3->removeAllItems();

    if (this->resourcesPanelProject)
    {
        delete this->resourcesPanelProject;
        this->resourcesPanelProject = nullptr;
    }

    if (this->resourcesPanelLuaScript)
    {
        delete this->resourcesPanelLuaScript;
        this->resourcesPanelLuaScript = nullptr;
    }

    this->resourcesPanelView4->removeAllItems();

    if (this->resourcesPanelPlugins)
    {
        delete this->resourcesPanelPlugins;
        this->resourcesPanelPlugins = nullptr;
    }
}

void ResourcesPanel::setVisible(bool show)
{
    this->mMainWidget->setVisible(show);
}

void ResourcesPanel::refresh(void)
{
    this->resourcesPanelGameObjects->refresh("");
}

void ResourcesPanel::clear(void)
{
    this->resourcesPanelMeshes->clear();
    this->resourcesPanelGameObjects->clear();
    this->resourcesPanelDataBlocks->clear();
    // this->resourcesPanelTextures->clear();
}

/////////////////////////////////////////////////////////////////////////////

ResourcesPanelMeshes::ResourcesPanelMeshes() : BasePanelViewItem("ResourcesPanel.layout"), editorManager(nullptr), meshesTree(nullptr), imageBox(nullptr)
{
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ResourcesPanelMeshes::handleRefreshMeshResources), NOWA::EventDataRefreshMeshResources::getStaticEventType());
}

void ResourcesPanelMeshes::setEditorManager(NOWA::EditorManager* editorManager)
{
    this->editorManager = editorManager;
}

void ResourcesPanelMeshes::setMeshPreview(ResourcesPanelMeshPreview* meshPreview)
{
    this->meshPreview = meshPreview;
}

void ResourcesPanelMeshes::initialise()
{
    mPanelCell->setCaption("Meshes");
    mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
    mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());

    assignWidget(this->meshesTree, "Tree");
    assignWidget(this->imageBox, "previewImage");
    this->meshesTree->eventTreeNodePrepare += newDelegate(this, &ResourcesPanelMeshes::notifyTreeNodePrepare);
    this->meshesTree->eventTreeNodeSelected += newDelegate(this, &ResourcesPanelMeshes::notifyTreeNodeSelected);

    assignWidget(this->resourcesSearchEdit, "ResourcesSearchEdit");
    this->resourcesSearchEdit->setTextAlign(MyGUI::Align::Left | MyGUI::Align::Top);
    this->resourcesSearchEdit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
    this->resourcesSearchEdit->setEditStatic(false);
    this->resourcesSearchEdit->setEditReadOnly(false);
    this->resourcesSearchEdit->eventEditTextChange += MyGUI::newDelegate(this, &ResourcesPanelMeshes::editTextChange);

    this->imageBox->setVisible(false);

    this->loadMeshes("");
}

void ResourcesPanelMeshes::shutdown()
{
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ResourcesPanelMeshes::handleRefreshMeshResources), NOWA::EventDataRefreshMeshResources::getStaticEventType());

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->meshesTree->eventTreeNodePrepare -= newDelegate(this, &ResourcesPanelMeshes::notifyTreeNodePrepare);
        this->meshesTree->eventTreeNodeSelected -= newDelegate(this, &ResourcesPanelMeshes::notifyTreeNodeSelected);

        BaseLayout::shutdown();
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ResourcesPanelMeshes::shutdown");
}

void ResourcesPanelMeshes::editTextChange(MyGUI::Widget* sender)
{
    MyGUI::EditBox* editBox = static_cast<MyGUI::EditBox*>(sender);

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, editBox]()
    {
        // Start a new search each time for resources that do match the search caption string
        this->autoCompleteSearch.reset();
        this->clear();

        this->loadMeshes(editBox->getOnlyText());
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelMeshes::editTextChange");
}

void ResourcesPanelMeshes::handleRefreshMeshResources(NOWA::EventDataPtr eventData)
{
    // Wait will block for ever, have no idea why
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->clear();
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelMeshes::handleRefreshMeshResources");
}

void ResourcesPanelMeshes::loadMeshes(const Ogre::String& filter)
{
    MyGUI::TreeControl::Node* root = this->meshesTree->getRoot();
    root->removeAll();

    MyGUI::TreeControl::Node* parent = nullptr;
    MyGUI::TreeControl::Node* child = nullptr;

    // Other treatment, if the user searches for a resource
    if (true == filter.empty())
    {
        // Add other resource group for plane, light, etc.
        parent = new MyGUI::TreeControl::Node("Other Resources", "Data");
        // Add plane separatly
        {
            child = new MyGUI::TreeControl::Node("Plane", "Data");
            parent->add(child);
        }
        // Add mirror separatly
        {
            child = new MyGUI::TreeControl::Node("Mirror", "Data");
            parent->add(child);
        }
        // Add directional light
        {
            child = new MyGUI::TreeControl::Node("Light (Directional)", "Data");
            parent->add(child);
        }
        // Add spot light
        {
            child = new MyGUI::TreeControl::Node("Light (Spot)", "Data");
            parent->add(child);
        }
        // Add point light
        {
            child = new MyGUI::TreeControl::Node("Light (Point)", "Data");
            parent->add(child);
        }
        // Add area light
        {
            child = new MyGUI::TreeControl::Node("Light (Area)", "Data");
            parent->add(child);
        }
        // Add Camera
        {
            child = new MyGUI::TreeControl::Node("Camera", "Data");
            parent->add(child);
        }
        // Add Minimap
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("MinimapComponent"))
            {
                child = new MyGUI::TreeControl::Node("Minimap", "Data");
                parent->add(child);
            }
        }
        // Add Reflection Camera
        {
            child = new MyGUI::TreeControl::Node("Reflection Camera", "Data");
            parent->add(child);
        }
        // Add Node
        {
            child = new MyGUI::TreeControl::Node("Node", "Data");
            parent->add(child);
        }
        // Add Lines
        {
            child = new MyGUI::TreeControl::Node("Lines", "Data");
            parent->add(child);
        }
        // Add ManualObject
        {
            child = new MyGUI::TreeControl::Node("ManualObject", "Data");
            parent->add(child);
        }
        // Add Rectangle
        {
            child = new MyGUI::TreeControl::Node("Rectangle", "Data");
            parent->add(child);
        }
        // Add Decal
        {
            child = new MyGUI::TreeControl::Node("Decal", "Data");
            parent->add(child);
        }
        // Add Ocean
        {
            child = new MyGUI::TreeControl::Node("Ocean", "Data");
            parent->add(child);
        }
        // Add Terra
        {
            child = new MyGUI::TreeControl::Node("Terra", "Data");
            parent->add(child);
        }
        // Add Maze
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralMazeComponent"))
            {
                child = new MyGUI::TreeControl::Node("Maze", "Data");
                parent->add(child);
            }
        }
        // Add Wall
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralWallComponent"))
            {
                child = new MyGUI::TreeControl::Node("Wall", "Data");
                parent->add(child);
            }
        }
        // Add Road
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralRoadComponent"))
            {
                child = new MyGUI::TreeControl::Node("Road", "Data");
                parent->add(child);
            }
        }
        // Add Dungeon
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralDungeonComponent"))
            {
                child = new MyGUI::TreeControl::Node("Dungeon", "Data");
                parent->add(child);
            }
        }
        // Add Procedural City
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralCityComponent"))
            {
                child = new MyGUI::TreeControl::Node("City", "Data");
                parent->add(child);
            }
        }
        // Add Platform Boundary
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralPlatformBoundaryComponent"))
            {
                child = new MyGUI::TreeControl::Node("Platform Boundary", "Data");
                parent->add(child);
            }
        }
        // Add Platform
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralPlatformComponent"))
            {
                child = new MyGUI::TreeControl::Node("Platform", "Data");
                parent->add(child);
            }
        }
        // Add Platform Thorn
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralThornComponent"))
            {
                child = new MyGUI::TreeControl::Node("Platform Thorn", "Data");
                parent->add(child);
            }
        }
        // Add Platform Block
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralBlockComponent"))
            {
                child = new MyGUI::TreeControl::Node("Platform Block", "Data");
                parent->add(child);
            }
        }
        // Add Platform Pipe
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralPipeComponent"))
            {
                child = new MyGUI::TreeControl::Node("Pipe", "Data");
                parent->add(child);
            }
        }
        // Add Platform Conveyor
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralConveyorLoopComponent"))
            {
                child = new MyGUI::TreeControl::Node("Platform Conveyor", "Data");
                parent->add(child);
            }
        }
        // Add Decor Band
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralDecorBandComponent"))
            {
                child = new MyGUI::TreeControl::Node("Decor Band", "Data");
                parent->add(child);
            }
        }

        // Add Flow Curtain
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralFlowCurtainComponent"))
            {
                child = new MyGUI::TreeControl::Node("Flow Curtain", "Data");
                parent->add(child);
            }
        }
        // Add Mountain
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralMountainComponent"))
            {
                child = new MyGUI::TreeControl::Node("Mountain", "Data");
                parent->add(child);
            }
        }
        // Add Tree
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralTreeComponent"))
            {
                child = new MyGUI::TreeControl::Node("Tree", "Data");
                parent->add(child);
            }
        }
        // Add Geometry
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralGeometryComponent"))
            {
                child = new MyGUI::TreeControl::Node("Geometry", "Data");
                parent->add(child);
            }
        }
        // Add Stairs
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("ProceduralStairsComponent"))
            {
                child = new MyGUI::TreeControl::Node("Stairs", "Data");
                parent->add(child);
            }
        }
        // Add Planet Terra
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("PlanetTerraComponent"))
            {
                child = new MyGUI::TreeControl::Node("Planet Terra", "Data");
                parent->add(child);
            }
        }
        // Add River
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("RiverComponent"))
            {
                child = new MyGUI::TreeControl::Node("River", "Data");
                parent->add(child);
            }
        }
        // Add Planet Minimap
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("PlanetMinimapComponent"))
            {
                child = new MyGUI::TreeControl::Node("Planet Minimap", "Data");
                parent->add(child);
            }
        }
        // Add Planet Sun
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("PlanetSunComponent"))
            {
                child = new MyGUI::TreeControl::Node("Planet Sun", "Data");
                parent->add(child);
            }
        }
        // Add Universum
        {
            if (NOWA::GameObjectFactory::getInstance()->getComponentFactory()->hasComponent("UniversumComponent"))
            {
                child = new MyGUI::TreeControl::Node("Universum", "Data");
                parent->add(child);
            }
        }
        root->add(parent);
    }

    Ogre::StringVector groups = Ogre::ResourceGroupManager::getSingletonPtr()->getResourceGroups();
    std::vector<Ogre::String>::iterator groupIt = groups.begin();
    while (groupIt != groups.end())
    {
        Ogre::String groupName = (*groupIt);
        if (groupName != "Essential" && groupName != "General" && groupName != "PostProcessing" && groupName != "Hlms" && groupName != "NOWA" && groupName != "Internal" && groupName != "AutoDetect" && groupName != "Lua")
        {

            Ogre::StringVectorPtr dirs = Ogre::ResourceGroupManager::getSingletonPtr()->findResourceNames((*groupIt), "*.mesh");
            std::vector<Ogre::String>::iterator meshIt = dirs->begin();
            if (true == filter.empty())
            {
                if (dirs->begin() != dirs->end())
                {
                    parent = new MyGUI::TreeControl::Node(groupName, "Data");
                    // pNode->setData(PairFileInfo(gMediaBase, *item));
                    root->add(parent);
                }
            }

            while (meshIt != dirs->end())
            {
                if (true == filter.empty())
                {
                    child = new MyGUI::TreeControl::Node((*meshIt), "Data");

                    parent->add(child);
                }
                else
                {
                    // Add resource to the search
                    this->autoCompleteSearch.addSearchText((*meshIt));
                }
                ++meshIt;
            }
        }
        ++groupIt;
    }

    if (false == filter.empty())
    {
        // Get the matched results and add to tree
        auto matchedResources = this->autoCompleteSearch.findMatchedItemWithInText(filter);

        for (size_t i = 0; i < matchedResources.getResults().size(); i++)
        {
            Ogre::String resourceName = matchedResources.getResults()[i].getMatchedItemText();
            child = new MyGUI::TreeControl::Node(resourceName, "Data");

            root->add(child);
        }
    }
}

void ResourcesPanelMeshes::clear(void)
{
    MyGUI::TreeControl::Node* root = this->meshesTree->getRoot();
    root->removeAll();

    this->loadMeshes("");
}

void ResourcesPanelMeshes::notifyTreeNodeSelected(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node)
{
    if (nullptr == node)
    {
        return;
    }

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, node]()
    {
        const Ogre::String nodeText = node->getText();
        const auto& registeredTypes = NOWA::GameObjectFactory::getInstance()->getRegisteredTypes();

        for (const auto& pair : registeredTypes)
        {
            if (nodeText == pair.second.displayName)
            {
                this->editorManager->attachOtherResourceToPlaceNode(pair.second.type, pair.first);
                if (nullptr != this->meshPreview)
                {
                    this->meshPreview->clear();
                }
                return;
            }
        }

        if (nodeText.rfind(".mesh") != Ogre::String::npos)
        {
            this->editorManager->attachMeshToPlaceNode(nodeText, NOWA::ITEM, 0);
            if (nullptr != this->meshPreview)
            {
                this->meshPreview->showMesh(nodeText);
            }
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelMeshes::notifyTreeNodeSelected");
}

void ResourcesPanelMeshes::notifyTreeNodePrepare(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node)
{
}

/////////////////////////////////////////////////////////////////////////////

namespace
{
    // Names of the preview resources. There is only one preview panel.
    const Ogre::String MESH_PREVIEW_TEXTURE_NAME = "NOWAMeshPreviewTexture";
    const Ogre::String MESH_PREVIEW_NODE_DEF_NAME = "NOWAMeshPreviewNode";
    const Ogre::String MESH_PREVIEW_WORKSPACE_DEF_NAME = "NOWAMeshPreviewWorkspace";
    const unsigned int MESH_PREVIEW_TEXTURE_SIZE = 512;
    // Start view: a bit from the side and from above, like the usual asset browser thumbnails
    const Ogre::Real MESH_PREVIEW_DEFAULT_YAW = 30.0f;
    const Ogre::Real MESH_PREVIEW_DEFAULT_PITCH = 20.0f;
}

ResourcesPanelMeshPreview::ResourcesPanelMeshPreview() :
    BasePanelViewItem("ResourcesPanelMeshPreview.layout"),
	editorManager(nullptr),
    previewImage(nullptr),
    previewSceneManager(nullptr),
    previewCamera(nullptr),
    previewLight(nullptr),
    lightNode(nullptr),
    rotateNode(nullptr),
    modelNode(nullptr),
    previewItem(nullptr),
    previewTexture(nullptr),
    previewWorkspace(nullptr),
    yawDegree(MESH_PREVIEW_DEFAULT_YAW),
    pitchDegree(MESH_PREVIEW_DEFAULT_PITCH),
    lastMouseX(0),
    lastMouseY(0)
{

}

void ResourcesPanelMeshPreview::setEditorManager(NOWA::EditorManager* editorManager)
{
	this->editorManager = editorManager;
}

void ResourcesPanelMeshPreview::initialise()
{
    mPanelCell->setCaption("Mesh Preview");
	mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());

    assignWidget(this->previewImage, "meshPreviewImage");
	
    this->previewImage->setNeedToolTip(true);
    this->previewImage->setUserString("tooltip", "Mesh preview: drag with the left mouse button to rotate, double click to reset the view");
    this->previewImage->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
    this->previewImage->setPointer("hand");
    this->previewImage->eventMouseButtonPressed += MyGUI::newDelegate(this, &ResourcesPanelMeshPreview::notifyMouseButtonPressed);
    this->previewImage->eventMouseDrag += MyGUI::newDelegate(this, &ResourcesPanelMeshPreview::notifyMouseDrag);
    this->previewImage->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &ResourcesPanelMeshPreview::notifyMouseButtonDoubleClick);
}

void ResourcesPanelMeshPreview::shutdown()
{
	NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        if (nullptr != this->previewImage)
        {
            this->previewImage->eventMouseButtonPressed -= MyGUI::newDelegate(this, &ResourcesPanelMeshPreview::notifyMouseButtonPressed);
            this->previewImage->eventMouseDrag -= MyGUI::newDelegate(this, &ResourcesPanelMeshPreview::notifyMouseDrag);
            this->previewImage->eventMouseButtonDoubleClick -= MyGUI::newDelegate(this, &ResourcesPanelMeshPreview::notifyMouseButtonDoubleClick);
        }

        this->destroyPreviewScene();
        this->previewImage = nullptr;

        BaseLayout::shutdown();
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ResourcesPanelMeshPreview::shutdown");
}

void ResourcesPanelMeshPreview::showMesh(const Ogre::String& meshName)
{
    if (true == NOWA::GraphicsModule::getInstance()->isRenderThread())
    {
        this->showMeshOnRenderThread(meshName);
    }
    else
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, meshName]()
        {
            this->showMeshOnRenderThread(meshName);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelMeshPreview::showMesh");
    }
}

void ResourcesPanelMeshPreview::clear(void)
{
    this->showMesh("");
}

void ResourcesPanelMeshPreview::showMeshOnRenderThread(const Ogre::String& meshName)
{
    if (nullptr == this->previewImage)
    {
        return;
    }

    if (true == meshName.empty())
    {
        this->destroyPreviewItem();
        this->currentMeshName.clear();
        // Nothing to show: stop rendering the preview, the panel keeps the last cleared image
        if (nullptr != this->previewWorkspace)
        {
            this->previewWorkspace->setEnabled(false);
        }
        this->previewImage->setVisible(false);
        return;
    }

    if (meshName == this->currentMeshName && nullptr != this->previewItem)
    {
        return;
}

    this->createPreviewScene();
    this->destroyPreviewItem();

    // Same loading strategy as EditorManager::attachMeshToPlaceNode: v2 mesh first, else import the v1 mesh into a v2 mesh of the same name.
    Ogre::MeshPtr v2Mesh;
    try
    {
        v2Mesh = Ogre::MeshManager::getSingletonPtr()->getByName(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
        if (nullptr == v2Mesh)
        {
            v2Mesh = Ogre::MeshManager::getSingletonPtr()->load(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
        }
        if (nullptr != v2Mesh)
        {
            this->previewItem = this->previewSceneManager->createItem(v2Mesh);
        }
    }
    catch (Ogre::Exception&)
    {
        this->previewItem = nullptr;
    }

    if (nullptr == this->previewItem)
    {
        try
        {
            Ogre::v1::MeshPtr v1Mesh = Ogre::v1::MeshManager::getSingletonPtr()->getByName(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
            if (nullptr == v1Mesh)
            {
                v1Mesh = Ogre::v1::MeshManager::getSingletonPtr()->load(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, Ogre::v1::HardwareBuffer::HBU_STATIC_WRITE_ONLY,
                                                                         Ogre::v1::HardwareBuffer::HBU_STATIC_WRITE_ONLY, true, true);
            }

            if (nullptr != v1Mesh)
            {
                Ogre::MeshPtr importedV2Mesh = Ogre::MeshManager::getSingletonPtr()->getByName(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
                if (nullptr == importedV2Mesh)
                {
                    importedV2Mesh = Ogre::MeshManager::getSingletonPtr()->createByImportingV1(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, v1Mesh.get(), true, true, true);
                }
                if (nullptr != importedV2Mesh)
                {
                    this->previewItem = this->previewSceneManager->createItem(importedV2Mesh);
                }
            }
        }
        catch (Ogre::Exception& exception)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ResourcesPanelMeshPreview] Could not create a preview for mesh: '" + meshName + "': " + exception.getDescription());
            this->previewItem = nullptr;
        }
    }

    if (nullptr == this->previewItem)
    {
        this->currentMeshName.clear();
        this->previewWorkspace->setEnabled(false);
        this->previewImage->setVisible(false);
        return;
    }

    this->previewItem->setName("MeshPreviewItem");
    this->previewItem->setCastShadows(false);

    // Center the mesh in the rotate node, so it turns around its own middle and not around its pivot
    const Ogre::Aabb localAabb = this->previewItem->getLocalAabb();
    this->modelNode->setPosition(-localAabb.mCenter);
    this->modelNode->attachObject(this->previewItem);

    this->currentMeshName = meshName;
    this->yawDegree = MESH_PREVIEW_DEFAULT_YAW;
    this->pitchDegree = MESH_PREVIEW_DEFAULT_PITCH;

    this->fitCamera();
    this->applyRotation();

    this->previewWorkspace->setEnabled(true);
    this->previewImage->setImageTexture(MESH_PREVIEW_TEXTURE_NAME);
    this->previewImage->setVisible(true);
}

void ResourcesPanelMeshPreview::createPreviewScene(void)
{
    if (nullptr != this->previewSceneManager)
    {
        return;
    }

    // Own small scene manager: the preview neither shows up in the level nor gets the level's lights, sky or fog
    this->previewSceneManager = Ogre::Root::getSingletonPtr()->createSceneManager(Ogre::ST_GENERIC, 1, "NOWAMeshPreviewSceneManager");
    this->previewSceneManager->setAmbientLight(Ogre::ColourValue(0.55f, 0.55f, 0.6f), Ogre::ColourValue(0.25f, 0.22f, 0.2f), Ogre::Vector3::UNIT_Y);

    Ogre::SceneNode* rootNode = this->previewSceneManager->getRootSceneNode();

    this->previewLight = this->previewSceneManager->createLight();
    this->lightNode = rootNode->createChildSceneNode(Ogre::SCENE_DYNAMIC);
    this->lightNode->attachObject(this->previewLight);
    this->previewLight->setType(Ogre::Light::LT_DIRECTIONAL);
    this->previewLight->setDiffuseColour(Ogre::ColourValue::White);
    this->previewLight->setSpecularColour(Ogre::ColourValue::White);
    this->previewLight->setPowerScale(Ogre::Math::PI);
    this->previewLight->setDirection(Ogre::Vector3(-0.5f, -1.0f, -0.7f).normalisedCopy());
    this->previewLight->setCastShadows(false);

    this->rotateNode = rootNode->createChildSceneNode(Ogre::SCENE_DYNAMIC);
    this->modelNode = this->rotateNode->createChildSceneNode(Ogre::SCENE_DYNAMIC);

    this->previewCamera = this->previewSceneManager->createCamera("NOWAMeshPreviewCamera");
    this->previewCamera->setAutoAspectRatio(false);
    this->previewCamera->setAspectRatio(1.0f);
    this->previewCamera->setFOVy(Ogre::Degree(40.0f));
    this->previewCamera->setPosition(Ogre::Vector3(0.0f, 0.0f, 10.0f));
    this->previewCamera->lookAt(Ogre::Vector3::ZERO);

    // Render target, square like the image box
    Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
    this->previewTexture = textureManager->findTextureNoThrow(MESH_PREVIEW_TEXTURE_NAME);
    if (nullptr == this->previewTexture)
    {
        this->previewTexture = textureManager->createTexture(MESH_PREVIEW_TEXTURE_NAME, Ogre::GpuPageOutStrategy::Discard, Ogre::TextureFlags::RenderToTexture, Ogre::TextureTypes::Type2D);
        this->previewTexture->setResolution(MESH_PREVIEW_TEXTURE_SIZE, MESH_PREVIEW_TEXTURE_SIZE);
        this->previewTexture->setPixelFormat(Ogre::PFG_RGBA8_UNORM_SRGB);
        this->previewTexture->setNumMipmaps(1u);
        this->previewTexture->scheduleTransitionTo(Ogre::GpuResidency::Resident);
        this->previewTexture->_setNextResidencyStatus(Ogre::GpuResidency::Resident);
    }

    Ogre::CompositorManager2* compositorManager = NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->getCompositorManager();

    // The definitions only reference an input channel, no texture name, so they are created once and kept
    if (false == compositorManager->hasNodeDefinition(MESH_PREVIEW_NODE_DEF_NAME))
    {
        Ogre::CompositorNodeDef* nodeDef = compositorManager->addNodeDefinition(MESH_PREVIEW_NODE_DEF_NAME);
        nodeDef->addTextureSourceName("MeshPreviewRT", 0, Ogre::TextureDefinitionBase::TEXTURE_INPUT);

        nodeDef->setNumTargetPass(1);
        {
            Ogre::CompositorTargetDef* targetDef = nodeDef->addTargetPass("MeshPreviewRT");
            targetDef->setNumPasses(2);
            {
                Ogre::CompositorPassClearDef* passClear = static_cast<Ogre::CompositorPassClearDef*>(targetDef->addPass(Ogre::PASS_CLEAR));
                passClear->mClearColour[0] = Ogre::ColourValue(0.16f, 0.17f, 0.19f, 1.0f);
                passClear->setAllStoreActions(Ogre::StoreAction::Store);
            }
            {
                Ogre::CompositorPassSceneDef* passScene = static_cast<Ogre::CompositorPassSceneDef*>(targetDef->addPass(Ogre::PASS_SCENE));
                passScene->setAllStoreActions(Ogre::StoreAction::Store);
                passScene->mIncludeOverlays = false;
            }
        }
        nodeDef->mapOutputChannel(0, "MeshPreviewRT");
    }

    if (false == compositorManager->hasWorkspaceDefinition(MESH_PREVIEW_WORKSPACE_DEF_NAME))
    {
        Ogre::CompositorWorkspaceDef* workspaceDef = compositorManager->addWorkspaceDefinition(MESH_PREVIEW_WORKSPACE_DEF_NAME);
        workspaceDef->clearAllInterNodeConnections();
        workspaceDef->connectExternal(0, MESH_PREVIEW_NODE_DEF_NAME, 0);
    }

    Ogre::CompositorChannelVec externalChannels(1);
    externalChannels[0] = this->previewTexture;

    // Position 0: rendered before the main workspace, so MyGUI shows the image of this frame
    this->previewWorkspace = compositorManager->addWorkspace(this->previewSceneManager, externalChannels, this->previewCamera, MESH_PREVIEW_WORKSPACE_DEF_NAME, false, 0);
}

void ResourcesPanelMeshPreview::destroyPreviewItem(void)
{
    if (nullptr != this->previewItem && nullptr != this->previewSceneManager)
    {
        if (nullptr != this->modelNode && this->previewItem->isAttached())
        {
            this->modelNode->detachObject(this->previewItem);
        }
        this->previewSceneManager->destroyItem(this->previewItem);
    }
    this->previewItem = nullptr;
}

void ResourcesPanelMeshPreview::destroyPreviewScene(void)
{
    if (nullptr != this->previewImage)
    {
        this->previewImage->setImageTexture("");
        this->previewImage->setVisible(false);
    }

    // MyGUI keeps its own texture object for the name, remove it (see MinimapComponent::removeWorkspace)
    if (nullptr != this->previewTexture && nullptr != MyGUI::RenderManager::getInstancePtr())
    {
        MyGUI::ITexture* myGuiTexture = MyGUI::RenderManager::getInstancePtr()->getTexture(MESH_PREVIEW_TEXTURE_NAME);
        if (nullptr != myGuiTexture)
        {
            static_cast<MyGUI::Ogre2RenderManager*>(MyGUI::RenderManager::getInstancePtr())->removeTexture(myGuiTexture);
        }
    }

    if (nullptr != this->previewWorkspace)
    {
        Ogre::CompositorManager2* compositorManager = NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->getCompositorManager();
        compositorManager->removeWorkspace(this->previewWorkspace);
        this->previewWorkspace = nullptr;
    }

    this->destroyPreviewItem();

    if (nullptr != this->previewTexture)
    {
        Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager()->destroyTexture(this->previewTexture);
        this->previewTexture = nullptr;
    }

    if (nullptr != this->previewSceneManager)
    {
        // Destroys camera, light, nodes
        Ogre::Root::getSingletonPtr()->destroySceneManager(this->previewSceneManager);
        this->previewSceneManager = nullptr;
    }

    this->previewCamera = nullptr;
    this->previewLight = nullptr;
    this->lightNode = nullptr;
    this->rotateNode = nullptr;
    this->modelNode = nullptr;
    this->currentMeshName.clear();
}

void ResourcesPanelMeshPreview::fitCamera(void)
{
    if (nullptr == this->previewItem || nullptr == this->previewCamera)
    {
        return;
    }

    // Bounding sphere around the centered mesh: it fits into the view from every direction, so rotating never cuts it off
    const Ogre::Aabb localAabb = this->previewItem->getLocalAabb();
    Ogre::Real radius = localAabb.mHalfSize.length();
    if (radius < 0.0001f)
    {
        radius = 1.0f;
    }

    const Ogre::Radian halfFov = this->previewCamera->getFOVy() * 0.5f;
    // 10 % margin to the panel border
    const Ogre::Real distance = (radius / Ogre::Math::Sin(halfFov)) * 1.1f;

    this->previewCamera->setNearClipDistance(std::max(distance - radius * 1.5f, distance * 0.01f));
    this->previewCamera->setFarClipDistance(distance + radius * 1.5f);
    this->previewCamera->setPosition(Ogre::Vector3(0.0f, 0.0f, distance));
    this->previewCamera->lookAt(Ogre::Vector3::ZERO);
}

void ResourcesPanelMeshPreview::applyRotation(void)
{
    if (nullptr == this->rotateNode)
    {
        return;
    }

    // Pitch around the camera's right axis (world x), yaw around world y: dragging behaves the same, however the mesh is turned
    const Ogre::Quaternion pitch(Ogre::Degree(this->pitchDegree), Ogre::Vector3::UNIT_X);
    const Ogre::Quaternion yaw(Ogre::Degree(this->yawDegree), Ogre::Vector3::UNIT_Y);
    this->rotateNode->setOrientation(pitch * yaw);
}

void ResourcesPanelMeshPreview::notifyMouseButtonPressed(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id)
{
    this->lastMouseX = left;
    this->lastMouseY = top;
}

void ResourcesPanelMeshPreview::notifyMouseDrag(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id)
{
    if (MyGUI::MouseButton::Left != id)
    {
        return;
    }

    const int deltaX = left - this->lastMouseX;
    const int deltaY = top - this->lastMouseY;
    this->lastMouseX = left;
    this->lastMouseY = top;

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, deltaX, deltaY]()
    {
        this->yawDegree = std::fmod(this->yawDegree + static_cast<Ogre::Real>(deltaX) * 0.5f, 360.0f);
        this->pitchDegree = Ogre::Math::Clamp(this->pitchDegree + static_cast<Ogre::Real>(deltaY) * 0.5f, -89.0f, 89.0f);
        this->applyRotation();
    };
    if (true == NOWA::GraphicsModule::getInstance()->isRenderThread())
    {
        renderCommand();
    }
    else
    {
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelMeshPreview::notifyMouseDrag");
    }
}

void ResourcesPanelMeshPreview::notifyMouseButtonDoubleClick(MyGUI::Widget* sender)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->yawDegree = MESH_PREVIEW_DEFAULT_YAW;
        this->pitchDegree = MESH_PREVIEW_DEFAULT_PITCH;
        this->applyRotation();
    };
    if (true == NOWA::GraphicsModule::getInstance()->isRenderThread())
    {
        renderCommand();
    }
    else
{
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelMeshPreview::notifyMouseButtonDoubleClick");
    }
}

/////////////////////////////////////////////////////////////////////////////

ResourcesPanelGameObjects::ResourcesPanelGameObjects() : BasePanelViewItem("ResourcesPanel.layout"), editorManager(nullptr), gameObjectsTree(nullptr), imageBox(nullptr), ctrlPressed(false), selectAll(false)
{
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ResourcesPanelGameObjects::handleRefreshGameObjectsPanel), EventDataRefreshResourcesPanel::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ResourcesPanelGameObjects::handleRefreshGameObjectsPanel), NOWA::EventDataNewGameObject::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ResourcesPanelGameObjects::handleRefreshGameObjectsPanel), NOWA::EventDataEditorMode::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ResourcesPanelGameObjects::handleGameObjectDeleted), NOWA::EventDataDeleteGameObject::getStaticEventType());
}

void ResourcesPanelGameObjects::setEditorManager(NOWA::EditorManager* editorManager)
{
    this->editorManager = editorManager;
}

void ResourcesPanelGameObjects::setMeshPreview(ResourcesPanelMeshPreview* meshPreview)
{
    this->meshPreview = meshPreview;
}

void ResourcesPanelGameObjects::initialise()
{
    mPanelCell->setCaption("GameObjects");
    mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());

    assignWidget(this->gameObjectsTree, "Tree");
    assignWidget(this->imageBox, "previewImage");
    this->gameObjectsTree->eventTreeNodeSelected += newDelegate(this, &ResourcesPanelGameObjects::notifyTreeNodeSelected);
    this->gameObjectsTree->eventKeyButtonPressed += newDelegate(this, &ResourcesPanelGameObjects::keyButtonPressed);
    this->gameObjectsTree->eventKeyButtonReleased += newDelegate(this, &ResourcesPanelGameObjects::keyButtonReleased);
    this->gameObjectsTree->setSize(MyGUI::IntSize(mWidgetClient->getWidth() - 8, 350));
    this->gameObjectsTree->setMultiSelectMode(true);

    assignWidget(this->resourcesSearchEdit, "ResourcesSearchEdit");
    this->resourcesSearchEdit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
    this->resourcesSearchEdit->setTextAlign(MyGUI::Align::Left | MyGUI::Align::Top);
    this->resourcesSearchEdit->setEditStatic(false);
    this->resourcesSearchEdit->setEditReadOnly(false);
    this->resourcesSearchEdit->eventEditTextChange += MyGUI::newDelegate(this, &ResourcesPanelGameObjects::editTextChange);
    this->resourcesSearchEdit->eventMouseButtonClick += MyGUI::newDelegate(this, &ResourcesPanelGameObjects::onMouseClick);
    this->resourcesSearchEdit->setNeedToolTip(true);
    this->resourcesSearchEdit->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
    this->resourcesSearchEdit->eventMouseLostFocus += MyGUI::newDelegate(this, &ResourcesPanelGameObjects::mouseLostFocus);
    this->resourcesSearchEdit->eventRootMouseChangeFocus += MyGUI::newDelegate(this, &ResourcesPanelGameObjects::mouseRootChangeFocus);

    this->imageBox->setVisible(false);
}

void ResourcesPanelGameObjects::shutdown()
{
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ResourcesPanelGameObjects::handleRefreshGameObjectsPanel), EventDataRefreshResourcesPanel::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ResourcesPanelGameObjects::handleRefreshGameObjectsPanel), NOWA::EventDataNewGameObject::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ResourcesPanelGameObjects::handleRefreshGameObjectsPanel), NOWA::EventDataEditorMode::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ResourcesPanelGameObjects::handleGameObjectDeleted), NOWA::EventDataDeleteGameObject::getStaticEventType());

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->resourcesSearchEdit->eventToolTip -= MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->resourcesSearchEdit->eventMouseLostFocus -= MyGUI::newDelegate(this, &ResourcesPanelGameObjects::mouseLostFocus);
        this->resourcesSearchEdit->eventRootMouseChangeFocus -= MyGUI::newDelegate(this, &ResourcesPanelGameObjects::mouseRootChangeFocus);
        this->resourcesSearchEdit->eventEditTextChange -= MyGUI::newDelegate(this, &ResourcesPanelGameObjects::editTextChange);
        this->resourcesSearchEdit->eventMouseButtonClick -= MyGUI::newDelegate(this, &ResourcesPanelGameObjects::onMouseClick);
        this->gameObjectsTree->eventTreeNodeSelected -= newDelegate(this, &ResourcesPanelGameObjects::notifyTreeNodeSelected);
        this->gameObjectsTree->eventKeyButtonPressed -= newDelegate(this, &ResourcesPanelGameObjects::keyButtonPressed);
        this->gameObjectsTree->eventKeyButtonReleased -= newDelegate(this, &ResourcesPanelGameObjects::keyButtonReleased);

        BaseLayout::shutdown();
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ResourcesPanelGameObjects::shutdown");
}

void ResourcesPanelGameObjects::editTextChange(MyGUI::Widget* sender)
{
    MyGUI::EditBox* editBox = static_cast<MyGUI::EditBox*>(sender);

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, editBox]()
    {
        this->autoCompleteSearch.reset();
        this->clear(); // Blocks until finished

        this->refresh(editBox->getOnlyText());
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelGameObjects::editTextChange");

    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(0.0f);
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(0.0f);
}

void ResourcesPanelGameObjects::mouseLostFocus(MyGUI::Widget* sender, MyGUI::Widget* oldWidget)
{
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);
}

void ResourcesPanelGameObjects::mouseRootChangeFocus(MyGUI::Widget* sender, bool bFocus)
{
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);
}

void ResourcesPanelGameObjects::onMouseClick(MyGUI::Widget* sender)
{
    this->editTextChange(sender);
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);
}

void ResourcesPanelGameObjects::refresh(const Ogre::String& filter)
{
    MyGUI::TreeControl::Node* root = this->gameObjectsTree->getRoot();
    this->gameObjectsTree->setSelection(nullptr); // Dangling mpSelection verhindern, bevor Nodes zerstört werden
    root->removeAll();

    /* auto gameObjects = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();
    for (auto it = gameObjects->cbegin(); it != gameObjects->cend(); ++it)
    {
        NOWA::GameObjectPtr gameObjectPtr = it->second;

        MyGUI::TreeControl::Node* gameObjectNode = new MyGUI::TreeControl::Node(gameObjectPtr->getName(), "Data");
        root->add(gameObjectNode);
    }*/

    bool foundMainGameObjects = false;
    // Group game objects according categories
    auto categories = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getAllCategoriesSoFar();
    for (size_t i = 0; i < categories.size(); i++)
    {
        MyGUI::TreeControl::Node* categoryNode = nullptr;
        if (true == filter.empty())
        {
            categoryNode = new MyGUI::TreeControl::Node(categories[i], "Data");
            categoryNode->setExpanded(true);
        }
        std::pair<std::vector<NOWA::GameObjectPtr>, std::vector<NOWA::GameObjectPtr>> gameObjectData =
            NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromCategorySeparate(categories[i], {"MainGameObject", "SunLight", "MainCamera"});

        // Sort ascending order
        std::sort(gameObjectData.first.begin(), gameObjectData.first.end(),
            [](const NOWA::GameObjectPtr& go1, const NOWA::GameObjectPtr& go2) -> bool
            {
                return go1->getName().compare(go2->getName()) < 0;
            });

        if (false == foundMainGameObjects)
        {
            for (size_t j = 0; j < gameObjectData.second.size(); j++)
            {
                foundMainGameObjects = true;
                NOWA::GameObjectPtr gameObjectPtr = gameObjectData.second[j];
                if (true == filter.empty())
                {
                    MyGUI::TreeControl::Node* gameObjectNode = new MyGUI::TreeControl::Node(gameObjectPtr->getName(), "Data");
                    gameObjectNode->setExpanded(true);
                    categoryNode->add(gameObjectNode);
                }
                else
                {
                    // Adds resource to the search and its id for faster search
                    this->autoCompleteSearch.addSearchText(gameObjectPtr->getName(), Ogre::StringConverter::toString(gameObjectPtr->getId()));
                    // Adds also its components to the search
                    for (auto it = gameObjectPtr->getComponents()->cbegin(); it != gameObjectPtr->getComponents()->cend(); ++it)
                    {
                        this->autoCompleteSearch.addSearchText(std::get<NOWA::COMPONENT>(*it)->getClassName());
                    }
                }
            }
        }

        for (size_t j = 0; j < gameObjectData.first.size(); j++)
        {
            NOWA::GameObjectPtr gameObjectPtr = gameObjectData.first[j];
            if (true == filter.empty())
            {
                MyGUI::TreeControl::Node* gameObjectNode = new MyGUI::TreeControl::Node(gameObjectPtr->getName(), "Data");
                gameObjectNode->setExpanded(true);
                categoryNode->add(gameObjectNode);
            }
            else
            {
                // Adds resource to the search and its id for faster search
                this->autoCompleteSearch.addSearchText(gameObjectPtr->getName(), Ogre::StringConverter::toString(gameObjectPtr->getId()));

                // Adds also its components to the search
                for (auto it = gameObjectPtr->getComponents()->cbegin(); it != gameObjectPtr->getComponents()->cend(); ++it)
                {
                    this->autoCompleteSearch.addSearchText(std::get<NOWA::COMPONENT>(*it)->getClassName());
                }
            }
            /*if (nullptr != this->editorManager)
            {
                for (size_t i = 0; i < this->editorManager->getSelectionManager()->getSelectedGameObjects().size(); i++)
                {
                    if (gameObjectPtr->getId() == this->editorManager->getSelectionManager()->getSelectedGameObjects()[i]->getId())
                    {
                        this->gameObjectsTree->setSelection(gameObjectNode);
                    }
                }
            }*/
        }

        if (true == filter.empty())
        {
            root->add(categoryNode);
        }
    }

    if (false == filter.empty())
    {
        MyGUI::TreeControl::Node* child = nullptr;
        // Get the matched results and add to tree
        auto matchedResources = this->autoCompleteSearch.findMatchedItemWithInText(filter);

        std::set<Ogre::String> tempGameObjectSet;

        for (size_t i = 0; i < matchedResources.getResults().size(); i++)
        {
            Ogre::String resourceName = matchedResources.getResults()[i].getMatchedItemText();
            Ogre::String resourceId = matchedResources.getResults()[i].getUserData();

            // Found gameobject, by id, get it
            if (false == resourceId.empty())
            {
                // Do not allow duplicates later in mygui tree
                const auto foundIt = tempGameObjectSet.find(resourceName);
                if (tempGameObjectSet.cend() == foundIt)
                {
                    child = new MyGUI::TreeControl::Node(resourceName, "Data");
                    root->add(child);
                    tempGameObjectSet.insert(resourceName);
                }
            }
            else
            {
                // Id empty, no direct game object, but component. Hence checks components and gets all game objects which do contain the component class name
                const auto gameObjects = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromComponent(resourceName);

                this->resourcesSearchEdit->setUserString("tooltip", resourceName);

                for (size_t j = 0; j < gameObjects.size(); j++)
                {
                    // Do not allow duplicates later in mygui tree
                    const auto foundIt = tempGameObjectSet.find(gameObjects[j]->getName());
                    if (tempGameObjectSet.cend() == foundIt)
                    {
                        child = new MyGUI::TreeControl::Node(gameObjects[j]->getName(), "Data");
                        root->add(child);
                        tempGameObjectSet.insert(gameObjects[j]->getName());
                    }
                }
            }
        }
    }

    root->setExpanded(true);
}

void ResourcesPanelGameObjects::clear(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        MyGUI::TreeControl::Node* root = this->gameObjectsTree->getRoot();
        if (nullptr != root)
        {
            this->gameObjectsTree->setSelection(nullptr);
            root->removeAll();
        }

        this->refresh("");
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ResourcesPanelGameObjects::clear");
}

void ResourcesPanelGameObjects::notifyTreeNodeSelected(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node)
{
    if (nullptr == node)
    {
        return;
    }

    // IMPORTANT: this is fired synchronously by TreeControl::addToSelection(), still
    // nested inside TreeControl's own click-handling call stack (notifyMousePressed ->
    // setSelection -> clearSelection/addToSelection -> eventTreeNodeSelected). Touching
    // EditorManager/SelectionManager here directly can trigger a chain of events that
    // re-enters gameObjectsTree (e.g. a queued-and-immediately-pumped refresh) WHILE
    // TreeControl is still mid-call - corrupting its own selection bookkeeping. Deferring
    // via RenderCommand::enqueue (exactly like ResourcesPanelMeshes::notifyTreeNodeSelected
    // already does) lets TreeControl's call stack fully unwind and finish first.
    // Attention: the selection belongs to the render thread (all editor input runs there, see SelectionManager::handleDeleteGameObject).
    // selectAll is captured, in case the command is ever deferred: selectAllNodes resets it to false right afterwards.
    Ogre::String nodeText = node->getText();
    const bool selectingAll = this->selectAll;

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, nodeText, selectingAll]()
    {
        this->oldSelectedText = nodeText;

        if (false == NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard()->isKeyDown(OIS::KC_LSHIFT) && false == selectingAll)
        {
            this->editorManager->getSelectionManager()->clearSelection();
        }

        // Delete game objects
        if (true == NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard()->isKeyDown(OIS::KC_DELETE))
        {
            this->deleteSelectedGameObjects();
            return;
        }

        // Select game object
        auto gameObjectPtr = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromName(nodeText);
        if (nullptr != gameObjectPtr)
        {
            this->editorManager->getSelectionManager()->snapshotGameObjectSelection();
            this->editorManager->getSelectionManager()->select(gameObjectPtr->getId());
            // Focus object if Alt has been pressed
            if (GetAsyncKeyState(VK_RCONTROL))
            {
                this->editorManager->focusCameraGameObject(gameObjectPtr.get());
            }

            // Show the mesh of the game object in the preview (only items, e.g. no lights, cameras or procedural geometry without a mesh name)
            if (nullptr != this->meshPreview)
            {
                Ogre::Item* item = dynamic_cast<Ogre::Item*>(gameObjectPtr->getMovableObject());
                if (nullptr != item && nullptr != item->getMesh())
                {
                    this->meshPreview->showMesh(item->getMesh()->getName());
                }
                else
                {
                    this->meshPreview->clear();
                }
            }
        }

        // Check if a category has been selected and select all game objects in category
        if (NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->hasCategory(nodeText))
        {
            auto gameObjects = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromCategory(nodeText);

            if (false == gameObjects.empty())
            {
                this->editorManager->getSelectionManager()->snapshotGameObjectSelection();
            }

            for (size_t i = 0; i < gameObjects.size(); i++)
            {
                this->editorManager->getSelectionManager()->select(gameObjects[i]->getId());
            }
        }

        // Must be delayed, else treecontrol states are getting corrupted and it will look ugly
        NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.1f));
        auto ptrFunction = [this]()
        {
            // Sent when game objects are selected, so that the properties panel can be refreshed with new values
            boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
        };
        NOWA::ProcessPtr closureProcess(new NOWA::ClosureProcess(ptrFunction));
        delayProcess->attachChild(closureProcess);
        NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelGameObjects::notifyTreeNodeSelected");
}

void ResourcesPanelGameObjects::keyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, MyGUI::Char _char)
{
    if (MyGUI::KeyCode::Delete == key)
    {
        this->deleteSelectedGameObjects();
        return;
    }

    if (key == MyGUI::KeyCode::LeftControl || key == MyGUI::KeyCode::RightControl)
    {
        this->ctrlPressed = true;
    }

    if (this->ctrlPressed && key == MyGUI::KeyCode::A)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender]()
        {
            MyGUI::TreeControl* treeControl = static_cast<MyGUI::TreeControl*>(sender);
            this->selectAll = true;
            selectAllNodes(treeControl);
            this->selectAll = false;
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelGameObjects::selectAll");
    }
}

void ResourcesPanelGameObjects::keyButtonReleased(MyGUI::Widget* sender, MyGUI::KeyCode key)
{
    if (key == MyGUI::KeyCode::LeftControl || key == MyGUI::KeyCode::RightControl)
    {
        this->ctrlPressed = false;
    }
}

void ResourcesPanelGameObjects::handleRefreshGameObjectsPanel(NOWA::EventDataPtr eventData)
{
    // Attention: during the simulation every clone (ToonDeer spears, Mandrill2 boulders, everything a SpawnComponent makes) sent
    // EventDataNewGameObject, and the whole tree was rebuilt with enqueueAndWait: 10 to 15 ms per clone (HITCH-WAIT
    // 'ResourcesPanelGameObjects::clear'). The deletes during the simulation are skipped already (handleGameObjectDeleted), and when the
    // simulation stops DesignState::simulate sends EventDataRefreshResourcesPanel, so the tree is right again afterwards.
    if (nullptr != eventData && NOWA::EventDataNewGameObject::getStaticEventType() == eventData->getEventType() && true == NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getIsSimulating())
    {
        return;
    }

    // Attention: stopping the simulation restores the snapshot, and GameObjectFactory sends EventDataNewGameObject for EVERY restored game
    // object (justSetValues on an existing one). Each event rebuilt the whole tree with enqueueAndWait (~50 ms with ~1000 game objects in
    // Level39) and the event manager dispatched about one per frame: after the stop the editor crawled for minutes (HITCH-WAIT
    // 'ResourcesPanelGameObjects::clear' 18 times a second, the camera moved only centimetres). Now the events are coalesced: one rebuild
    // is enqueued (not waited for), further events until it ran do nothing. The flag is reset before the rebuild, so an object created
    // while it runs still triggers one more.
    if (true == gameObjectsTreeRebuildPending.exchange(true))
    {
        return;
    }

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        gameObjectsTreeRebuildPending.store(false);

        MyGUI::TreeControl::Node* root = this->gameObjectsTree->getRoot();
        if (nullptr != root)
        {
            this->gameObjectsTree->setSelection(nullptr);
            root->removeAll();
        }

        this->refresh("");
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelGameObjects::handleRefreshGameObjectsPanel");
}

void ResourcesPanelGameObjects::selectAllNodes(MyGUI::TreeControl* treeControl)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, treeControl]()
    {
        auto rootNodes = treeControl->getRoot();
        for (const auto& node : rootNodes->getChildren())
        {
            this->notifyTreeNodeSelected(treeControl, node);
            // Optionally, traverse child nodes if necessary
            std::stack<MyGUI::TreeControl::Node*> nodeStack;
            nodeStack.push(node);
            while (!nodeStack.empty())
            {
                MyGUI::TreeControl::Node* currentNode = nodeStack.top();
                nodeStack.pop();
                this->notifyTreeNodeSelected(treeControl, currentNode);
                auto childNodes = currentNode->getChildren();
                for (const auto& childNode : childNodes)
                {
                    nodeStack.push(childNode);
                }
            }
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelGameObjects::selectAllNodes");
}

void ResourcesPanelGameObjects::deleteSelectedGameObjects()
{
    std::vector<unsigned long> gameObjectIds;
    for (auto it = this->editorManager->getSelectionManager()->getSelectedGameObjects().begin(); it != this->editorManager->getSelectionManager()->getSelectedGameObjects().end(); ++it)
    {
        if (it->second.gameObject->getId() != NOWA::GameObjectController::MAIN_LIGHT_ID && it->second.gameObject->getId() != NOWA::GameObjectController::MAIN_CAMERA_ID &&
            it->second.gameObject->getId() != NOWA::GameObjectController::MAIN_GAMEOBJECT_ID)
        {
            gameObjectIds.emplace_back(it->second.gameObject->getId());
        }
    }

    if (true == gameObjectIds.empty())
    {
        return;
    }

    for (auto id : gameObjectIds)
    {
        this->pendingDeletionIds.insert(id);
    }

    this->editorManager->deleteGameObjects(gameObjectIds);
    this->editorManager->getSelectionManager()->clearSelection();

    // No immediate delete EventDataRefreshResourcesPanel, because handleGameObjectDeleted does it
}

void ResourcesPanelGameObjects::handleGameObjectDeleted(NOWA::EventDataPtr eventData)
{
    if (false == NOWA::AppStateManager::getSingletonPtr()->isSafeToDispatchEvents())
    {
        return;
    }

    if (true == NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getIsSimulating())
    {
        return;
    }

    boost::shared_ptr<NOWA::EventDataDeleteGameObject> castEventData = boost::static_pointer_cast<NOWA::EventDataDeleteGameObject>(eventData);

    this->pendingDeletionIds.erase(castEventData->getGameObjectId());

    if (true == this->pendingDeletionIds.empty())
    {
        boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);

        boost::shared_ptr<EventDataRefreshResourcesPanel> eventDataRefreshResourcesPanel(new EventDataRefreshResourcesPanel());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshResourcesPanel);

        boost::shared_ptr<NOWA::EventDataGenerateCategories> eventDataGenerateCategories(new NOWA::EventDataGenerateCategories());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGenerateCategories);
    }
}

/////////////////////////////////////////////////////////////////////////////

ResourcesPanelDataBlocks::ResourcesPanelDataBlocks() : BasePanelViewItem("ResourcesPanel.layout"), editorManager(nullptr), dataBlocksTree(nullptr), datablockPreview(nullptr), resourcesSearchEdit(nullptr)
{
}

void ResourcesPanelDataBlocks::setEditorManager(NOWA::EditorManager* editorManager)
{
    this->editorManager = editorManager;
}

void ResourcesPanelDataBlocks::initialise()
{
    mPanelCell->setCaption("DataBlocks");
    mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());

    assignWidget(this->dataBlocksTree, "Tree");
    assignWidget(this->datablockPreview, "previewImage");
    this->dataBlocksTree->eventTreeNodeSelected += newDelegate(this, &ResourcesPanelDataBlocks::notifyTreeNodeSelected);
    this->dataBlocksTree->eventKeyButtonPressed += newDelegate(this, &ResourcesPanelDataBlocks::notifyKeyButtonPressed);
    this->dataBlocksTree->eventTreeNodeContextMenu += newDelegate(this, &ResourcesPanelDataBlocks::notifyTreeContextMenu);
    mWidgetClient->setSize(MyGUI::IntSize(mWidgetClient->getWidth(), 405));
    this->dataBlocksTree->setSize(MyGUI::IntSize(mWidgetClient->getWidth() - 8, 200));
    // this->datablockPreview->setPosition(4, 446);
    // this->datablockPreview->setSize(164, 180);

    this->datablockPreview->setPosition(4, 228);
    this->datablockPreview->setSize(164, 180);

    assignWidget(this->resourcesSearchEdit, "ResourcesSearchEdit");
    this->resourcesSearchEdit->setTextAlign(MyGUI::Align::Left | MyGUI::Align::Top);
    this->resourcesSearchEdit->setEditStatic(false);
    this->resourcesSearchEdit->setEditReadOnly(false);
    this->resourcesSearchEdit->eventEditTextChange += MyGUI::newDelegate(this, &ResourcesPanelDataBlocks::editTextChange);

    this->loadDataBlocks("");
}

void ResourcesPanelDataBlocks::shutdown()
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->resourcesSearchEdit->eventEditTextChange -= MyGUI::newDelegate(this, &ResourcesPanelDataBlocks::editTextChange);
        this->dataBlocksTree->eventTreeNodeSelected -= newDelegate(this, &ResourcesPanelDataBlocks::notifyTreeNodeSelected);
        this->dataBlocksTree->eventKeyButtonPressed -= newDelegate(this, &ResourcesPanelDataBlocks::notifyKeyButtonPressed);
        this->dataBlocksTree->eventTreeNodeContextMenu -= newDelegate(this, &ResourcesPanelDataBlocks::notifyTreeContextMenu);

        BaseLayout::shutdown();
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ResourcesPanelDataBlocks::shutdown");
}

void ResourcesPanelDataBlocks::editTextChange(MyGUI::Widget* sender)
{
    MyGUI::EditBox* editBox = static_cast<MyGUI::EditBox*>(sender);

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, editBox]()
    {
        // Start a new search each time for resources that do match the search caption string
        this->autoCompleteSearch.reset();
        this->clear();

        this->loadDataBlocks(editBox->getOnlyText());
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelDataBlocks::editTextChange");
}

void ResourcesPanelDataBlocks::loadDataBlocks(const Ogre::String& filter)
{
    const std::array<Ogre::HlmsTypes, 7> searchHlms = {Ogre::HLMS_PBS, Ogre::HLMS_TOON, Ogre::HLMS_UNLIT, Ogre::HLMS_USER0, Ogre::HLMS_USER1, Ogre::HLMS_USER2, Ogre::HLMS_USER3};

    MyGUI::TreeControl::Node* root = this->dataBlocksTree->getRoot();
    root->removeAll();

    Ogre::Hlms* hlms = nullptr;
    // List for all hlms typs all data blocks
    for (auto& searchHlmsIt : searchHlms)
    {
        hlms = NOWA::Core::getSingletonPtr()->getOgreRoot()->getHlmsManager()->getHlms(searchHlmsIt);
        if (nullptr != hlms)
        {
            MyGUI::TreeControl::Node* typeNode = new MyGUI::TreeControl::Node(hlms->getTypeNameStr(), "Data");
            for (auto it = hlms->getDatablockMap().cbegin(); it != hlms->getDatablockMap().cend(); ++it)
            {
                if (true == filter.empty())
                {
                    MyGUI::TreeControl::Node* dataBlockNode = new MyGUI::TreeControl::Node(it->second.name, "Data");
                    typeNode->add(dataBlockNode);
                }
                else
                {
                    // Add resource to the search
                    this->autoCompleteSearch.addSearchText(it->second.name);
                }
            }
            if (true == filter.empty())
            {
                root->add(typeNode);
            }
        }
    }

    if (false == filter.empty())
    {
        MyGUI::TreeControl::Node* child = nullptr;
        // Get the matched results and add to tree
        auto matchedResources = this->autoCompleteSearch.findMatchedItemWithInText(filter);

        for (size_t i = 0; i < matchedResources.getResults().size(); i++)
        {
            Ogre::String resourceName = matchedResources.getResults()[i].getMatchedItemText();
            child = new MyGUI::TreeControl::Node(resourceName, "Data");

            root->add(child);
        }
    }
}

void ResourcesPanelDataBlocks::clear(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        MyGUI::TreeControl::Node* root = this->dataBlocksTree->getRoot();
        root->removeAll();

        this->loadDataBlocks("");
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelDataBlocks::clear");
}

void ResourcesPanelDataBlocks::notifyTreeNodeSelected(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node)
{
    if (nullptr == node)
    {
        return;
    }

    this->selectedText = node->getText();

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        Ogre::HlmsDatablock* datablock = NOWA::Core::getSingletonPtr()->getOgreRoot()->getHlmsManager()->getDatablock(this->selectedText);
        Ogre::HlmsPbsDatablock* pbsDataBlock = dynamic_cast<Ogre::HlmsPbsDatablock*>(datablock);
        if (nullptr != pbsDataBlock)
        {
            Ogre::TextureGpu* texture = pbsDataBlock->getTexture(Ogre::PbsTextureTypes::PBSM_DIFFUSE);
            if (nullptr != texture)
            {
                this->datablockPreview->setImageTexture(texture->getNameStr());
            }
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelDataBlocks::notifyTreeNodeSelected");
}

void ResourcesPanelDataBlocks::notifyKeyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, MyGUI::Char ch)
{
    if (GetAsyncKeyState(VK_LCONTROL) && key == MyGUI::KeyCode::C)
    {
        if (false == this->selectedText.empty())
        {
            NOWA::Core::getSingletonPtr()->copyTextToClipboard(this->selectedText);
        }
    }
}

void ResourcesPanelDataBlocks::notifyTreeContextMenu(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node)
{
    if (nullptr == node)
    {
        return;
    }

    this->selectedText = node->getText();

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        Ogre::HlmsDatablock* datablock = NOWA::Core::getSingletonPtr()->getOgreRoot()->getHlmsManager()->getDatablock(this->selectedText);
        Ogre::HlmsPbsDatablock* pbsDataBlock = dynamic_cast<Ogre::HlmsPbsDatablock*>(datablock);
        if (nullptr != pbsDataBlock)
        {
            const Ogre::String* fileName;
            const Ogre::String* resourceGroup;
            datablock->getFilenameAndResourceGroup(&fileName, &resourceGroup);

            if (false == (*fileName).empty())
            {
                Ogre::String data = "File: '" + *fileName + "'\n Resource group name: '" + *resourceGroup + "'";
                MyGUI::Message* messageBox = MyGUI::Message::createMessageBox("NOWA-Design", data, MyGUI::MessageBoxStyle::IconInfo | MyGUI::MessageBoxStyle::Ok, "Popup", true);
            }
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelDataBlocks::notifyTGreeContextMenu");
}

/////////////////////////////////////////////////////////////////////////////

ResourcesPanelTextures::ResourcesPanelTextures() : BasePanelViewItem("ResourcesPanel.layout"), resourcesSearchEdit(nullptr), editorManager(nullptr), texturesTree(nullptr), texturePreview(nullptr)
{
}

void ResourcesPanelTextures::setEditorManager(NOWA::EditorManager* editorManager)
{
    this->editorManager = editorManager;
}

void ResourcesPanelTextures::initialise()
{
    mPanelCell->setCaption("Textures");
    mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());

    assignWidget(this->texturesTree, "Tree");
    assignWidget(this->texturePreview, "previewImage");
    this->texturesTree->eventTreeNodeSelected += newDelegate(this, &ResourcesPanelTextures::notifyTreeNodeSelected);
    this->texturesTree->eventKeyButtonPressed += newDelegate(this, &ResourcesPanelTextures::notifyKeyButtonPressed);
    this->texturesTree->eventTreeNodeContextMenu += newDelegate(this, &ResourcesPanelTextures::notifyTreeContextMenu);
    mWidgetClient->setSize(MyGUI::IntSize(mWidgetClient->getWidth(), 405));
    this->texturesTree->setSize(MyGUI::IntSize(mWidgetClient->getWidth() - 8, 200));
    this->texturePreview->setPosition(4, 228);
    this->texturePreview->setSize(164, 180);

    assignWidget(this->resourcesSearchEdit, "ResourcesSearchEdit");
    this->resourcesSearchEdit->setTextAlign(MyGUI::Align::Left | MyGUI::Align::Top);
    this->resourcesSearchEdit->setEditStatic(false);
    this->resourcesSearchEdit->setEditReadOnly(false);
    this->resourcesSearchEdit->eventEditTextChange += MyGUI::newDelegate(this, &ResourcesPanelTextures::editTextChange);

    this->loadTextures("");
}

void ResourcesPanelTextures::shutdown()
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->resourcesSearchEdit->eventEditTextChange -= MyGUI::newDelegate(this, &ResourcesPanelTextures::editTextChange);
        this->texturesTree->eventTreeNodeSelected -= newDelegate(this, &ResourcesPanelTextures::notifyTreeNodeSelected);
        this->texturesTree->eventKeyButtonPressed -= newDelegate(this, &ResourcesPanelTextures::notifyKeyButtonPressed);
        this->texturesTree->eventTreeNodeContextMenu -= newDelegate(this, &ResourcesPanelTextures::notifyTreeContextMenu);

        BaseLayout::shutdown();
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ResourcesPanelTextures::shutdown");
}

void ResourcesPanelTextures::editTextChange(MyGUI::Widget* sender)
{
    MyGUI::EditBox* editBox = static_cast<MyGUI::EditBox*>(sender);

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, editBox]()
    {
        // Start a new search each time for resources that do match the search caption string
        this->autoCompleteSearch.reset();
        this->clear();

        this->loadTextures(editBox->getOnlyText());
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelTextures::editTextChange");
}

void ResourcesPanelTextures::loadTextures(const Ogre::String& filter)
{
    MyGUI::TreeControl::Node* root = this->texturesTree->getRoot();
    root->removeAll();

    // Note: dds cannot be displayed and application will hang
    std::vector<Ogre::String> filters({"png", "jpg", "bmp", "tga", "gif", "tif"});
    std::set<Ogre::String> textureNames = NOWA::Core::getSingletonPtr()->getAllAvailableTextureNames(filters);

    for (const auto& textureName : textureNames)
    {
        if (true == filter.empty())
        {
            MyGUI::TreeControl::Node* textureNode = new MyGUI::TreeControl::Node(textureName, "Data");
            root->add(textureNode);
        }
        else
        {
            // Add resource to the search
            this->autoCompleteSearch.addSearchText(textureName);
        }
        // MyGUI::Ogre2RenderManager::getInstancePtr()->createTexture(textureName);
    }

    if (false == filter.empty())
    {
        MyGUI::TreeControl::Node* child = nullptr;
        // Get the matched results and add to tree
        auto matchedResources = this->autoCompleteSearch.findMatchedItemWithInText(filter);

        for (size_t i = 0; i < matchedResources.getResults().size(); i++)
        {
            Ogre::String resourceName = matchedResources.getResults()[i].getMatchedItemText();
            child = new MyGUI::TreeControl::Node(resourceName, "Data");

            root->add(child);
        }
    }
}

void ResourcesPanelTextures::clear(void)
{
    // Wait will block for ever, have no idea why
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        MyGUI::TreeControl::Node* root = this->texturesTree->getRoot();
        root->removeAll();

        this->loadTextures("");
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelTextures::clear");
}

void ResourcesPanelTextures::notifyTreeNodeSelected(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node)
{
    if (nullptr == node)
    {
        return;
    }
    this->selectedText = node->getText();

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        // if (nullptr != texturePtr)
        {
            // Does not work, because only textures of mygui are added somehow, and even create texture creates texture, but internal pointer is zero
            this->texturePreview->setImageTexture(this->selectedText);
        }
        // this->texturePreview->setItemResource(this->selectedText);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelTextures::notifyTreeNodeSelected");
}

void ResourcesPanelTextures::notifyKeyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, MyGUI::Char ch)
{
    if (GetAsyncKeyState(VK_LCONTROL) && key == MyGUI::KeyCode::C)
    {
        if (false == this->selectedText.empty())
        {
            NOWA::Core::getSingletonPtr()->copyTextToClipboard(this->selectedText);
        }
    }
}

void ResourcesPanelTextures::notifyTreeContextMenu(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node)
{
    if (nullptr == node)
    {
        return;
    }

    this->selectedText = node->getText();

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        Ogre::String textureFilePathName = NOWA::Core::getSingletonPtr()->getResourceFilePathName(this->selectedText);

        if (false == textureFilePathName.empty())
        {
            Ogre::String data = "Location: '" + textureFilePathName + "'";
            MyGUI::Message* messageBox = MyGUI::Message::createMessageBox("NOWA-Design", data, MyGUI::MessageBoxStyle::IconInfo | MyGUI::MessageBoxStyle::Ok, "Popup", true);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelTextures::notifyTreeContextMenu");
}

/////////////////////////////////////////////////////////////////////////////

ResourcesPanelProject::ResourcesPanelProject() : BasePanelViewItem("ResourcesPanelProject.layout"), filesTreeControl(nullptr), editorManager(nullptr), projectManager(nullptr), lastClickedNode(nullptr), hasSceneChanges(false)
{
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ResourcesPanelProject::handleSceneModified), NOWA::EventDataSceneModified::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ResourcesPanelProject::handleEventDataResourceCreated), NOWA::EventDataResourceCreated::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ResourcesPanelProject::handleEventDataGameObjectMadeGlobal), NOWA::EventDataGameObjectMadeGlobal::getStaticEventType());
}

ResourcesPanelProject::~ResourcesPanelProject()
{
}

void ResourcesPanelProject::setEditorManager(NOWA::EditorManager* editorManager)
{
    this->editorManager = editorManager;
}

void ResourcesPanelProject::setProjectManager(ProjectManager* projectManager)
{
    this->projectManager = projectManager;
}

void ResourcesPanelProject::initialise(void)
{
    mPanelCell->setCaption("Project");
    mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());

    assignWidget(this->filesTreeControl, "Tree");
    mWidgetClient->setSize(MyGUI::IntSize(mWidgetClient->getWidth(), 405));

    this->filesTreeControl->setInheritsAlpha(false);

    // Event Handlers
    this->filesTreeControl->eventKeyButtonPressed += MyGUI::newDelegate(this, &ResourcesPanelProject::notifyKeyButtonPressed);
    this->filesTreeControl->eventTreeNodeSelected += MyGUI::newDelegate(this, &ResourcesPanelProject::notifyTreeNodeClick);
    this->filesTreeControl->eventTreeNodeActivated += MyGUI::newDelegate(this, &ResourcesPanelProject::notifyTreeNodeDoubleClick);
    // this->filesTreeControl->eventTreeNodeActivated

    this->populateFilesTree(NOWA::Core::getSingletonPtr()->getCurrentProjectPath());
}

void ResourcesPanelProject::shutdown(void)
{
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ResourcesPanelProject::handleSceneModified), NOWA::EventDataSceneModified::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ResourcesPanelProject::handleEventDataResourceCreated), NOWA::EventDataResourceCreated::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ResourcesPanelProject::handleEventDataGameObjectMadeGlobal), NOWA::EventDataGameObjectMadeGlobal::getStaticEventType());

    this->filesTreeControl->eventKeyButtonPressed -= MyGUI::newDelegate(this, &ResourcesPanelProject::notifyKeyButtonPressed);
    this->filesTreeControl->eventTreeNodeSelected -= MyGUI::newDelegate(this, &ResourcesPanelProject::notifyTreeNodeClick);
    this->filesTreeControl->eventTreeNodeActivated -= MyGUI::newDelegate(this, &ResourcesPanelProject::notifyTreeNodeDoubleClick);

    BaseLayout::shutdown();
}

void ResourcesPanelProject::clear(void)
{
    // Wait will block for ever, have no idea why
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->selectedText.clear();
        MyGUI::TreeControl::Node* root = this->filesTreeControl->getRoot();
        root->removeAll();
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelProject::clear");
}

void ResourcesPanelProject::populateFilesTree(const Ogre::String& folderPath)
{
    this->clear();

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, folderPath]()
    {
        MyGUI::TreeControl::Node* root = this->filesTreeControl->getRoot();

        for (const auto& entry : std::filesystem::directory_iterator(folderPath))
        {
            if (entry.is_directory())
            {
                MyGUI::TreeControl::Node* folderNode = new MyGUI::TreeControl::Node(entry.path().filename().string(), "Data");
                folderNode->setExpanded(true);
                root->add(folderNode);

                for (const auto& subEntry : std::filesystem::directory_iterator(entry.path()))
                {
                    if (subEntry.is_regular_file())
                    {
                        MyGUI::TreeControl::Node* fileNode = new MyGUI::TreeControl::Node(subEntry.path().filename().string(), "Data");
                        folderNode->add(fileNode);
                    }
                }
            }
            else if (entry.is_regular_file())
            {
                MyGUI::TreeControl::Node* fileNode = new MyGUI::TreeControl::Node(entry.path().filename().string(), "Data");
                root->add(fileNode);
            }
        }

        this->sortTreeNodesByName(root);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelProject::populateFilesTree");
}

void ResourcesPanelProject::notifyKeyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, MyGUI::Char ch)
{
    if (GetAsyncKeyState(VK_LCONTROL) && key == MyGUI::KeyCode::C)
    {
        if (false == this->selectedText.empty())
        {
            NOWA::Core::getSingletonPtr()->copyTextToClipboard(this->selectedText);
        }
    }
}

void ResourcesPanelProject::notifyTreeNodeClick(MyGUI::TreeControl* sender, MyGUI::TreeControl::Node* node)
{
    auto now = std::chrono::steady_clock::now();
    this->lastClickTime = now;
    this->lastClickedNode = node;

    this->handleSingleClick(node);
}

void ResourcesPanelProject::notifyTreeNodeDoubleClick(MyGUI::TreeControl* sender, MyGUI::TreeControl::Node* node)
{
    this->handleDoubleClick(node);
}

void ResourcesPanelProject::notifyMessageBoxEndLoad(MyGUI::Message* sender, MyGUI::MessageBoxStyle result)
{
    if (result == MyGUI::MessageBoxStyle::Yes)
    {
        if (nullptr != this->projectManager)
        {
            this->projectManager->saveProject();
        }
    }

    if (nullptr != this->projectManager)
    {
        Ogre::String sceneName = this->currentSceneName.substr(0, this->currentSceneName.size() - 6);

        boost::shared_ptr<EventDataSceneValid> eventDataSceneValid(new EventDataSceneValid(false));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataSceneValid);
        this->projectManager->loadProject(NOWA::Core::getSingletonPtr()->getCurrentProjectPath() + "/" + sceneName + "/" + this->currentSceneName);
    }

    this->hasSceneChanges = false;
}

void ResourcesPanelProject::handleSingleClick(MyGUI::TreeControl::Node* node)
{
    if (nullptr == node)
    {
        return;
    }

    this->selectedText = node->getText();

    if (this->selectedText.size() >= 4 && this->selectedText.compare(this->selectedText.size() - 4, 4, ".lua") == 0)
    {
        auto gameObjects = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromComponent(NOWA::LuaScriptComponent::getStaticClassName());

        for (size_t i = 0; i < gameObjects.size(); i++)
        {
            const auto gameObjectPtr = gameObjects[i];
            auto luaCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::LuaScriptComponent>());
            if (nullptr != luaCompPtr)
            {
                if (nullptr != luaCompPtr->getLuaScript())
                {
                    if (luaCompPtr->getLuaScript()->getScriptName() == this->selectedText)
                    {
                        this->editorManager->getSelectionManager()->snapshotGameObjectSelection();
                        this->editorManager->getSelectionManager()->clearSelection();
                        this->editorManager->getSelectionManager()->select(gameObjectPtr->getId());
                    }
                }
            }
        }
    }
}

void ResourcesPanelProject::handleDoubleClick(MyGUI::TreeControl::Node* node)
{
    this->currentSceneName.clear();

    if (nullptr == node)
    {
        return;
    }

    Ogre::String itemName = node->getText();

    if (itemName.size() >= 4 && itemName.compare(itemName.size() - 4, 4, ".lua") == 0)
    {
        auto gameObjects = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromComponent(NOWA::LuaScriptComponent::getStaticClassName());

        for (size_t i = 0; i < gameObjects.size(); i++)
        {
            const auto gameObjectPtr = gameObjects[i];
            auto luaCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::LuaScriptComponent>());
            if (nullptr != luaCompPtr)
            {
                if (nullptr != luaCompPtr->getLuaScript())
                {
                    if (luaCompPtr->getLuaScript()->getScriptName() == itemName)
                    {
                        NOWA::DeployResourceModule::getInstance()->openNOWALuaScriptEditor(NOWA::Core::getSingletonPtr()->getCurrentProjectPath() + "/" + NOWA::Core::getSingletonPtr()->getSceneName() + "/" + itemName);
                    }
                }
            }
        }
    }
    else if (itemName.size() >= 6 && itemName.compare(itemName.size() - 6, 6, ".scene") == 0)
    {
        if (itemName != "global.scene")
        {
            Ogre::String sceneName = itemName.substr(0, itemName.size() - 6);

            if (sceneName != NOWA::Core::getSingletonPtr()->getSceneName())
            {
                this->currentSceneName = itemName;

                if (true == this->hasSceneChanges)
                {
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
                    {
                        MyGUI::Message* messageBox = MyGUI::Message::createMessageBox("Project", MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{SceneModified}"),
                            MyGUI::MessageBoxStyle::IconWarning | MyGUI::MessageBoxStyle::Yes | MyGUI::MessageBoxStyle::No, "Popup", true);

                        messageBox->eventMessageBoxResult += MyGUI::newDelegate(this, &ResourcesPanelProject::notifyMessageBoxEndLoad);
                    };
                    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelProject::MessageBoxSceneModified");
                }
                else
                {
                    boost::shared_ptr<EventDataSceneValid> eventDataSceneValid(new EventDataSceneValid(false));
                    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataSceneValid);
                    this->projectManager->loadProject(NOWA::Core::getSingletonPtr()->getCurrentProjectPath() + "/" + sceneName + "/" + itemName);
                    this->hasSceneChanges = false;
                }
            }
        }
    }
}

void ResourcesPanelProject::sortTreeNodesByName(MyGUI::TreeControl::Node* parentNode)
{
    MyGUI::TreeControl::Node* root = parentNode;
    auto nodes = root->getChildren();

    std::sort(nodes.begin(), nodes.end(),
        [](const MyGUI::TreeControl::Node* a, const MyGUI::TreeControl::Node* b)
        {
            return a->getText() < b->getText();
        });

    for (const auto& node : nodes)
    {
        this->sortTreeNodesByName(node);
    }
}

void ResourcesPanelProject::handleEventDataResourceCreated(NOWA::EventDataPtr eventData)
{
    NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(2.0f));
    // Shows for a specific amount of time
    auto ptrFunction = [this]()
    {
        this->populateFilesTree(NOWA::Core::getSingletonPtr()->getCurrentProjectPath());
    };
    NOWA::ProcessPtr closureProcess(new NOWA::ClosureProcess(ptrFunction));
    delayProcess->attachChild(closureProcess);
    NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
}

void ResourcesPanelProject::handleSceneModified(NOWA::EventDataPtr eventData)
{
    this->hasSceneChanges = true;
}

void ResourcesPanelProject::handleEventDataGameObjectMadeGlobal(NOWA::EventDataPtr eventData)
{
    this->hasSceneChanges = true;
    this->populateFilesTree(NOWA::Core::getSingletonPtr()->getCurrentProjectPath());
}

/////////////////////////////////////////////////////////////////////////////

ResourcesPanelLuaScript::ResourcesPanelLuaScript() : BasePanelViewItem("ResourcesPanelLuaScript.layout"), listBox(nullptr), upButton(nullptr), downButton(nullptr), editorManager(nullptr), projectManager(nullptr)
{
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ResourcesPanelLuaScript::handleLuaScriptModified), NOWA::EventDataLuaScriptModfied::getStaticEventType());
}

ResourcesPanelLuaScript::~ResourcesPanelLuaScript()
{
}

void ResourcesPanelLuaScript::setEditorManager(NOWA::EditorManager* editorManager)
{
    this->editorManager = editorManager;
}

void ResourcesPanelLuaScript::setProjectManager(ProjectManager* projectManager)
{
    this->projectManager = projectManager;
}

void ResourcesPanelLuaScript::initialise(void)
{
    mPanelCell->setCaption("LuaScript Management");
    mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());

    assignWidget(this->listBox, "ListBox");
    assignWidget(this->upButton, "UpButton");
    assignWidget(this->downButton, "DownButton");
    mWidgetClient->setSize(MyGUI::IntSize(mWidgetClient->getWidth(), 405));

    this->listBox->setInheritsAlpha(false);

    this->upButton->eventMouseButtonClick += MyGUI::newDelegate(this, &ResourcesPanelLuaScript::buttonHit);
    this->downButton->eventMouseButtonClick += MyGUI::newDelegate(this, &ResourcesPanelLuaScript::buttonHit);

    this->populateListBox();
}

void ResourcesPanelLuaScript::shutdown(void)
{
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ResourcesPanelLuaScript::handleLuaScriptModified), NOWA::EventDataLuaScriptModfied::getStaticEventType());

    BaseLayout::shutdown();
}

void ResourcesPanelLuaScript::clear(void)
{
    // Wait will block for ever, have no idea why
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->selectedText.clear();
        this->listBox->removeAllItems();
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelLuaScript::clear");
}

void ResourcesPanelLuaScript::populateListBox(void)
{
    this->clear();

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        auto luaScripts = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getManagedLuaScripts();

        for (const auto& weakScript : luaScripts)
        {
            if (auto luaScriptComponent = NOWA::makeStrongPtr(weakScript))
            {
                Ogre::String identifier = "Id: " + Ogre::StringConverter::toString(luaScriptComponent->getOwner()->getId()) + " - " + luaScriptComponent->getScriptFile();
                this->listBox->addItem(identifier);
            }
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelLuaScript::populateListBox");
}

void ResourcesPanelLuaScript::buttonHit(MyGUI::Widget* sender)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender]()
    {
        if (sender == this->upButton)
        {
            auto selectedIndex = this->listBox->getIndexSelected();
            if (selectedIndex != MyGUI::ITEM_NONE)
            {
                auto luaScriptComponent = NOWA::makeStrongPtr(NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getManagedLuaScripts()[selectedIndex]);
                if (nullptr != luaScriptComponent)
                {
                    NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->moveScriptUp(luaScriptComponent);
                    this->populateListBox();

                    // After updating the list, set the selected index back
                    // If the script moved up, the selected index should decrease by 1
                    this->listBox->setItemSelect(selectedIndex - 1);
                }
            }
        }
        else if (sender == this->downButton)
        {
            auto selectedIndex = this->listBox->getIndexSelected();
            auto scripts = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getManagedLuaScripts();

            if (selectedIndex != MyGUI::ITEM_NONE && selectedIndex < scripts.size() - 1)
            {
                auto luaScriptComponent = NOWA::makeStrongPtr(scripts[selectedIndex]);
                if (nullptr != luaScriptComponent)
                {
                    NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->moveScriptDown(luaScriptComponent);
                    this->populateListBox();

                    // After updating the list, set the selected index back
                    // If the script moved down, the selected index should increase by 1
                    this->listBox->setItemSelect(selectedIndex + 1);
                }
            }
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelLuaScript::buttonHit");
}

void ResourcesPanelLuaScript::handleLuaScriptModified(NOWA::EventDataPtr eventData)
{
    this->populateListBox();
}

/////////////////////////////////////////////////////////////////////////////

ResourcesPanelPlugins::ResourcesPanelPlugins() : BasePanelViewItem("ResourcesPanelPlugins.layout"), listBox(nullptr), infoTextBox(nullptr), buyButton(nullptr), editorManager(nullptr), projectManager(nullptr)
{
}

ResourcesPanelPlugins::~ResourcesPanelPlugins()
{
}

void ResourcesPanelPlugins::setEditorManager(NOWA::EditorManager* editorManager)
{
    this->editorManager = editorManager;
}

void ResourcesPanelPlugins::setProjectManager(ProjectManager* projectManager)
{
    this->projectManager = projectManager;
}

void ResourcesPanelPlugins::initialise(void)
{
    mPanelCell->setCaption("Plugins Management");
    mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());

    assignWidget(this->listBox, "ListBox");
    assignWidget(this->infoTextBox, "InfoLabel");
    assignWidget(this->buyButton, "BuyButton");

    this->infoTextBox->setEditMultiLine(true);
    this->infoTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::Top);
    this->infoTextBox->setEditWordWrap(true);
    this->infoTextBox->setEditStatic(true);
    this->infoTextBox->setEditReadOnly(true);
    this->infoTextBox->showVScroll(true);
    this->infoTextBox->showHScroll(true);
    this->buyButton->setEnabled(false);

    mWidgetClient->setSize(MyGUI::IntSize(mWidgetClient->getWidth(), 805));

    this->listBox->setInheritsAlpha(false);

    this->listBox->eventListChangePosition += MyGUI::newDelegate(this, &ResourcesPanelPlugins::onListBoxItemSelected);

    this->populateListBox();
}

void ResourcesPanelPlugins::shutdown(void)
{
    this->listBox->eventListChangePosition -= MyGUI::newDelegate(this, &ResourcesPanelPlugins::onListBoxItemSelected);
    BaseLayout::shutdown();
}

void ResourcesPanelPlugins::clear(void)
{
    // Wait will block for ever, have no idea why
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->selectedText.clear();
        this->listBox->removeAllItems();
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ResourcesPanelPlugins::clear");
}

void ResourcesPanelPlugins::populateListBox(void)
{
    this->clear();

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        // Get all available plugin names
        std::vector<Ogre::String> allPlugins = NOWA::Core::getSingletonPtr()->getAllPluginNames();
        std::vector<Ogre::String> availablePlugins = NOWA::Core::getSingletonPtr()->getAvailablePluginNames();

        // Iterate through registered components
        for (const auto& componentName : allPlugins)
        {
            bool isPluginAvailable = std::find(availablePlugins.begin(), availablePlugins.end(), componentName) != availablePlugins.end();

            // Add item to the list box
            this->listBox->addItem(componentName);

            // Get the index of the last added item
            size_t itemIndex = this->listBox->getItemCount() - 1;

            // If the plugin is not available, change the text color to red
            if (false == isPluginAvailable)
            {
                Ogre::String text = this->listBox->getItem(itemIndex) + " - (Not Available)";
                this->listBox->setItemNameAt(itemIndex, text);
            }
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ResourcesPanelPlugins::populateListBox");
}

void ResourcesPanelPlugins::onListBoxItemSelected(MyGUI::ListBox* sender, size_t index)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender, index]()
    {
        if (index == MyGUI::ITEM_NONE)
        {
            this->selectedText.clear();
            this->infoTextBox->setCaption("");
            return;
        }

        Ogre::String fullText = this->listBox->getItemNameAt(index);
        size_t spacePos = fullText.find(" -");

        // Extract substring up to the first space
        if (spacePos != Ogre::String::npos)
        {
            // Since space found, the component is not available , see: " - (Not Available)");
            this->selectedText = fullText.substr(0, spacePos);
            this->buyButton->setEnabled(true);
        }
        else
        {
            this->selectedText = fullText; // No space found, use full text
            this->buyButton->setEnabled(false);
        }

        // Update infoTextBox
        Ogre::String infoText = NOWA::GameObjectFactory::getInstance()->getComponentFactory()->getComponentInfoText(this->selectedText);
        this->infoTextBox->setCaption(infoText);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ResourcesPanelPlugins::onListBoxItemSelected");
}
