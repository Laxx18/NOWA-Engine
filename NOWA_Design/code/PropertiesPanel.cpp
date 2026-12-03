#include "NOWAPrecompiled.h"
#include "PropertiesPanel.h"
#include "GuiEvents.h"
#include "MyGUIHelper.h"
#include "gameobject/JointComponents.h"
#include "main/EventManager.h"
#include "main/ProcessManager.h"

#include "utilities/Interpolator.h"

#include <Animation/OgreSkeletonDef.h>
#include <algorithm>
#include <chrono>
#include <regex>

namespace
{
    // The properties panel is built step by step over several frames, instead of everything at once. This is the time in milliseconds, which the build may use per frame.
    const double propertiesBuildBudgetMs = 8.0;

    // A physics game object is moved through its body. The scene node would follow only frames later through the interpolation buffers, so the panel would read
    // an in-between position from the scene node, write it back into the attribute and show it (typed "0 -1 -10" became "0.434 -0.523 -8.234").
    // Hence the node follows at once: All interpolation buffers get the body transform and the node is set directly (same as the gizmo in EditorManager::moveObjects).
    void syncNodeToBody(NOWA::GameObject* gameObject, NOWA::PhysicsComponent* physicsComponent)
    {
        if (nullptr == gameObject || nullptr == physicsComponent || nullptr == physicsComponent->getBody() || nullptr == gameObject->getSceneNode())
        {
            return;
        }

        Ogre::SceneNode* sceneNode = gameObject->getSceneNode();
        const Ogre::Vector3 position = physicsComponent->getPosition();
        const Ogre::Quaternion orientation = physicsComponent->getOrientation();

        NOWA::GraphicsModule::getInstance()->teleportNodePosition(sceneNode, position, true);
        NOWA::GraphicsModule::getInstance()->teleportNodeOrientation(sceneNode, orientation);
        NOWA::GraphicsModule::getInstance()->setNodePosition(sceneNode, position, true);
        NOWA::GraphicsModule::getInstance()->setNodeOrientation(sceneNode, orientation, true);
    }

    // Attention: A game object without a physics body can still own an active slot in the interpolation buffer of the GraphicsModule, left over from the last
    // simulation. updateAllTransforms() re-applies it every frame, so a typed position, orientation or scale snapped back at once and the panel showed the old value.
    // Outside the simulation the slot is released before the value is set (same as EditorManager does for the gizmo).
    void releaseStaleNodeSlot(NOWA::GameObject* gameObject)
    {
        if (nullptr == gameObject || nullptr == gameObject->getSceneNode())
        {
            return;
        }

        if (true == NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getIsSimulating())
        {
            return;
        }

        auto physicsComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::PhysicsComponent>());
        if (nullptr != physicsComponent && nullptr != physicsComponent->getBody())
        {
            return;
        }

        NOWA::GraphicsModule::getInstance()->removeTrackedNode(gameObject->getSceneNode());
    }

    // Several selected game objects: The entered position, orientation or scale is applied relative to each game object (translate by, rotate by in degrees around the world axes, scale by)
    // instead of setting the same absolute value for all of them. Uses the same undo command as the gizmo.
    void applyRelativeTransform(const std::vector<NOWA::GameObject*>& gameObjects, NOWA::EditorManager* editorManager, const Ogre::String& attributeName, const Ogre::Vector3& delta)
    {
        editorManager->snapshotSelectedGameObjects();

        for (NOWA::GameObject* gameObject : gameObjects)
        {
            Ogre::SceneNode* sceneNode = gameObject->getSceneNode();
            auto physicsComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::PhysicsComponent>());

            if (NOWA::GameObject::AttrPosition() == attributeName)
            {
                if (nullptr != physicsComponent)
                {
                    // Relative to the body position, not to the scene node, which may still be interpolating
                    physicsComponent->setKinematicPositionOrientation(physicsComponent->getPosition() + delta, physicsComponent->getOrientation());
                    syncNodeToBody(gameObject, physicsComponent.get());
                }
                else
                {
                    releaseStaleNodeSlot(gameObject);
                    gameObject->setAttributePosition(sceneNode->getPosition() + delta);
                }
            }
            else if (NOWA::GameObject::AttrOrientation() == attributeName)
            {
                const Ogre::Quaternion relativeRotation = NOWA::MathHelper::getInstance()->degreesToQuat(delta);
                if (nullptr != physicsComponent)
                {
                    physicsComponent->setKinematicPositionOrientation(physicsComponent->getPosition(), relativeRotation * physicsComponent->getOrientation());
                    syncNodeToBody(gameObject, physicsComponent.get());
                }
                else
                {
                    releaseStaleNodeSlot(gameObject);
                    gameObject->setAttributeOrientation(relativeRotation * sceneNode->getOrientation());
                }
            }
            else if (NOWA::GameObject::AttrScale() == attributeName)
            {
                Ogre::Vector3 newScale = sceneNode->getScale() + delta;
                // A scale of 0 or below would make the game object vanish or turn inside out
                newScale.x = std::max(newScale.x, 0.001f);
                newScale.y = std::max(newScale.y, 0.001f);
                newScale.z = std::max(newScale.z, 0.001f);

                if (nullptr != physicsComponent)
                {
                    physicsComponent->setScale(newScale);
                }
                else
                {
                    releaseStaleNodeSlot(gameObject);
                    gameObject->setAttributeScale(newScale);
                }
            }
        }

        editorManager->snapshotNewSelectedGameObjects();
        editorManager->setGizmoToGameObjectsCenter();
    }

    double getPropertiesBuildTimeMs(void)
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    std::string removeHashesExceptForColor(const std::string& text)
    {
        std::string result;
        size_t len = text.length();
        size_t i = 0;

        while (i < len)
        {
            if (text[i] == '#' && i + 7 <= len)
            {
                // Check if the next 6 characters after '#' form a valid color code
                std::string potentialColor = text.substr(i, 7);
                std::regex colorPattern("#[0-9A-Fa-f]{6}");

                if (std::regex_match(potentialColor, colorPattern))
                {
                    // If it's a valid color, copy the next 7 characters (the color)
                    result += potentialColor;
                    i += 7; // Skip past the color code
                }
                else
                {
                    // It's not a color, so ignore the '#'
                    i++;
                }
            }
            else
            {
                // If it's not a '#' or not followed by a valid color code, copy the character
                if (text[i] != '#')
                {
                    result += text[i];
                }
                i++;
            }
        }

        return result;
    }
}

bool PropertiesPanel::bShowProperties = true;

class SetScrollPositionProcess : public NOWA::Process
{
public:
    explicit SetScrollPositionProcess(PropertiesPanelView* propertiesPanelView, int scrollPosition) : propertiesPanelView(propertiesPanelView), scrollPosition(scrollPosition)
    {
    }

protected:
    virtual void onInit(void) override
    {
        this->succeed();
        // this->propertiesPanelView1->getScrollView()->setVRange(scrollPosition);
        // vScrollBar->setScrollPosition(MyGUIHelper::getInstance()->getScrollPosition());

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->propertiesPanelView->getScrollView()->setViewOffset(MyGUI::IntPoint(this->propertiesPanelView->getScrollView()->getViewOffset().left, this->scrollPosition));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "SetScrollPositionProcess::onInit");
    }

    virtual void onUpdate(float dt) override
    {
        this->succeed();
    }

private:
    PropertiesPanelView* propertiesPanelView;
    int scrollPosition;
};

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

ImageData::ImageData() : resourceImage(nullptr), imageBack(nullptr)
{
}

ImageData::~ImageData()
{
}

void ImageData::setResourceName(const Ogre::String& resourceName)
{
    this->resourceName = resourceName;

    if (nullptr == this->resourceImage)
    {
        bool foundCorrectType = false;

        MyGUI::ResourceManager& manager = MyGUI::ResourceManager::getInstance();
        MyGUI::IResource* resourceImageSet = manager.getByName(resourceName, false);
        if (nullptr != resourceImageSet)
        {
            this->resourceImage = resourceImageSet->castType<MyGUI::ResourceImageSet>();
            foundCorrectType = true;
        }

        if (false == foundCorrectType)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ImageData] ERROR: Could not add resource: " + resourceName + ", because it cannot be found, or the XML container is wrong. Check your resource location name XML");
        }
        if (nullptr != this->imageItem && true == foundCorrectType)
        {
            // this->imageItem->setImageTexture(this->resourceName);
            this->imageItem->setItemResourcePtr(this->resourceImage);
            this->imageItem->setItemGroup("States");
            this->imageItem->setItemName("None");
            this->imageItem->setVisible(true);
        }
    }
}

bool ImageData::isEmpty() const
{
    return this->imageItem == 0;
}

void ImageData::setImageBoxBack(MyGUI::ImageBox* imageBack)
{
    this->imageBack = imageBack;
}

void ImageData::setImageBoxItem(MyGUI::ImageBox* imageItem)
{
    this->imageItem = imageItem;
}

MyGUI::ResourceImageSetPtr ImageData::getResourceImagePtr(void) const
{
    return this->resourceImage;
}

MyGUI::ImageBox* ImageData::getImageBoxBack(void) const
{
    return this->imageBack;
}

MyGUI::ImageBox* ImageData::getImageBoxItem(void) const
{
    return this->imageItem;
}

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

PropertiesPanel::PropertiesPanel(const MyGUI::FloatCoord& coords) :
    BaseLayout("PropertiesPanelView.layout"),
    editorManager(nullptr),
    propertiesPanelView1(nullptr),
    propertiesPanelView2(nullptr),
    propertiesPanelDirector(nullptr),
    propertiesPanelInfo(nullptr),
    transformRefreshGameObjectId(0),
    transformRefreshTimer(0.0f),
    transformRefreshListenerAdded(false)
{
    this->mMainWidget->setRealCoord(coords);
    assignBase(this->propertiesPanelView1, "properties1ScrollView");
    assignBase(this->propertiesPanelView2, "properties2ScrollView");

    // Test
    // MyGUI::TabControl* tabControl = MyGUIHelper::getInstance()->findParentWidget<MyGUI::TabControl>(this->propertiesPanelView1->getScrollView(), "propertiesTab");
    // MyGUI::TabItem* tabItem = tabControl->addItem("Script1.lua");

    this->openSaveFileDialog = new OpenSaveFileDialogExtended();

    // MyGUI::Gui::getInstance().eventFrameStart += MyGUI::newDelegate(this, &PropertiesPanel::notifyFrameStart);
    // this->propertiesPanelView1->getMainWidget()->eventMouseWheel += MyGUI::newDelegate(this, &PropertiesPanel::onMouseWheel);
    // this->propertiesPanelView1->getScrollView()->eventMouseDrag += MyGUI::newDelegate(this, &PropertiesPanel::onMouseRelease);

    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &PropertiesPanel::handleRefreshPropertiesPanel), NOWA::EventDataRefreshGui::getStaticEventType());

    MyGUI::Gui::getInstance().eventFrameStart += MyGUI::newDelegate(this, &PropertiesPanel::onTransformRefreshFrameStart);
    this->transformRefreshListenerAdded = true;
}

void PropertiesPanel::setEditorManager(NOWA::EditorManager* editorManager)
{
    this->editorManager = editorManager;
}

void PropertiesPanel::destroyContent(void)
{
    // Threadsafe from the outside
    this->cancelIncrementalBuild();

    this->transformRefreshGameObjectId = 0;
    if (true == this->transformRefreshListenerAdded)
    {
        MyGUI::Gui::getInstance().eventFrameStart -= MyGUI::newDelegate(this, &PropertiesPanel::onTransformRefreshFrameStart);
        this->transformRefreshListenerAdded = false;
    }

    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &PropertiesPanel::handleRefreshPropertiesPanel), NOWA::EventDataRefreshGui::getStaticEventType());

    this->propertiesPanelView1->removeAllItems();

    this->propertiesPanelView2->removeAllItems();

    if (nullptr != this->propertiesPanelInfo)
    {
        delete this->propertiesPanelInfo;
        this->propertiesPanelInfo = nullptr;
    }

    if (this->openSaveFileDialog)
    {
        delete this->openSaveFileDialog;
        this->openSaveFileDialog = nullptr;
    }
}

void PropertiesPanel::clearProperties(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        // Stop a running incremental build, before its panels are destroyed
        this->cancelIncrementalBuild();
        this->transformRefreshGameObjectId = 0;
        this->propertiesPanelView1->removeAllItems();
        this->propertiesPanelView2->removeAllItems();
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanel::clearProperties");
}

void PropertiesPanel::setVisible(bool show)
{
    this->mMainWidget->setVisible(show);
}

void PropertiesPanel::onMouseWheel(MyGUI::Widget* sender, int rel)
{
    // MyGUIHelper::getInstance()->setScrollPosition(this->propertiesPanelView1->getScrollView()->getViewOffset().top);
}

void PropertiesPanel::onMouseRelease(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id)
{
    if (MyGUI::MouseButton::Left == id)
    {
        // MyGUIHelper::getInstance()->setScrollPosition(this->propertiesPanelView1->getScrollView()->getViewOffset().top);
    }
}

void PropertiesPanel::showProperties(unsigned int componentIndex)
{
    // Schrott MyGUI, those events do not work at all
    // this->propertiesPanelView1->getScrollView()->eventMouseWheel += MyGUI::newDelegate(this, &PropertiesPanel::onMouseWheel);
    // this->propertiesPanelView1->getScrollView()->eventMouseButtonReleased += MyGUI::newDelegate(this, &PropertiesPanel::onMouseRelease);

    // Get data from selected game objects for properties panel

    // First clear the properties
    this->clearProperties();

    // Attention: while a scene is loaded or destroyed (scene change in the editor), the selection may still hold pointers to game objects that
    // are already freed: GameObjectController::destroyContent destroys them and only queues the delete events, which remove them from the
    // selection later. A refresh in between (e.g. EventDataRefreshGui) dereferenced them -> crash in getId. So nothing is built then, the
    // panel stays empty until the next selection.
    if (false == NOWA::AppStateManager::getSingletonPtr()->isSafeToDispatchEvents())
    {
        return;
    }

    // Show all properties for selected game objects. The pointer of the selection is never used, every game object is looked up by its id:
    // one that is gone is skipped.
    auto selectedGameObjects = this->editorManager->getSelectionManager()->getSelectedGameObjects();
    std::vector<NOWA::GameObject*> gameObjects;
    gameObjects.reserve(selectedGameObjects.size());
    for (auto it = selectedGameObjects.cbegin(); it != selectedGameObjects.cend(); ++it)
    {
        NOWA::GameObjectPtr gameObjectPtr = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(it->first);
        if (nullptr != gameObjectPtr)
        {
            gameObjects.emplace_back(gameObjectPtr.get());
        }
    }
    if (false == gameObjects.empty())
    {
        this->showProperties(gameObjects, componentIndex);

        // Set remembered scroll position after everything has been reloaded (with delay), else the scrollviewer range is 0
        int scrollPosition = MyGUIHelper::getInstance()->getScrollPosition(gameObjects[0]->getId());

        if (-1 != scrollPosition)
        {
            if (true == this->incrementalBuild.active)
            {
                // Restored when the incremental build is finished, else the scroll range is not complete yet
                this->incrementalBuild.restoreScrollPosition = scrollPosition;
            }
            else
            {
                NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.5f));
                delayProcess->attachChild(NOWA::ProcessPtr(new SetScrollPositionProcess(this->propertiesPanelView1, scrollPosition)));
                NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
            }
        }
    }
}

void PropertiesPanel::showProperties(std::vector<NOWA::GameObject*> gameObjects, unsigned int componentIndex)
{
    // Built step by step over several frames (see beginIncrementalBuild), so that the editor stays responsive and a new selection cancels the running build
    this->beginIncrementalBuild(gameObjects, componentIndex);
}

void PropertiesPanel::beginIncrementalBuild(const std::vector<NOWA::GameObject*>& gameObjects, unsigned int componentIndex)
{
    // Attention: Runs on the render thread, like every other MyGUI call here. All the build state is just touched on the render thread,
    // so a new selection (showProperties -> clearProperties) can never race with a running build step.
    this->cancelIncrementalBuild();

    if (true == gameObjects.empty() || nullptr == gameObjects[0])
    {
        return;
    }

    assert(this->editorManager != nullptr);

    IncrementalBuild& build = this->incrementalBuild;
    build.buildId++;
    build.gameObjects = gameObjects;
    build.gameObjectIds.resize(gameObjects.size());
    for (size_t i = 0; i < gameObjects.size(); i++)
    {
        build.gameObjectIds[i] = gameObjects[i]->getId();
    }
    build.componentIndex = componentIndex;
    build.stage = IncrementalBuild::GAME_OBJECT_ATTRIBUTES;

    // Transform values are kept up to date for a single selected game object
    this->transformRefreshGameObjectId = (1 == gameObjects.size()) ? gameObjects[0]->getId() : 0;
    this->transformRefreshTimer = 0.0f;
    build.nextComponent = 0;
    build.nextAttribute = 0;
    build.currentPanel = nullptr;
    build.overallScrollPosition = 0;
    build.componentScrollPosition = 0;
    build.hasComponentScrollPosition = false;
    build.restoreScrollPosition = -1;
    build.componentsAreSame = true;
    build.startTimeMs = getPropertiesBuildTimeMs();
    build.maxChunkMs = 0.0;
    build.chunkCount = 0;

    // Game object attributes for several game objects: Match if there are game objects, that do have the same values
    if (gameObjects.size() > 1)
    {
        for (size_t i = 0; i < gameObjects.size() - 1; i++)
        {
            NOWA::GameObject* thisGameObject = gameObjects[i];
            NOWA::GameObject* nextGameObject = gameObjects[i + 1];

            auto thisAttributes = thisGameObject->getAttributes();

            for (auto it = thisAttributes.cbegin(); it != thisAttributes.cend(); ++it)
            {
                NOWA::Variant* thisAttribute = it->second;
                NOWA::Variant* otherAttribute = nextGameObject->getAttribute(thisAttribute->getName());
                if (nullptr != otherAttribute)
                {
                    // Internally checks if the value is the same
                    bool samePropertyValue = thisAttribute->equals(otherAttribute);
                    build.gameObjectSameValues.emplace(thisAttribute->getName(), samePropertyValue);
                }
            }
        }
    }

    // Show for all game objects, if the components are in the same order and are the same
    for (size_t i = 0; i < gameObjects.size(); i++)
    {
        unsigned int thisComponentCount = static_cast<unsigned int>(gameObjects[i]->getComponents()->size());
        if (0 == thisComponentCount || false == build.componentsAreSame)
        {
            break;
        }

        NOWA::GameObject* thisGameObject = gameObjects[i];

        NOWA::GameObject* nextGameObject = nullptr;
        if (i < gameObjects.size() - 1)
        {
            nextGameObject = gameObjects[i + 1];
            // Component count must be the same
            unsigned int nextComponentCount = static_cast<unsigned int>(nextGameObject->getComponents()->size());
            if (nextComponentCount != thisComponentCount)
            {
                build.componentsAreSame = false;
                break;
            }
        }

        for (unsigned int j = 0; j < thisComponentCount; j++)
        {
            NOWA::GameObjectCompPtr thisGameObjectComponent = std::get<NOWA::COMPONENT>(gameObjects[i]->getComponents()->at(j));

            // Only validate several if there is at least one other game object
            if (nullptr != nextGameObject)
            {
                NOWA::GameObjectCompPtr nextGameObjectComponent = std::get<NOWA::COMPONENT>(gameObjects[i + 1]->getComponents()->at(j));
                // If the component name of the text game object does not match this game object, skip everything
                if (thisGameObjectComponent->getClassName() != nextGameObjectComponent->getClassName())
                {
                    build.componentsAreSame = false;
                    break;
                }

                auto thisAttributes = std::get<NOWA::COMPONENT>(thisGameObject->getComponents()->at(j))->getAttributes();
                auto nextAttributes = std::get<NOWA::COMPONENT>(nextGameObject->getComponents()->at(j))->getAttributes();

                unsigned int k = 0;
                for (auto it = thisAttributes.cbegin(); it != thisAttributes.cend(); ++it)
                {
                    NOWA::Variant* thisAttribute = it->second;
                    NOWA::Variant* otherAttribute = nextAttributes[k++].second;
                    if (nullptr != otherAttribute)
                    {
                        // Internally checks if the value is the same
                        bool samePropertyValue = thisAttribute->equals(otherAttribute);
                        build.componentSameValues.emplace(thisAttribute->getName(), samePropertyValue);
                    }
                }
            }
        }
    }

    if (true == build.componentsAreSame)
    {
        const size_t count = gameObjects[0]->getComponents()->size();
        build.components.resize(count);
        for (size_t j = 0; j < count; j++)
        {
            // Build components vector, to be able to configure values for several components
            build.components[j].resize(gameObjects.size());
            for (size_t k = 0; k < gameObjects.size(); k++)
            {
                build.components[j][k] = std::get<NOWA::COMPONENT>(gameObjects[k]->getComponents()->at(j)).get();
            }
        }
    }

    // Create the info panel first, so that property descriptions (showDescription -> setInfo) do already work during the build
    this->propertiesPanelInfo = new PropertiesPanelInfo();
    this->propertiesPanelView2->addItem(this->propertiesPanelInfo);
    build.infoCreationClientWidth = this->propertiesPanelInfo->getPanelCell()->getClient()->getWidth();

    // Create properties panel for the game object
    PropertiesPanelDynamic* gameObjectPropertiesPanel = new PropertiesPanelGameObject(gameObjects, "GameObject");
    gameObjectPropertiesPanel->setEditorManager(this->editorManager);
    gameObjectPropertiesPanel->setPropertiesPanelInfo(this->propertiesPanelInfo);
    this->propertiesPanelView1->addItem(gameObjectPropertiesPanel);

    build.currentPanel = gameObjectPropertiesPanel;
    build.panelCreationClientWidth = gameObjectPropertiesPanel->getPanelCell()->getClient()->getWidth();
    build.panelClientShrunk = false;
    build.active = true;

    // First chunk right now, so that the top of the panel is already visible in this frame
    this->runIncrementalBuildChunk();

    // The rest is built at each frame start, until finished or cancelled
    if (true == build.active && false == build.frameListenerAdded)
    {
        MyGUI::Gui::getInstance().eventFrameStart += MyGUI::newDelegate(this, &PropertiesPanel::onIncrementalBuildFrameStart);
        build.frameListenerAdded = true;
    }
}

void PropertiesPanel::cancelIncrementalBuild(void)
{
    IncrementalBuild& build = this->incrementalBuild;

    build.active = false;
    build.stage = IncrementalBuild::DONE;
    build.currentPanel = nullptr;
    build.panelClientShrunk = false;
    build.gameObjectIds.clear();
    build.gameObjects.clear();
    build.components.clear();
    build.gameObjectSameValues.clear();
    build.componentSameValues.clear();

    if (true == build.frameListenerAdded)
    {
        // Attention: May be called from within the frame start event itself, MyGUI's multi delegate supports that (like BasePanelView::updateView does)
        MyGUI::Gui::getInstance().eventFrameStart -= MyGUI::newDelegate(this, &PropertiesPanel::onIncrementalBuildFrameStart);
        build.frameListenerAdded = false;
    }
}

void PropertiesPanel::finishIncrementalBuild(void)
{
    IncrementalBuild& build = this->incrementalBuild;

    if (false == build.componentsAreSame && nullptr != this->propertiesPanelInfo)
    {
        this->propertiesPanelInfo->setInfo("Components do mismatch\n and hence are not visible\n for several GameObjects.");
    }

    // Scrolls to the selected component
    if (true == build.hasComponentScrollPosition)
    {
        NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.2f));
        delayProcess->attachChild(NOWA::ProcessPtr(new SetScrollPositionProcess(this->propertiesPanelView1, build.componentScrollPosition)));
        NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
    }

    // Set remembered scroll position after everything has been built (with delay, so that the view did update its scroll range)
    if (-1 != build.restoreScrollPosition)
    {
        NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.2f));
        delayProcess->attachChild(NOWA::ProcessPtr(new SetScrollPositionProcess(this->propertiesPanelView1, build.restoreScrollPosition)));
        NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
    }

    this->cancelIncrementalBuild();
}

bool PropertiesPanel::validateIncrementalBuild(void)
{
    IncrementalBuild& build = this->incrementalBuild;

    // Game objects may have been deleted between two frames, so check that each id still resolves to the same game object
    NOWA::GameObjectController* gameObjectController = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController();
    if (nullptr == gameObjectController)
    {
        return false;
    }

    for (size_t i = 0; i < build.gameObjectIds.size(); i++)
    {
        NOWA::GameObjectPtr gameObjectPtr = gameObjectController->getGameObjectFromId(build.gameObjectIds[i]);
        if (nullptr == gameObjectPtr || gameObjectPtr.get() != build.gameObjects[i])
        {
            return false;
        }
    }

    // Components may have been added, deleted or moved between two frames
    for (size_t k = 0; k < build.gameObjects.size() && false == build.components.empty(); k++)
    {
        auto components = build.gameObjects[k]->getComponents();
        if (components->size() != build.components.size())
        {
            return false;
        }

        for (size_t j = 0; j < build.components.size(); j++)
        {
            if (std::get<NOWA::COMPONENT>(components->at(j)).get() != build.components[j][k])
            {
                return false;
            }
        }
    }

    return true;
}

bool PropertiesPanel::processIncrementalBuildStep(void)
{
    // Does one small piece of work (one property, one panel or the info data). Returns true, if there is more work to do.
    IncrementalBuild& build = this->incrementalBuild;

    switch (build.stage)
    {
    case IncrementalBuild::GAME_OBJECT_ATTRIBUTES:
    {
        auto& attributes = build.gameObjects[0]->getAttributes();
        if (build.nextAttribute < attributes.size())
        {
            const auto& attribute = attributes[build.nextAttribute++];

            // Last param is whether the property has the same value for all selected game objects
            bool allValuesSame = true;
            if (build.gameObjects.size() > 1)
            {
                const auto found = build.gameObjectSameValues.find(attribute.first);
                allValuesSame = found != build.gameObjectSameValues.cend() && true == found->second;
            }
            build.currentPanel->addProperty(build.gameObjects[0], attribute.first, attribute.second, allValuesSame);
            return true;
        }

        this->restorePanelClientWidth();
        build.currentPanel = nullptr;
        build.nextAttribute = 0;
        build.stage = (true == build.componentsAreSame && false == build.components.empty()) ? IncrementalBuild::COMPONENT_PANEL : IncrementalBuild::INFO_DATA;
        return true;
    }
    case IncrementalBuild::COMPONENT_PANEL:
    {
        if (build.nextComponent >= build.components.size())
        {
            build.stage = IncrementalBuild::INFO_DATA;
            return true;
        }

        NOWA::GameObjectComponent* thisComponent = build.components[build.nextComponent][0];

        Ogre::String componentName = thisComponent->getClassName();
        size_t found = componentName.find("Component");
        if (Ogre::String::npos != found)
        {
            // Remove the component part, because the names will become to long
            componentName = componentName.substr(0, found);
        }

        PropertiesPanelComponent* componentPropertiesPanel = new PropertiesPanelComponent(build.gameObjects, build.components[build.nextComponent], componentName + " (" + Ogre::StringConverter::toString(thisComponent->getOccurrenceIndex()) + ")");

        componentPropertiesPanel->setEditorManager(this->editorManager);
        componentPropertiesPanel->setPropertiesPanelInfo(this->propertiesPanelInfo);

        // Add the component to view
        this->propertiesPanelView1->addItem(componentPropertiesPanel);

        // Adds this component pointer as user data, in order to set expand flag on the component
        componentPropertiesPanel->getPanelCell()->getMainWidget()->setUserData(MyGUI::Any(thisComponent));

        bool minimize = false == thisComponent->getIsExpanded();
        if (true == minimize)
        {
            componentPropertiesPanel->getPanelCell()->setClientHeight(26, false);
            componentPropertiesPanel->getPanelCell()->setMinimized(minimize);
        }

        build.currentPanel = componentPropertiesPanel;
        // Freshly created, so the client has still its creation width
        build.panelCreationClientWidth = componentPropertiesPanel->getPanelCell()->getClient()->getWidth();
        build.panelClientShrunk = false;
        build.nextAttribute = 0;
        build.stage = IncrementalBuild::COMPONENT_ATTRIBUTES;
        return true;
    }
    case IncrementalBuild::COMPONENT_ATTRIBUTES:
    {
        NOWA::GameObjectComponent* thisComponent = build.components[build.nextComponent][0];
        auto& compAttributes = thisComponent->getAttributes();
        if (build.nextAttribute < compAttributes.size())
        {
            const auto& attribute = compAttributes[build.nextAttribute++];

            // Nothing to validate, just one game object, so add default way. Else last param is whether the property has the same value for all selected game objects
            bool allValuesSame = true;
            if (false == build.componentSameValues.empty())
            {
                const auto found = build.componentSameValues.find(attribute.first);
                allValuesSame = found != build.componentSameValues.cend() && true == found->second;
            }
            build.currentPanel->addProperty(build.gameObjects[0], attribute.first, attribute.second, allValuesSame);
            return true;
        }

        this->restorePanelClientWidth();

        // In order to scroll: Position is negative
        build.overallScrollPosition -= build.currentPanel->heightCurrent;

        // Remembers the position of the selected component, scrolled to when the build is finished
        if (build.componentIndex > 0 && build.nextComponent == build.componentIndex)
        {
            build.componentScrollPosition = build.overallScrollPosition;
            build.hasComponentScrollPosition = true;
        }

        build.currentPanel = nullptr;
        build.nextComponent++;
        build.stage = IncrementalBuild::COMPONENT_PANEL;
        return true;
    }
    case IncrementalBuild::INFO_DATA:
    {
        // Same as for the properties: Lay out with the creation width and let MyGUI's alignment stretch to the real width afterwards
        MyGUI::Widget* infoClient = this->propertiesPanelInfo->getPanelCell()->getClient();
        const int infoClientWidth = infoClient->getWidth();
        if (infoClientWidth != build.infoCreationClientWidth)
        {
            infoClient->setSize(build.infoCreationClientWidth, infoClient->getHeight());
        }

        this->propertiesPanelInfo->listData(build.gameObjects[0]);

        if (infoClientWidth != build.infoCreationClientWidth)
        {
            infoClient->setSize(infoClientWidth, infoClient->getHeight());
        }
        build.stage = IncrementalBuild::DONE;
        return false;
    }
    default:
        return false;
    }
}

void PropertiesPanel::runIncrementalBuildChunk(void)
{
    IncrementalBuild& build = this->incrementalBuild;

    if (false == build.active)
    {
        return;
    }

    // Within one chunk nothing else runs on the render thread, so validating once per chunk is enough
    if (false == this->validateIncrementalBuild())
    {
        this->cancelIncrementalBuild();
        return;
    }

    const unsigned int buildId = build.buildId;
    const double chunkStartMs = getPropertiesBuildTimeMs();
    bool moreWork = true;

    this->applyPanelCreationWidth();

    while (true == moreWork)
    {
        moreWork = this->processIncrementalBuildStep();

        // A step may have caused a clear or a new build (re-entry), then this chunk must not touch anything anymore
        if (false == build.active || buildId != build.buildId)
        {
            return;
        }

        if (getPropertiesBuildTimeMs() - chunkStartMs >= propertiesBuildBudgetMs)
        {
            break;
        }
    }

    // Until the next chunk, the panel view may set the real width again
    this->restorePanelClientWidth();

    const double chunkMs = getPropertiesBuildTimeMs() - chunkStartMs;
    build.chunkCount++;
    if (chunkMs > build.maxChunkMs)
    {
        build.maxChunkMs = chunkMs;
    }

    if (false == moreWork)
    {
        this->finishIncrementalBuild();
    }
}

void PropertiesPanel::applyPanelCreationWidth(void)
{
    IncrementalBuild& build = this->incrementalBuild;

    if (nullptr == build.currentPanel || true == build.panelClientShrunk)
    {
        return;
    }

    MyGUI::Widget* client = build.currentPanel->getPanelCell()->getClient();
    build.panelRestoreClientWidth = client->getWidth();
    if (build.panelRestoreClientWidth != build.panelCreationClientWidth)
    {
        // Already created widgets are shrunk by MyGUI's alignment and stretched back in restorePanelClientWidth, so they keep their layout
        client->setSize(build.panelCreationClientWidth, client->getHeight());
        build.panelClientShrunk = true;
    }
}

void PropertiesPanel::restorePanelClientWidth(void)
{
    IncrementalBuild& build = this->incrementalBuild;

    if (nullptr == build.currentPanel || false == build.panelClientShrunk)
    {
        return;
    }

    MyGUI::Widget* client = build.currentPanel->getPanelCell()->getClient();
    client->setSize(build.panelRestoreClientWidth, client->getHeight());
    build.panelClientShrunk = false;
}

void PropertiesPanel::onTransformRefreshFrameStart(float timeSinceLastFrame)
{
    if (0 == this->transformRefreshGameObjectId)
    {
        return;
    }

    // A few times per second is enough
    this->transformRefreshTimer -= timeSinceLastFrame;
    if (this->transformRefreshTimer > 0.0f)
    {
        return;
    }
    this->transformRefreshTimer = 0.1f;

    this->refreshTransformValues();
}

void PropertiesPanel::refreshTransformValues(void)
{
    // Attention: The panel showed the transform from the moment it has been built. Moving the game object afterwards (gizmo, physics, undo, lua) left the old values in the edit boxes,
    // and accepting one of them (e.g. after changing just x) moved the game object back to the old values or not at all. So the edit boxes follow the scene node.
    PropertiesPanelDynamic* gameObjectPanel = this->getPropertiesPanelItem(0);
    if (nullptr == gameObjectPanel || 1 != gameObjectPanel->gameObjects.size())
    {
        return;
    }

    // The game object may have been deleted meanwhile, so never touch the panel's raw pointer, before the id resolves to the very same game object
    NOWA::GameObjectController* gameObjectController = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController();
    if (nullptr == gameObjectController)
    {
        return;
    }

    NOWA::GameObjectPtr gameObjectPtr = gameObjectController->getGameObjectFromId(this->transformRefreshGameObjectId);
    if (nullptr == gameObjectPtr || gameObjectPtr.get() != gameObjectPanel->gameObjects[0] || nullptr == gameObjectPtr->getSceneNode())
    {
        return;
    }

    Ogre::SceneNode* sceneNode = gameObjectPtr->getSceneNode();
    MyGUI::Widget* keyFocusWidget = MyGUI::InputManager::getInstance().getKeyFocusWidget();

    for (MyGUI::Widget* widget : gameObjectPanel->itemsEdit)
    {
        MyGUI::EditBox* edit = widget->castType<MyGUI::EditBox>(false);
        if (nullptr == edit)
        {
            continue;
        }

        // Never overwrite, what the user is typing right now
        if (keyFocusWidget == edit)
        {
            continue;
        }

        NOWA::Variant** attribute = edit->getUserData<NOWA::Variant*>(false);
        if (nullptr == attribute || nullptr == *attribute)
        {
            continue;
        }

        // Same rounding as in PropertiesPanelDynamic::addProperty
        Ogre::Vector3 value;
        if (NOWA::GameObject::AttrPosition() == (*attribute)->getName())
        {
            value = NOWA::MathHelper::getInstance()->round(sceneNode->_getDerivedPositionUpdated(), 5);
        }
        else if (NOWA::GameObject::AttrOrientation() == (*attribute)->getName())
        {
            value = NOWA::MathHelper::getInstance()->quatToDegreesRounded(sceneNode->_getDerivedOrientationUpdated());
        }
        else if (NOWA::GameObject::AttrScale() == (*attribute)->getName())
        {
            value = NOWA::MathHelper::getInstance()->round(sceneNode->_getDerivedScale(), 5);
        }
        else
        {
            continue;
        }

        const Ogre::String text = Ogre::StringConverter::toString(value);
        const Ogre::String currentText = edit->getOnlyText();
        if (currentText != text)
        {
            edit->setOnlyText(text);
            // Like in addProperty: The attribute gets the shown value too, so that the equality check and the undo snapshot in notifyEditSelectAccept use the current value
            (*attribute)->setValue(value);
        }
    }
}

void PropertiesPanel::onIncrementalBuildFrameStart(float timeSinceLastFrame)
{
    this->runIncrementalBuildChunk();
}

void PropertiesPanel::handleRefreshPropertiesPanel(NOWA::EventDataPtr eventData)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        // Attention: this guard used to be missing, which broke every modal dialog opened
        // from the properties panel.
        //
        // showProperties() calls clearProperties() -> removeAllItems(), which destroys every
        // PropertiesPanelDynamic item, and PropertiesPanelDynamic::shutdown() deletes its
        // openSaveFileDialog member. So a refresh arriving while the file dialog is up takes
        // the dialog down with it - the dialog is created, shown, and immediately destroyed,
        // with no exception and nothing suspicious in the debugger.
        //
        // The colour dialog appeared to be unaffected only because it lives in the
        // ColourPanelManager singleton rather than in the panel item, so it survives the
        // rebuild. Both dialogs set the flag to false before opening (see
        // PropertiesPanelComponent::buttonHit and PropertiesPanelGameObject::buttonHit);
        // PropertiesPanelComponent::notifyEndDialog sets it back to true when the dialog is
        // accepted.
        //
        // getShowPropertiesFlag() is self-resetting: it returns the current value and sets
        // the flag back to true, so it must be queried exactly once per refresh.
        if (false == PropertiesPanel::getShowPropertiesFlag())
        {
            return;
        }

        this->showProperties();
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PropertiesPanel::handleRefreshPropertiesPanel");
}

PropertiesPanelDynamic* PropertiesPanel::getPropertiesPanelItem(size_t index)
{
    if (0 == this->propertiesPanelView1->getItemCount())
    {
        return nullptr;
    }
    if (index >= this->propertiesPanelView1->getItemCount())
    {
        return nullptr;
    }
    return dynamic_cast<PropertiesPanelDynamic*>(this->propertiesPanelView1->getItem(index));
}

void PropertiesPanel::setShowPropertiesFlag(bool bShowProperties)
{
    PropertiesPanel::bShowProperties = bShowProperties;
}

bool PropertiesPanel::getShowPropertiesFlag(void)
{
    bool tempShowProperties = PropertiesPanel::bShowProperties;
    PropertiesPanel::bShowProperties = true;
    return tempShowProperties;
}

/////////////////////////////////////////////////////////////////////////////

PropertiesPanelInfo::PropertiesPanelInfo() : BasePanelViewItem("PropertiesPanelInfo.layout"), heightCurrent(8) // Need space for property info
{
}

void PropertiesPanelInfo::initialise()
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        mPanelCell->setCaption("Info");
        mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        assignWidget(this->propertyInfo, "propertyInfo");
        this->propertyInfo->setVisible(false); // hidden by default; setInfo() can re-show it if actually used
        this->propertyInfo->setEditMultiLine(true);
        this->propertyInfo->setTextAlign(MyGUI::Align::Left | MyGUI::Align::Top);
        this->propertyInfo->setEditWordWrap(true);
        this->propertyInfo->setEditStatic(false);
        this->propertyInfo->setEditReadOnly(true);
        this->propertyInfo->showVScroll(true);
        this->propertyInfo->showHScroll(false);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelInfo::initialise");
}

void PropertiesPanelInfo::shutdown()
{
    // Threadsafe from the outside
    // Move the vectors for render thread cleanup
    auto textItems = std::move(this->itemsText);
    auto editItems = std::move(this->itemsEdit);

    // Ensure main thread doesn't touch them anymore
    this->itemsText.clear();
    this->itemsEdit.clear();

    for (auto* widget : textItems)
    {
        if (widget)
        {
            MyGUI::Gui::getInstance().destroyWidget(widget);
        }
    }

    for (auto* widget : editItems)
    {
        if (widget)
        {
            MyGUI::Gui::getInstance().destroyWidget(widget);
        }
    }
}

void PropertiesPanelInfo::setInfo(const Ogre::String& info)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, info]()
    {
        this->propertyInfo->setOnlyText(info);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelInfo::setInfo");
}

void PropertiesPanelInfo::listData(NOWA::GameObject* gameObject)
{
    if (nullptr == gameObject)
    {
        return;
    }

    const unsigned long gameObjectId = gameObject->getId();

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, gameObjectId]()
    {
        // Frisch auflösen auf dem Renderthread: der zur Enqueue-Zeit gecachte Rohzeiger
        // koennte inzwischen ungueltig sein (z. B. weil ein Szenenwechsel dazwischen kam).
        NOWA::GameObjectPtr gameObjectPtr = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(gameObjectId);
        if (nullptr == gameObjectPtr)
        {
            // GameObject existiert nicht mehr (Szene gewechselt / geloescht) - sauber abbrechen.
            return;
        }

        NOWA::GameObject* gameObject = gameObjectPtr.get();
        const int height = 26;
        const int heightStep = 28;
        const int widthStep = 3;

        const int keyLeft = 1;
        const int keyWidth = static_cast<int>(this->mWidgetClient->getWidth() * 0.8f);
        const int valueLeft = static_cast<int>(this->mWidgetClient->getWidth() * 0.8f + widthStep);
        const int valueWidth = static_cast<int>(this->mWidgetClient->getWidth() * 0.3f);

        for (size_t i = 0; i < gameObject->getComponents()->size(); i++)
        {
            Ogre::String className = NOWA::makeStrongPtr(gameObject->getComponentByIndex(i))->getClassName();
            Ogre::String information = NOWA::GameObjectFactory::getInstance()->getComponentFactory()->getComponentInfoText(className);
            Ogre::String fullText = className + "\n\n" + information;

            const int editWidth = static_cast<int>(this->mWidgetClient->getWidth() * 0.9f);
            const int minHeight = 60;
            const int maxHeight = 400;

            // Create with a provisional height first - real height is only known after
            // caption + word wrap are applied at this width.
            MyGUI::IntCoord coord = MyGUI::IntCoord(keyLeft, this->heightCurrent, editWidth, minHeight);
            MyGUI::EditBox* informationEdit = this->mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", coord, MyGUI::Align::HStretch | MyGUI::Align::Top);
            informationEdit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
            informationEdit->setTextAlign(MyGUI::Align::Left | MyGUI::Align::Top);
            informationEdit->setEditMultiLine(true);
            informationEdit->setEditWordWrap(true);
            informationEdit->setEditReadOnly(true);
            informationEdit->setEditStatic(false);
            informationEdit->setCaptionWithReplacing(fullText);

            // Now that width + wrapped text are set, ask MyGUI for the real required height.
            MyGUI::IntSize textSize = informationEdit->getTextSize();
            int informationHeight = Ogre::Math::Clamp(static_cast<int>(textSize.height) + 12, minHeight, maxHeight);
            informationEdit->setSize(editWidth, informationHeight);

            // Only show scrollbars if the text actually got clamped to maxHeight.
            bool needsScroll = static_cast<int>(textSize.height) + 12 > maxHeight;
            informationEdit->showVScroll(needsScroll);
            informationEdit->showHScroll(false); // word wrap is on, horizontal scroll is never needed/meaningful here
            informationEdit->setVisibleVScroll(true);

            // Reset scroll position to top - EditBox otherwise lands wherever the
            // cursor ended up after setCaptionWithReplacing, which is why the box
            // was showing mid-text instead of the start.
            informationEdit->setVScrollPosition(0);

            this->itemsText.push_back(informationEdit);
            this->heightCurrent += informationHeight + 2;
        }

        Ogre::Item* item = gameObject->getMovableObject<Ogre::Item>();
        if (nullptr != item)
        {
            ///////////////////////////////List all animations///////////////////////////////////////////////////////
            std::vector<Ogre::String> animationNames;
            Ogre::SkeletonInstance* skeleton = item->getSkeletonInstance();
            if (nullptr != skeleton)
            {
                MyGUI::TextBox* keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
                keyTextBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                keyTextBox->setCaption("Animations:");

                this->itemsText.push_back(keyTextBox);

                this->heightCurrent += heightStep;

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, item->getMesh()->getName() + "List all animations:");

                unsigned int i = 0;
                // list all animations
                for (auto& anim : skeleton->getAnimationsNonConst())
                {
                    // Set the key of the property
                    MyGUI::TextBox* keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
                    keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                    keyTextBox->setCaption("Animation: " + Ogre::StringConverter::toString(i));

                    this->itemsText.push_back(keyTextBox);

                    MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top);
                    edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    edit->setMouseHitThreshold(6, 6, 3, 3);
                    edit->setOnlyText(anim.getName().getFriendlyText());
                    edit->setEditReadOnly(true);

                    this->itemsEdit.push_back(edit);

                    this->heightCurrent += heightStep;
                    i++;

                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[AnimationBlenderV2] Animation name: '" + anim.getName().getFriendlyText() + "' length: " + Ogre::StringConverter::toString(anim.getDuration()) + " seconds");
                }

                MyGUI::Widget* separator = mWidgetClient->createWidget<MyGUI::Widget>("Separator3", MyGUI::IntCoord(keyLeft, this->heightCurrent, static_cast<int>(mWidgetClient->getWidth()), height), MyGUI::Align::HStretch | MyGUI::Align::Top);
                this->itemsText.push_back(separator);
                this->heightCurrent += heightStep / 2;

                ///////////////////////////////List all bones///////////////////////////////////////////////////////

                std::vector<Ogre::String> boneNames;

                keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, 100, height), MyGUI::Align::Left | MyGUI::Align::Top);
                keyTextBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                keyTextBox->setCaption("Bones of Skeleton: " + skeleton->getDefinition()->getNameStr());

                this->itemsText.push_back(keyTextBox);
                this->heightCurrent += heightStep;

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, item->getMesh()->getName() + "List all bones:");

                unsigned short numBones = skeleton->getNumBones();
                for (unsigned short iBone = 0; iBone < numBones; iBone++)
                {
                    Ogre::Bone* bone = skeleton->getBone(iBone);
                    if (nullptr == bone)
                    {
                        continue;
                    }

                    // Absolutely HAVE to create bone representations first. Otherwise we would get the wrong child count
                    // because an attached object counts as a child
                    // Would be nice to have a function that only gets the children that are bones...
                    unsigned short numChildren = bone->getNumChildren();
                    if (numChildren == 0)
                    {
                        bool unique = true;
                        for (size_t i = 0; i < boneNames.size(); i++)
                        {
                            if (boneNames[i] == bone->getName())
                            {
                                unique = false;
                                break;
                            }
                        }
                        if (true == unique)
                        {
                            boneNames.emplace_back(bone->getName());
                            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                                "-> Bone name: '" + bone->getName() + "' position: " + Ogre::StringConverter::toString(bone->getPosition()) + " orientation: " + Ogre::StringConverter::toString(bone->getOrientation()));
                        }
                    }
                    else
                    {
                        bool unique = true;
                        for (size_t i = 0; i < boneNames.size(); i++)
                        {
                            if (boneNames[i] == bone->getName())
                            {
                                unique = false;
                                break;
                            }
                        }
                        if (true == unique)
                        {
                            boneNames.emplace_back(bone->getName());
                            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                                "-> Bone name: '" + bone->getName() + "' position: " + Ogre::StringConverter::toString(bone->getPosition()) + " orientation: " + Ogre::StringConverter::toString(bone->getOrientation()));
                        }
                    }
                }

                // Add all available tag names to list

                for (size_t j = 0; j < boneNames.size(); j++)
                {
                    // Set the key of the property
                    MyGUI::TextBox* keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
                    keyTextBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                    keyTextBox->setCaption("Bone: " + Ogre::StringConverter::toString(j));

                    this->itemsText.push_back(keyTextBox);

                    MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top);
                    edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    edit->setOnlyText(boneNames[j]);
                    edit->setEditReadOnly(true);
                    this->itemsEdit.push_back(edit);

                    this->heightCurrent += heightStep;
                }

                separator = mWidgetClient->createWidget<MyGUI::Widget>("Separator3", MyGUI::IntCoord(keyLeft, this->heightCurrent, static_cast<int>(mWidgetClient->getWidth()), height), MyGUI::Align::HStretch | MyGUI::Align::Top);
                this->itemsText.push_back(separator);
                this->heightCurrent += heightStep / 2;

                int j = 0;

                auto simpleSoundComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::SimpleSoundComponent>(j));
                while (simpleSoundComponent != nullptr && simpleSoundComponent->getSound() != nullptr)
                {
                    MyGUI::TextBox* keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
                    keyTextBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                    keyTextBox->setCaption("SoundName: ");
                    this->itemsText.push_back(keyTextBox);

                    MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top);
                    edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    edit->setOnlyText(simpleSoundComponent->getSoundName());
                    edit->setEditReadOnly(true);
                    this->itemsEdit.push_back(edit);
                    this->heightCurrent += heightStep;

                    ///////////////////////////////////////////////////

                    keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
                    keyTextBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                    keyTextBox->setCaption("Length: ");
                    this->itemsText.push_back(keyTextBox);

                    edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top);
                    edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    edit->setOnlyText(Ogre::StringConverter::toString(simpleSoundComponent->getSound()->getLength()) + " Seconds");
                    edit->setEditReadOnly(true);
                    this->itemsEdit.push_back(edit);
                    this->heightCurrent += heightStep;

                    ///////////////////////////////////////////////////

                    keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
                    keyTextBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                    keyTextBox->setCaption("Frequency: ");
                    this->itemsText.push_back(keyTextBox);

                    edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top);
                    edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    edit->setOnlyText(Ogre::StringConverter::toString(simpleSoundComponent->getSound()->getFrequency()));
                    edit->setEditReadOnly(true);
                    this->itemsEdit.push_back(edit);
                    this->heightCurrent += heightStep;

                    ///////////////////////////////////////////////////

                    keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
                    keyTextBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                    keyTextBox->setCaption("Channels: ");
                    this->itemsText.push_back(keyTextBox);

                    edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top);
                    edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    edit->setOnlyText(Ogre::StringConverter::toString(simpleSoundComponent->getSound()->getChannelCount()));
                    edit->setEditReadOnly(true);
                    this->itemsEdit.push_back(edit);
                    this->heightCurrent += heightStep;

                    ///////////////////////////////////////////////////

                    keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
                    keyTextBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                    keyTextBox->setCaption("Bits per sample: ");
                    this->itemsText.push_back(keyTextBox);

                    edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top);
                    edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    edit->setOnlyText(Ogre::StringConverter::toString(simpleSoundComponent->getSound()->getBitsPerSample()));
                    edit->setEditReadOnly(true);
                    this->itemsEdit.push_back(edit);
                    this->heightCurrent += heightStep;

                    ///////////////////////////////////////////////////

                    keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
                    keyTextBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                    keyTextBox->setCaption("Data size: ");
                    this->itemsText.push_back(keyTextBox);

                    edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top);
                    edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    edit->setOnlyText(Ogre::StringConverter::toString(simpleSoundComponent->getSound()->getDataSize()));
                    edit->setEditReadOnly(true);
                    this->itemsEdit.push_back(edit);
                    this->heightCurrent += heightStep;

                    j++;
                    simpleSoundComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::SimpleSoundComponent>(j));

                    MyGUI::Widget* separator = mWidgetClient->createWidget<MyGUI::Widget>("Separator3", MyGUI::IntCoord(keyLeft, this->heightCurrent, static_cast<int>(mWidgetClient->getWidth()), height), MyGUI::Align::HStretch | MyGUI::Align::Top);
                    this->itemsText.push_back(separator);
                    this->heightCurrent += heightStep / 2;
                }
            }
        }

        mPanelCell->setClientHeight(this->heightCurrent, false);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelInfo::listData");
}

///////////////////////////////////////////////////////////////////////////////

PropertiesPanelDynamic::PropertiesPanelDynamic(const std::vector<NOWA::GameObject*>& gameObjects, const Ogre::String& name) :
    BasePanelViewItem(""),
    editorManager(nullptr),
    gameObjects(gameObjects),
    gameObject(gameObjects[0]),
    name(name),
    heightCurrent(0),
    propertiesPanelInfo(nullptr)
{
    this->openSaveFileDialog = new OpenSaveFileDialogExtended();
}

PropertiesPanelDynamic::~PropertiesPanelDynamic()
{
    auto openSaveFileDialogPtr = this->openSaveFileDialog;
    this->openSaveFileDialog = nullptr;

    if (openSaveFileDialogPtr)
    {
        // ATTENTION: Queue in destructor
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, openSaveFileDialogPtr]()
        {
            delete openSaveFileDialogPtr;
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelDynamic::~PropertiesPanelDynamic");
    }
}

void PropertiesPanelDynamic::setEditorManager(NOWA::EditorManager* editorManager)
{
    this->editorManager = editorManager;
}

void PropertiesPanelDynamic::setPropertiesPanelInfo(PropertiesPanelInfo* propertiesPanelInfo)
{
    this->propertiesPanelInfo = propertiesPanelInfo;
}

void PropertiesPanelDynamic::initialise()
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        mPanelCell->setCaption(this->name);
        mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        this->openSaveFileDialog->eventEndDialog = MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEndDialog);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelDynamic::initialise");
}

void PropertiesPanelDynamic::shutdown()
{
    // Threadsafe from the outside
    // this->itemsText.clear();

    // Move the vectors for render thread cleanup
    auto textItems = std::move(this->itemsText);

    // Ensure main thread doesn't touch them anymore
    this->itemsText.clear();

    for (auto* widget : textItems)
    {
        if (widget)
        {
            MyGUI::Gui::getInstance().destroyWidget(widget);
        }
    }

    for (size_t i = 0; i < this->itemsEdit.size(); ++i)
    {
        auto widget = this->itemsEdit[i];
        MyGUI::ItemBox* itemBox = widget->castType<MyGUI::ItemBox>(false);

        if (itemBox)
        {
            size_t count = itemBox->getItemCount();
            for (size_t pos = 0; pos < count; ++pos)
            {
                MyGUI::Widget* childWidget = itemBox->getWidgetByIndex(pos);
                if (childWidget)
                {
                    ImageData** data = childWidget->getUserData<ImageData*>(false);
                    if (data)
                    {
                        auto toDelete = *data;
                        delete toDelete;
                    }
                }
            }
        }
    }

    this->itemsEdit.clear();
    this->gameObject = nullptr;

    if (this->openSaveFileDialog)
    {
        auto toDelete = this->openSaveFileDialog;
        this->openSaveFileDialog = nullptr;

        delete toDelete;
    }
}

void PropertiesPanelDynamic::setVisibleCount(unsigned int count)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, count]()
    {
        const int heightStep = 28;
        int heightCurrent = 0;
        for (unsigned int pos = 0; pos < 16; ++pos)
        {
            if (pos < count)
            {
                this->itemsText[pos]->setVisible(true);
                this->itemsEdit[pos]->setVisible(true);
                heightCurrent += heightStep;
            }
            else
            {
                this->itemsText[pos]->setVisible(false);
                this->itemsEdit[pos]->setVisible(false);
            }
        }
        mPanelCell->setClientHeight(heightCurrent, true);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelDynamic::setVisibleCount");
}

void PropertiesPanelDynamic::addProperty(NOWA::GameObject* gameObject, const Ogre::String& name, NOWA::Variant* attribute, bool allValuesSame)
{
    if (false == attribute->isVisible())
    {
        return;
    }

    if (NOWA::GameObject::AttrDynamic() == attribute->getName())
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DYNAMIC-TRACE] panel shows dynamic=" + Ogre::StringConverter::toString(attribute->getBool()));
    }

    const int height = 26;
    const int heightStep = 28;
    const int widthStep = 3;

    const int keyLeft = 1;
    const int keyWidth = static_cast<int>(mWidgetClient->getWidth() * 0.8f);
    const int valueLeft = static_cast<int>(mWidgetClient->getWidth() * 0.8f + widthStep);
    const int valueWidth = static_cast<int>(mWidgetClient->getWidth() * 0.3f);

    // Add label when required
    if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionLabel()))
    {
        MyGUI::TextBox* label = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
        label->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        label->setCaption(attribute->getDescription());

        this->itemsEdit.push_back(label);
        this->heightCurrent += heightStep;
    }

    // Set the key of the property
    MyGUI::TextBox* keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
    keyTextBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
    keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
    keyTextBox->setCaption(name);
    keyTextBox->setNeedToolTip(true);
    keyTextBox->setUserString("tooltip", attribute->getDescription());
    keyTextBox->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);

    size_t found = attribute->getName().find("Id");
    if (found != Ogre::String::npos)
    {
        // Set tooltip with connected game object for the id
        auto connectedGameObject = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(attribute->getULong());
        if (nullptr != connectedGameObject)
        {
            keyTextBox->setUserString("tooltip", "GameObject: '" + connectedGameObject->getName() + "'");
        }
    }

    this->itemsText.push_back(keyTextBox);

    switch (attribute->getType())
    {
    case NOWA::Variant::VAR_BOOL:
    {
        MyGUI::Button* checkBox = mWidgetClient->createWidget<MyGUI::Button>("CheckBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
        // checkBox->setCaption(Ogre::StringConverter::toString(attribute->getInt()));
        checkBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        checkBox->setColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        checkBox->setUserData(MyGUI::Any(attribute));
        // Store also if all values are the same
        checkBox->setStateCheck(attribute->getBool());
        checkBox->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::buttonHit);
        checkBox->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
        checkBox->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
        checkBox->setNeedKeyFocus(true);
        checkBox->setNeedMouseFocus(true);
        checkBox->_setRootKeyFocus(true);
        checkBox->_setRootMouseFocus(true);

        if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
        {
            checkBox->setEnabled(false);
        }

        this->itemsEdit.push_back(checkBox);
        break;
    }
    case NOWA::Variant::VAR_INT:
    {
        if (false == attribute->hasConstraints())
        {
            MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
            if (true == allValuesSame)
            {
                edit->setOnlyText(Ogre::StringConverter::toString(attribute->getInt()));
            }
            else
            {
                edit->setOnlyText("0");
            }
            edit->setInvertSelected(false);
            edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
            edit->setEditReadOnly(attribute->isReadOnly());
            edit->setMouseHitThreshold(6, 6, 3, 3);
            // Really important to set the name of the property for the edit box, in order to identify later when a value has been changed, what to do
            // Store also if all values are the same
            edit->setUserData(MyGUI::Any(attribute));
            edit->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
            edit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
            edit->eventMouseLostFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseLostFocus);
            edit->eventRootMouseChangeFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseRootChangeFocus);
            edit->eventEditTextChange += MyGUI::newDelegate(this, &PropertiesPanelDynamic::editTextChange);
            edit->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);
            edit->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
            edit->setNeedKeyFocus(true);
            edit->setNeedMouseFocus(true);
            edit->getClientWidget()->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseDoubleClick);

            if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
            {
                edit->setEnabled(false);
            }

            this->itemsEdit.push_back(edit);
        }
        else
        {
            this->createIntSlider(valueWidth, valueLeft, height, name, attribute);
        }
        break;
    }
    case NOWA::Variant::VAR_UINT:
    {
        if (false == attribute->hasConstraints())
        {
            MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
            if (true == allValuesSame)
            {
                edit->setOnlyText(Ogre::StringConverter::toString(attribute->getUInt()));
            }
            else
            {
                edit->setOnlyText("0");
            }
            edit->setEditReadOnly(attribute->isReadOnly());
            edit->setMouseHitThreshold(6, 6, 3, 3);
            if (NOWA::GameObject::AttrCategoryId() == attribute->getName() || NOWA::GameObject::AttrRenderCategoryId() == attribute->getName())
            {
                edit->setEditReadOnly(true);
            }
            edit->setInvertSelected(false);
            edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
            edit->setUserData(MyGUI::Any(attribute));
            edit->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
            edit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
            edit->eventMouseLostFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseLostFocus);
            edit->eventRootMouseChangeFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseRootChangeFocus);
            edit->eventEditTextChange += MyGUI::newDelegate(this, &PropertiesPanelDynamic::editTextChange);
            edit->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);
            edit->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
            edit->setNeedKeyFocus(true);
            edit->setNeedMouseFocus(true);
            edit->getClientWidget()->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseDoubleClick);

            if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
            {
                edit->setEnabled(false);
            }

            this->itemsEdit.push_back(edit);
        }
        else
        {
            this->createIntSlider(valueWidth, valueLeft, height, name, attribute);
        }
        break;
    }
    case NOWA::Variant::VAR_ULONG:
    {
        if (false == attribute->hasConstraints())
        {
            MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
            if (true == allValuesSame)
            {
                edit->setOnlyText(Ogre::StringConverter::toString(attribute->getULong()));
            }
            else
            {
                edit->setOnlyText("0");
            }
            edit->setEditReadOnly(attribute->isReadOnly());
            edit->setMouseHitThreshold(6, 6, 3, 3);
            edit->setInvertSelected(false);
            edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
            edit->setUserData(MyGUI::Any(attribute));
            edit->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
            edit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
            edit->eventMouseLostFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseLostFocus);
            edit->eventRootMouseChangeFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseRootChangeFocus);
            edit->eventEditTextChange += MyGUI::newDelegate(this, &PropertiesPanelDynamic::editTextChange);
            edit->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);
            edit->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
            edit->setNeedKeyFocus(true);
            edit->setNeedMouseFocus(true);
            edit->getClientWidget()->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseDoubleClick);

            if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
            {
                edit->setEnabled(false);
            }

            this->itemsEdit.push_back(edit);
        }
        else
        {
            this->createIntSlider(valueWidth, valueLeft, height, name, attribute);
        }
        break;
    }
    case NOWA::Variant::VAR_REAL:
    {
        if (false == attribute->hasConstraints())
        {
            MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
            if (true == allValuesSame)
            {
                attribute->setValue(NOWA::MathHelper::getInstance()->round(attribute->getReal(), 5));
                edit->setOnlyText(Ogre::StringConverter::toString(attribute->getReal()));
            }
            else
            {
                edit->setOnlyText("0");
            }
            edit->setInvertSelected(false);
            edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
            edit->setEditReadOnly(attribute->isReadOnly());
            edit->setMouseHitThreshold(6, 6, 3, 3);
            edit->setUserData(MyGUI::Any(attribute));
            edit->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
            edit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
            edit->eventMouseLostFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseLostFocus);
            edit->eventRootMouseChangeFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseRootChangeFocus);
            edit->eventEditTextChange += MyGUI::newDelegate(this, &PropertiesPanelDynamic::editTextChange);
            edit->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);
            edit->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
            edit->setNeedKeyFocus(true);
            edit->setNeedMouseFocus(true);
            edit->getClientWidget()->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseDoubleClick);

            if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
            {
                edit->setEnabled(false);
            }

            this->itemsEdit.push_back(edit);
        }
        else
        {
            this->createRealSlider(valueWidth, valueLeft, height, name, attribute);
        }
        break;
    }
    case NOWA::Variant::VAR_VEC2:
    {
        MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
        if (true == allValuesSame)
        {
            attribute->setValue(NOWA::MathHelper::getInstance()->round(attribute->getVector2(), 5));
            edit->setOnlyText(Ogre::StringConverter::toString(attribute->getVector2()));
        }
        else
        {
            edit->setOnlyText("0 0");
        }
        edit->setInvertSelected(false);
        edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        edit->setEditReadOnly(attribute->isReadOnly());
        edit->setMouseHitThreshold(6, 6, 3, 3);
        // edit->setTextAlign(MyGUI::Align::Left);
        edit->setUserData(MyGUI::Any(attribute));
        edit->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
        edit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
        edit->eventMouseLostFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseLostFocus);
        edit->eventRootMouseChangeFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseRootChangeFocus);
        edit->eventEditTextChange += MyGUI::newDelegate(this, &PropertiesPanelDynamic::editTextChange);
        edit->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);
        edit->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
        edit->setNeedKeyFocus(true);
        edit->setNeedMouseFocus(true);
        edit->getClientWidget()->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseDoubleClick);

        if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
        {
            edit->setEnabled(false);
        }

        this->itemsEdit.push_back(edit);
        break;
    }
    case NOWA::Variant::VAR_VEC3:
    {
        MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);

        // Several game objects: Position, orientation and scale are entered relative (see PropertiesPanelGameObject::notifyEditSelectAccept), so always start with "0 0 0"
        const bool relativeTransform = this->gameObjects.size() > 1 && (attribute->getName() == NOWA::GameObject::AttrPosition() || attribute->getName() == NOWA::GameObject::AttrOrientation() || attribute->getName() == NOWA::GameObject::AttrScale());
        if (true == relativeTransform)
        {
            edit->setOnlyText("0 0 0");
        }
        else if (true == allValuesSame)
        {
            if (attribute->getName() == NOWA::GameObject::AttrPosition())
            {
                // Physics game object: The body has the real position at once, the scene node may still be interpolating towards it
                auto physicsComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::PhysicsComponent>());
                const Ogre::Vector3 rawPosition = (nullptr != physicsComponent && nullptr != physicsComponent->getBody()) ? physicsComponent->getPosition() : gameObject->getSceneNode()->_getDerivedPositionUpdated();
                Ogre::Vector3 position = NOWA::MathHelper::getInstance()->round(rawPosition, 5);
                attribute->setValue(position);
                edit->setOnlyText(Ogre::StringConverter::toString(position));
            }
            else if (attribute->getName() == NOWA::GameObject::AttrOrientation())
            {
                auto physicsComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::PhysicsComponent>());
                const Ogre::Quaternion rawOrientation = (nullptr != physicsComponent && nullptr != physicsComponent->getBody()) ? physicsComponent->getOrientation() : gameObject->getSceneNode()->_getDerivedOrientationUpdated();
                Ogre::Vector3 orientationDegrees = NOWA::MathHelper::getInstance()->quatToDegreesRounded(rawOrientation);
                attribute->setValue(orientationDegrees);
                edit->setOnlyText(Ogre::StringConverter::toString(orientationDegrees));
            }
            else if (attribute->getName() == NOWA::GameObject::AttrScale())
            {
                Ogre::Vector3 scale = NOWA::MathHelper::getInstance()->round(gameObject->getSceneNode()->_getDerivedScale(), 5);
                attribute->setValue(scale);
                edit->setOnlyText(Ogre::StringConverter::toString(scale));
            }
            else
            {
                // Round values up to 4 digits, so later when mouseLostFocus event is fired and the user just moved away from edit box so that the check between the attribute value and the
                // edit box value is the same and nothing is done
                attribute->setValue(NOWA::MathHelper::getInstance()->round(attribute->getVector3(), 5));
                edit->setOnlyText(Ogre::StringConverter::toString(attribute->getVector3()));
            }
        }
        else
        {
            edit->setOnlyText("0 0 0");
        }
        edit->setInvertSelected(false);
        edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        edit->setEditReadOnly(attribute->isReadOnly());
        edit->setMouseHitThreshold(6, 6, 3, 3);
        edit->setUserData(MyGUI::Any(attribute));
        edit->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
        edit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
        edit->eventMouseLostFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseLostFocus);
        edit->eventRootMouseChangeFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseRootChangeFocus);
        edit->eventEditTextChange += MyGUI::newDelegate(this, &PropertiesPanelDynamic::editTextChange);
        edit->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);
        edit->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
        edit->setNeedKeyFocus(true);
        edit->setNeedMouseFocus(true);
        edit->getClientWidget()->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseDoubleClick);

        if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
        {
            edit->setEnabled(false);
        }

        this->itemsEdit.push_back(edit);

        if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionColorDialog()))
        {
            MyGUI::Button* button = mWidgetClient->createWidget<MyGUI::Button>(MyGUI::WidgetStyle::Overlapped, "Button", MyGUI::IntCoord(valueLeft - 25, heightCurrent + 1, 20, 20), MyGUI::Align::Default, "Main", name + "button");
            button->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
            button->setCaption("..");
            button->setUserData(MyGUI::Any(attribute));
            button->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::buttonHit);
            this->itemsEdit.push_back(button);
        }
        break;
    }
    case NOWA::Variant::VAR_VEC4:
    {
        MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
        if (true == allValuesSame)
        {
            attribute->setValue(NOWA::MathHelper::getInstance()->round(attribute->getVector4(), 5));
            edit->setOnlyText(Ogre::StringConverter::toString(attribute->getVector4()));
        }
        else
        {
            edit->setOnlyText("0 0 0 0");
        }
        edit->setInvertSelected(false);
        edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        edit->setEditReadOnly(attribute->isReadOnly());
        edit->setMouseHitThreshold(6, 6, 3, 3);
        // edit->setTextAlign(MyGUI::Align::Left);
        edit->setUserData(MyGUI::Any(attribute));
        edit->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
        edit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
        edit->eventMouseLostFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseLostFocus);
        edit->eventRootMouseChangeFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseRootChangeFocus);
        edit->eventEditTextChange += MyGUI::newDelegate(this, &PropertiesPanelDynamic::editTextChange);
        edit->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);
        edit->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
        edit->setNeedKeyFocus(true);
        edit->setNeedMouseFocus(true);
        edit->getClientWidget()->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseDoubleClick);

        if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
        {
            edit->setEnabled(false);
        }

        this->itemsEdit.push_back(edit);

        if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionColorDialog()))
        {
            MyGUI::Button* button = mWidgetClient->createWidget<MyGUI::Button>(MyGUI::WidgetStyle::Overlapped, "Button", MyGUI::IntCoord(valueLeft - 25, heightCurrent + 1, 20, 20), MyGUI::Align::Default, "Main", name + "button");
            button->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
            button->setCaption("..");
            button->setUserData(MyGUI::Any(attribute));
            button->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::buttonHit);
            this->itemsEdit.push_back(button);
        }
        break;
    }
    case NOWA::Variant::VAR_LIST:
    {
        if (false == attribute->hasUserDataKey(NOWA::GameObject::AttrActionImage()))
        {
            // Check if autocomplete is enabled
            bool useAutoComplete = attribute->hasUserDataKey(NOWA::GameObject::AttrActionAutoComplete());

            if (true == useAutoComplete)
            {
                // Create search EditBox for filtering
                MyGUI::EditBox* searchEdit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth - 15, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name + "_search");
                searchEdit->setInvertSelected(false);
                searchEdit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                searchEdit->setMouseHitThreshold(6, 6, 3, 3);
                searchEdit->setEditStatic(false);
                searchEdit->setUserData(MyGUI::Any(attribute));
                searchEdit->setNeedKeyFocus(true);
                searchEdit->setNeedMouseFocus(true);

                // Link to the combo box
                searchEdit->setUserString("linkedComboName", name + "_combo");

                // Connect events
                searchEdit->eventEditTextChange += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onAutoCompleteTextChange);
                searchEdit->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onAutoCompleteKeyPressed);
                searchEdit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);

                if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
                {
                    searchEdit->setEnabled(false);
                }

                this->itemsEdit.push_back(searchEdit);

                this->heightCurrent += heightStep;

                // Create ComboBox for showing filtered results (acts as dropdown)
                MyGUI::ComboBox* comboBox = mWidgetClient->createWidget<MyGUI::ComboBox>("ComboBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth - 15, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name + "_combo");
                comboBox->setTextColour(MyGUIHelper::getInstance()->getTextSelectColour());
                comboBox->setMouseHitThreshold(6, 6, 3, 3);
                comboBox->setUserData(MyGUI::Any(attribute));
                comboBox->setNeedKeyFocus(true);
                comboBox->setNeedMouseFocus(true);
                comboBox->setEditReadOnly(true);

                comboBox->setUserString("linkedSearchName", name + "_search");

                // Populate with all items
                for (unsigned int i = 0; i < static_cast<unsigned int>(attribute->getList().size()); i++)
                {
                    comboBox->addItem(attribute->getList()[i]);
                }

                // Set current selected value
                comboBox->setOnlyText(attribute->getListSelectedValue());

                // Connect combo events
                comboBox->eventComboChangePosition += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onAutoCompleteComboChangePosition);
                comboBox->eventComboAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onAutoCompleteComboSelectAccept);
                comboBox->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
                comboBox->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
                comboBox->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onAutoCompleteComboMousePressed);

                if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
                {
                    comboBox->setEnabled(false);
                }

                this->itemsEdit.push_back(comboBox);

                this->heightCurrent += heightStep;
            }
            else
            {
                // Original ComboBox code for non-autocomplete lists
                MyGUI::ComboBox* comboBox = mWidgetClient->createWidget<MyGUI::ComboBox>("ComboBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth - 15, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
                comboBox->setTextColour(MyGUIHelper::getInstance()->getTextSelectColour());
                comboBox->setMouseHitThreshold(6, 6, 3, 3);

                if (attribute->getName() == NOWA::GameObject::AttrCategory())
                {
                    if (this->gameObjects.size() > 1)
                    {
                        comboBox->setEditStatic(false);
                    }

                    // Set all available categories + ability to add a new category
                    std::vector<Ogre::String> allCategories = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getAllCategoriesSoFar();
                    if (allCategories.size() > 0)
                    {
                        for (const auto& category : allCategories)
                        {
                            comboBox->addItem(category);
                        }
                    }
                    this->heightCurrent += heightStep;

                    MyGUI::TextBox* keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
                    keyTextBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                    keyTextBox->setCaption("New Category:");
                    this->itemsText.push_back(keyTextBox);

                    MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
                    edit->setInvertSelected(false);
                    edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    edit->setMouseHitThreshold(6, 6, 3, 3);
                    edit->setUserData(MyGUI::Any(attribute));
                    edit->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
                    edit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
                    edit->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);
                    edit->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
                    edit->setNeedKeyFocus(true);
                    edit->setNeedMouseFocus(true);

                    if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
                    {
                        edit->setEnabled(false);
                    }

                    this->itemsEdit.push_back(edit);
                }
                else if (attribute->getName() == NOWA::GameObject::AttrRenderCategory())
                {
                    if (this->gameObjects.size() > 1)
                    {
                        comboBox->setEditStatic(false);
                    }

                    // Set all available categories + ability to add a new render category
                    std::vector<Ogre::String> allRenderCategories = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getAllRenderCategoriesSoFar();
                    if (allRenderCategories.size() > 0)
                    {
                        for (const auto& renderCategory : allRenderCategories)
                        {
                            comboBox->addItem(renderCategory);
                        }
                    }
                    this->heightCurrent += heightStep;

                    MyGUI::TextBox* keyTextBox = mWidgetClient->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(keyLeft, heightCurrent, keyWidth, height), MyGUI::Align::Left | MyGUI::Align::Top);
                    keyTextBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    keyTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                    keyTextBox->setCaption("New Render Category:");
                    this->itemsText.push_back(keyTextBox);

                    MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
                    edit->setInvertSelected(false);
                    edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
                    edit->setMouseHitThreshold(6, 6, 3, 3);
                    edit->setUserData(MyGUI::Any(attribute));
                    edit->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
                    edit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
                    edit->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);
                    edit->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
                    edit->setNeedKeyFocus(true);
                    edit->setNeedMouseFocus(true);

                    if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
                    {
                        edit->setEnabled(false);
                    }

                    this->itemsEdit.push_back(edit);
                }
                else
                {
                    for (unsigned int i = 0; i < static_cast<unsigned int>(attribute->getList().size()); i++)
                    {
                        comboBox->addItem(attribute->getList()[i]);
                    }
                }

                comboBox->setOnlyText(attribute->getListSelectedValue());

                comboBox->setEditReadOnly(true);
                comboBox->setUserData(MyGUI::Any(attribute));
                comboBox->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
                comboBox->eventComboChangePosition += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyComboChangedPosition);
                comboBox->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
                comboBox->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
                comboBox->setNeedKeyFocus(true);
                comboBox->setNeedMouseFocus(true);

                if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
                {
                    comboBox->setEnabled(false);
                }

                this->itemsEdit.push_back(comboBox);
            }
        }
        else
        {
            MyGUI::ItemBox* itemBox = mWidgetClient->createWidget<MyGUI::ItemBox>("ItemBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth - 20, 700), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
            itemBox->requestCoordItem = MyGUI::newDelegate(this, &PropertiesPanelDynamic::requestCoordItem);
            itemBox->requestCreateWidgetItem = MyGUI::newDelegate(this, &PropertiesPanelDynamic::requestCreateWidgetItem);
            itemBox->requestDrawItem = MyGUI::newDelegate(this, &PropertiesPanelDynamic::requestDrawItem);
            itemBox->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);
            itemBox->setNeedKeyFocus(true);
            itemBox->setNeedMouseFocus(true);

            this->heightCurrent += 700;

            itemBox->setUserData(MyGUI::Any(attribute));

            for (unsigned int i = 0; i < static_cast<unsigned int>(attribute->getList().size()); i++)
            {
                auto item = attribute->getList().at(i);
                if (false == item.empty())
                {
                    itemBox->addItem(item);
                }
            }
            this->itemsEdit.push_back(itemBox);
        }
        break;
    }
    default:
    {
        // String
        MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
        edit->setInvertSelected(false);
        edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        edit->setMouseHitThreshold(6, 6, 3, 3);

        if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
        {
            edit->setEnabled(false);
        }

        if (true == allValuesSame)
        {
            edit->setOnlyText(attribute->getString());
            // Move the cursor to the beginning (index 0)
            edit->setTextCursor(0);
        }
        else
        {
            edit->setOnlyText("-several-");
        }
        // If its the name attribute of game object and several are selected, set read only
        if (this->gameObjects.size() > 1)
        {
            if (NOWA::GameObject::AttrName() == attribute->getName())
            {
                edit->setEditReadOnly(true);
            }
        }

        if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionMultiLine()))
        {
            edit->setEditMultiLine(true);
            edit->setTextAlign(MyGUI::Align::Left | MyGUI::Align::Top);
            edit->setVisibleVScroll(true);
            edit->setVisibleHScroll(true);
            edit->showHScroll(true);
            edit->showVScroll(true);
            edit->setEditWordWrap(true);
            /*
            Hmm, and what you expected wit this?.. VScroll is not designed to be parent widget. You need to create two separate widgets (Edit and Vscroll near it) and add event handler for eventScrollChangePosition and scroll your text with it. You
            also can use mouse wheel in Edit :) aclysma wrote: 1) The HScroll does not seem to affect the edit box. I tried with the HScroll on the outside and inside of the edit box. Why it should affect? It's two separate widgets. aclysma wrote: 2)
            Auto-scroll. I am assuming I need to check that the edit box cursor index equals the length of text in the edit box. If this is true and I add more text, then I need to put the cursor at the end or somehow tell the scrollbar to scroll the
            full way down. I haven't looked too much into this as #1 has me stuck for now :) Well, we have such functionality for List, we'll add Scroll to Edit, but later.
            */
            edit->setSize(edit->getWidth(), heightStep * 5);
            this->heightCurrent += (heightStep * 4);
        }

        edit->setUserData(MyGUI::Any(attribute));
        edit->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
        edit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
        edit->eventMouseLostFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseLostFocus);
        edit->eventRootMouseChangeFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseRootChangeFocus);
        edit->eventEditTextChange += MyGUI::newDelegate(this, &PropertiesPanelDynamic::editTextChange);
        edit->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);
        edit->eventKeyButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onKeyButtonPressed);

        edit->setNeedKeyFocus(true);
        edit->setNeedMouseFocus(true);
        edit->getClientWidget()->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseDoubleClick);

        // edit->setMaxTextLength(15);
        this->itemsEdit.push_back(edit);

        if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionFileOpenDialog()))
        {
            MyGUI::Button* button = mWidgetClient->createWidget<MyGUI::Button>(MyGUI::WidgetStyle::Overlapped, "Button", MyGUI::IntCoord(valueLeft - 25, heightCurrent + 1, 20, 20), MyGUI::Align::Default, "Main", name + "button");
            button->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
            button->setCaption("..");
            button->setUserData(MyGUI::Any(attribute));
            button->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::buttonHit);
            this->itemsEdit.push_back(button);
        }
        else if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionGenerateLuaFunction()))
        {
            MyGUI::Button* button = mWidgetClient->createWidget<MyGUI::Button>(MyGUI::WidgetStyle::Overlapped, "Button", MyGUI::IntCoord(valueLeft - 25, heightCurrent + 1, 20, 20), MyGUI::Align::Default, "Main", name + "button");
            button->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
            button->setDepth(0);
            button->setCaption("G");
            button->setUserData(MyGUI::Any(attribute));
            button->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::buttonHit);
            this->itemsEdit.push_back(button);
        }
        else if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionLuaScript()))
        {
            MyGUI::Button* button = mWidgetClient->createWidget<MyGUI::Button>(MyGUI::WidgetStyle::Overlapped, "Button", MyGUI::IntCoord(valueLeft - 25, heightCurrent + 1, 20, 20), MyGUI::Align::Default, "Main", name + "button");
            button->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
            button->setCaption("L");
            button->setUserData(MyGUI::Any(attribute));
            button->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::buttonHit);
            this->itemsEdit.push_back(button);
        }

        if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionExec()))
        {
            MyGUI::Button* button =
                mWidgetClient->createWidget<MyGUI::Button>(MyGUI::WidgetStyle::Overlapped, "Button", MyGUI::IntCoord(valueLeft, heightCurrent, valueWidth - 15, height), MyGUI::Align::HStretch | MyGUI::Align::Top, "Main", name + "_exec");

            button->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
            button->setCaption(attribute->getString());
            button->setUserData(MyGUI::Any(attribute));
            button->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onExecButtonHit);

            this->itemsEdit.push_back(button);

            this->heightCurrent += heightStep;
            mPanelCell->setClientHeight(heightCurrent);

            return;
        }
        break;
    }
    }

    if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionSeparator()))
    {
        this->heightCurrent += heightStep;
        this->itemsEdit.push_back(this->addSeparator());
        this->heightCurrent += heightStep / 2;
    }

    this->heightCurrent += heightStep;
    mPanelCell->setClientHeight(heightCurrent);
}

void PropertiesPanelDynamic::createRealSlider(const int& valueWidth, const int& valueLeft, const int& height, const Ogre::String& name, NOWA::Variant*& attribute)
{
    // If constraints, create slider and edit box
    int sliderWidth = valueWidth + 20;
    MyGUI::ScrollBar* slider = mWidgetClient->createWidget<MyGUI::ScrollBar>("SliderH", MyGUI::IntCoord(valueLeft, heightCurrent + 1, sliderWidth, height - 4), MyGUI::Align::Left | MyGUI::Align::Top, "slider" + name);
    // slider->setScrollPage(1);
    // slider->setScrollWheelPage(1);
    slider->setMoveToClick(true);

    if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
    {
        slider->setEnabled(false);
    }

    Ogre::Real currentValue = attribute->getReal();
    Ogre::Real lowBorder = attribute->getConstraints().first;
    Ogre::Real highBorder = attribute->getConstraints().second;

#if 0

	// Scroll range must be always one more (see internal implementation of scroll bar)
	Ogre::Real range = (Ogre::Math::Abs(highBorder - lowBorder) * 1000.0f) + 1.0f;
	
	// https://math.stackexchange.com/questions/51509/how-to-calculate-percentage-of-value-inside-arbitrary-range
	// Note: transform from - to absolute, only - is relevant, e.g. min: -200, max: 100: value a) -97, value b) 97 -> transform: +200 -> min: 0 max: 300 value a) 103, value b: 297

	Ogre::Real value = (currentValue - lowBorder) * 1000.0f;
	if (value >= range)
	{
		value = range - 1;
	}

	Ogre::Real interpolatedValue = NOWA::Interpolator::getInstance()->linearInterpolation(value * 1000.0f, lowBorder * 1000.0f, highBorder * 1000.0f, lowBorder * 1000.0f, highBorder * 1000.0f);
	slider->setScrollRange(static_cast<size_t>(range));
	slider->setScrollPosition(static_cast<size_t>(interpolatedValue));
	slider->setTrackSize(10);

	// Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "-->SliderValue: " + Ogre::StringConverter::toString(interpolatedValue));

	// slider->setTickStep((10.0f / range) * 1000.0f); Missing in MyGUI
	slider->eventScrollChangePosition += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyScrollChangePosition);
	slider->eventMouseButtonReleased += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifySliderMouseRelease);
	// slider->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);
#else
    // Ensure min is less than max
    if (lowBorder > highBorder)
    {
        std::swap(lowBorder, highBorder);
    }

    // Interpolate current value to an integer within the slider range
    // Calculate the range based on the min and max values
    const float valueRange = highBorder - lowBorder;
    const size_t range = 1000; // Precision of the slider

    // Interpolate current value to an integer within the slider range
    const size_t interpolatedValue = static_cast<size_t>((currentValue - lowBorder) / valueRange * range);

    // Set the slider's properties
    slider->setScrollRange(range + 1);            // Set the range of the slider
    slider->setScrollPosition(interpolatedValue); // Set initial position
    slider->setTrackSize(10);

    // Set the slider event listener to handle changes
    slider->eventScrollChangePosition += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyScrollChangePosition);
    slider->eventMouseButtonReleased += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifySliderMouseRelease);
#endif

    MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft + sliderWidth + 5, heightCurrent, valueWidth * 0.3f, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
    edit->setInvertSelected(false);
    edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
    edit->setMouseHitThreshold(6, 6, 3, 3);
    edit->setOnlyText(Ogre::StringConverter::toString(attribute->getReal()));
    edit->setUserData(MyGUI::Any(attribute));
    edit->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
    edit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
    // edit->eventMouseLostFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseLostFocus);
    edit->eventRootMouseChangeFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseRootChangeFocus);
    edit->eventEditTextChange += MyGUI::newDelegate(this, &PropertiesPanelDynamic::editTextChange);
    edit->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);

    // Pair the edit to the scrollbar and vice versa
    slider->setUserData(edit);
    edit->setUserString("slider" + name, "slider" + name);

    this->itemsEdit.push_back(slider);
    this->itemsEdit.push_back(edit);
}

void PropertiesPanelDynamic::createIntSlider(const int& valueWidth, const int& valueLeft, const int& height, const Ogre::String& name, NOWA::Variant*& attribute)
{
    // If constraints, create slider and edit box
    int sliderWidth = valueWidth + 20;
    MyGUI::ScrollBar* slider = mWidgetClient->createWidget<MyGUI::ScrollBar>("SliderH", MyGUI::IntCoord(valueLeft, heightCurrent + 1, sliderWidth, height - 4), MyGUI::Align::Left | MyGUI::Align::Top, "slider" + name);
    // slider->setScrollPage(1);
    // slider->setScrollWheelPage(1);
    slider->setMoveToClick(true);

    if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionReadOnly()))
    {
        slider->setEnabled(false);
    }

    Ogre::Real currentValue = attribute->getReal();
    Ogre::Real lowBorder = attribute->getConstraints().first;
    Ogre::Real highBorder = attribute->getConstraints().second;

    // Ensure min is less than max
    if (lowBorder > highBorder)
    {
        std::swap(lowBorder, highBorder);
    }

    // Calculate the range for the slider
    const size_t range = static_cast<size_t>(highBorder - lowBorder);

    // Calculate the current position within the range
    const size_t currentPosition = static_cast<size_t>(currentValue - lowBorder);
    // Set the slider's properties
    slider->setScrollRange(range + 1); // Range is inclusive, so add 1
    slider->setScrollPosition(currentPosition);
    slider->setTrackSize(10);
    slider->eventScrollChangePosition += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyScrollChangePosition);
    slider->eventMouseButtonReleased += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifySliderMouseRelease);

    MyGUI::EditBox* edit = mWidgetClient->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(valueLeft + sliderWidth + 5, heightCurrent, valueWidth * 0.3f, height), MyGUI::Align::HStretch | MyGUI::Align::Top, name);
    edit->setInvertSelected(false);
    edit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
    edit->setMouseHitThreshold(6, 6, 3, 3);
    edit->setOnlyText(Ogre::StringConverter::toString(attribute->getReal()));
    edit->setUserData(MyGUI::Any(attribute));
    edit->eventEditSelectAccept += MyGUI::newDelegate(this, &PropertiesPanelDynamic::notifyEditSelectAccept);
    edit->eventMouseSetFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::setFocus);
    // edit->eventMouseLostFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseLostFocus);
    edit->eventRootMouseChangeFocus += MyGUI::newDelegate(this, &PropertiesPanelDynamic::mouseRootChangeFocus);
    edit->eventEditTextChange += MyGUI::newDelegate(this, &PropertiesPanelDynamic::editTextChange);

    edit->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelDynamic::onMouseClick);

    // Pair the edit to the scrollbar and vice versa
    slider->setUserData(edit);
    edit->setUserString("slider" + name, "slider" + name);

    this->itemsEdit.push_back(slider);
    this->itemsEdit.push_back(edit);
}

void PropertiesPanelDynamic::requestCoordItem(MyGUI::ItemBox* sender, MyGUI::IntCoord& coord, bool drag)
{
    coord.set(0, 0, 68, 68);
}

void PropertiesPanelDynamic::requestCreateWidgetItem(MyGUI::ItemBox* sender, MyGUI::Widget* item)
{
    ImageData* imageData = new ImageData();

    MyGUI::ImageBox* imageBoxItem = item->createWidget<MyGUI::ImageBox>("ImageBox", MyGUI::IntCoord(2, 2, 64, 64 /*item->getWidth(), item->getHeight()*/), MyGUI::Align::Stretch);
    // Layer: Main, so that it will be selectable because its above the image box item
    MyGUI::ImageBox* imageBoxBack = item->createWidget<MyGUI::ImageBox>(MyGUI::WidgetStyle::Child, "ImageBox", MyGUI::IntCoord(0, 0, 68, 68 /*item->getWidth(), item->getHeight()*/), MyGUI::Align::Stretch, "Main");

    imageBoxItem->setAlpha(0.95f);
    // imageBoxBack->setAlpha(0.9f);
    imageData->setImageBoxBack(imageBoxBack);
    imageData->setImageBoxItem(imageBoxItem);

    imageBoxBack->setNeedMouseFocus(false);
    imageBoxItem->setNeedMouseFocus(false);
    item->setUserData(imageData);
}

void PropertiesPanelDynamic::requestDrawItem(MyGUI::ItemBox* sender, MyGUI::Widget* item, const MyGUI::IBDrawItemInfo& info)
{
    ImageData* data = *item->getUserData<ImageData*>(false);

    if (nullptr == data)
    {
        return;
    }

    Ogre::String resourceName = *sender->getItemDataAt<Ogre::String>(info.index);
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, info, sender, data, resourceName]()
    {
        if (info.update)
        {
            data->setResourceName(resourceName);

            static MyGUI::ResourceImageSetPtr resourceBack = nullptr;
            if (resourceBack == nullptr)
            {
                resourceBack = MyGUI::ResourceManager::getInstance().getByName("pic_ItemBackImage")->castType<MyGUI::ResourceImageSet>(false);
            }

            if (nullptr == resourceBack)
            {
                return;
            }

            data->getImageBoxBack()->setItemResourcePtr(resourceBack);
            data->getImageBoxBack()->setItemGroup("States");
        }

        if (info.active)
        {
            if (info.select)
            {
                data->getImageBoxBack()->setItemName("Select");
            }
            else
            {
                data->getImageBoxBack()->setItemName("Active");
            }
        }
        else if (info.select)
        {
            data->getImageBoxBack()->setItemName("Pressed");

            // Is implemented by game object and component, to react differently
            this->notifySetItemBoxData(sender, resourceName);
        }
        else
        {
            data->getImageBoxBack()->setItemName("Normal");
        }

        data->getImageBoxItem()->setItemName("Normal");
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelDynamic::requestDrawItem");
}

void PropertiesPanelDynamic::setFocus(MyGUI::Widget* sender, MyGUI::Widget* oldWidget)
{
    this->showDescription(sender);

    MyGUI::EditBox* editBox = sender->castType<MyGUI::EditBox>(false);
    if (nullptr != editBox)
    {
        Ogre::String name = editBox->getName();
        if (true == NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard()->isKeyDown(OIS::KC_LMENU))
        {
            NOWA::Variant** attribute = sender->getUserData<NOWA::Variant*>(false);
            if (attribute != nullptr)
            {
                auto connectedGameObject = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId((*attribute)->getULong());
                if (nullptr != connectedGameObject)
                {
                    editBox->setUserString("tooltip", connectedGameObject->getName());
                }
                MyGUIHelper::getInstance()->setDataForPairing(editBox, *attribute);
            }
        }
    }
}

void PropertiesPanelDynamic::mouseLostFocus(MyGUI::Widget* sender, MyGUI::Widget* oldWidget)
{
    // Does not work correctly
    /*MyGUI::EditBox* editBox = static_cast<MyGUI::EditBox*>(sender);
    if (nullptr != editBox)
    {
        Ogre::String adapted = sender->getUserString("Adapted");
        if ("true" == adapted)
        {
            this->notifyEditSelectAccept(editBox);
            sender->setUserString("Adapted", "false");
        }
        editBox->setTextSelection(0, 0);
    }*/
}

void PropertiesPanelDynamic::mouseRootChangeFocus(MyGUI::Widget* sender, bool bFocus)
{
    // When leaving an edit widget it loses the focus, so store the value
    if (false == bFocus)
    {
        MyGUI::EditBox* editBox = sender->castType<MyGUI::EditBox>(false);
        if (nullptr != editBox)
        {
            Ogre::String adapted = sender->getUserString("Adapted");
            if ("true" == adapted)
            {
                this->notifyEditSelectAccept(editBox);
                sender->setUserString("Adapted", "false");
            }
        }
    }
}

void PropertiesPanelDynamic::onKeyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode code, MyGUI::Char c)
{
    // Causes Schmaddel, as soon as Shift is pressed + Char
#if 0
	MyGUI::EditBox* editBox = sender->castType<MyGUI::EditBox>(false);
	if (nullptr != editBox)
	{
		size_t selectionStart = editBox->getTextSelectionStart();
		size_t selectionEnd = editBox->getTextSelectionEnd();
		size_t selectionLength = editBox->getTextSelectionLength();

		// When a whole text has been selected
		if (selectionStart != MyGUI::ITEM_NONE && selectionEnd != MyGUI::ITEM_NONE)
		{
			editBox->eraseText(selectionStart, selectionEnd - selectionStart);
		}
		else if (selectionLength != MyGUI::ITEM_NONE && selectionLength > 1)
		{
			editBox->eraseText(0, selectionLength);
		}
	}
#endif

    if (GetAsyncKeyState(VK_LCONTROL) && code == MyGUI::KeyCode::V)
    {
        MyGUI::EditBox* editBox = sender->castType<MyGUI::EditBox>(false);
        if (nullptr != editBox)
        {
            // Focus reset first — widget is guaranteed alive here
            MyGUIHelper::getInstance()->adaptFocus(sender, MyGUI::KeyCode::Return, this->itemsEdit);
            // Value acceptance second — may trigger panel rebuild
            this->notifyEditSelectAccept(editBox);
        }
    }
    // Adds new line if shift + enter is pressed
    else if (MyGUI::InputManager::getInstance().isShiftPressed() && code == MyGUI::KeyCode::Return)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender]()
        {
            MyGUI::EditBox* editBox = sender->castType<MyGUI::EditBox>(false);
            if (nullptr != editBox && true == editBox->getEditMultiLine())
            {
                //// Insert a new line at the current cursor position
                size_t cursorPos = editBox->getTextCursor();
                Ogre::String text = editBox->getCaption();
                text.insert(cursorPos + 1, "\\n");

                // Update the EditBox content and set the cursor position
                editBox->setCaptionWithReplacing(text);
                editBox->setTextCursor(cursorPos + 1); // Move the cursor after the new line
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelDynamic::onKeyButtonPressed");
    }
    else
    {
        MyGUIHelper::getInstance()->adaptFocus(sender, code, this->itemsEdit);
    }
}

void PropertiesPanelDynamic::editTextChange(MyGUI::Widget* sender)
{
    sender->setUserString("Adapted", "true");

    // If user is entering something, do not move camera, if the user entered something like asdf
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(0.0f);
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(0.0f);
}

void PropertiesPanelDynamic::onMouseDoubleClick(MyGUI::Widget* sender)
{
    if (nullptr != sender->getParent())
    {
        MyGUI::EditBox* editBox = sender->getParent()->castType<MyGUI::EditBox>(false);
        if (nullptr != editBox)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, editBox]()
            {
                editBox->setTextSelection(0, editBox->getCaption().size());
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelDynamic::onMouseDoubleClick");
        }
    }
}

void PropertiesPanelDynamic::onMouseClick(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id)
{
    // this->showDescription(sender);
    // Resets text selection of other edit boxes if focus to a current one is set.
    MyGUIHelper::getInstance()->resetTextSelection(sender, this->itemsEdit);
}

void PropertiesPanelDynamic::showDescription(MyGUI::Widget* sender)
{
    // Send the text box change to the game object and internally actualize the data
    NOWA::Variant** attribute = sender->getUserData<NOWA::Variant*>(false);
    if (attribute != nullptr)
    {
        this->propertiesPanelInfo->setInfo((*attribute)->getDescription());
    }
    else
    {
        Ogre::String description = sender->getUserString("Description");
        this->propertiesPanelInfo->setInfo(description);
    }
}

MyGUI::ComboBox* PropertiesPanelDynamic::getLinkedComboBox(MyGUI::EditBox* searchEdit)
{
    Ogre::String comboName = searchEdit->getUserString("linkedComboName");
    if (false == comboName.empty())
    {
        MyGUI::Widget* widget = mWidgetClient->findWidget(comboName);
        if (nullptr != widget)
        {
            return widget->castType<MyGUI::ComboBox>(false);
        }
    }
    return nullptr;
}

MyGUI::EditBox* PropertiesPanelDynamic::getLinkedSearchEdit(MyGUI::ComboBox* comboBox)
{
    Ogre::String searchName = comboBox->getUserString("linkedSearchName");
    if (false == searchName.empty())
    {
        MyGUI::Widget* widget = mWidgetClient->findWidget(searchName);
        if (nullptr != widget)
        {
            return widget->castType<MyGUI::EditBox>(false);
        }
    }
    return nullptr;
}

void PropertiesPanelDynamic::onAutoCompleteComboMousePressed(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id)
{
    MyGUI::ComboBox* comboBox = sender->castType<MyGUI::ComboBox>(false);
    if (nullptr == comboBox)
    {
        return;
    }

    // Ensure current selection index is correct, so the list scrolls to the
    // right position when opened.
    this->syncComboSelectionFromVariant(comboBox);

    // Open list
    comboBox->setAutoHideList(true);
    comboBox->showList();

    // IMPORTANT: scroll AFTER showList()
    comboBox->beginToItemSelected();

    // Now that scrolling used the synced index, reset MyGUI's internal
    // "selected index" back to ITEM_NONE. Same reasoning as in
    // filterAutoCompleteCombo: leaving the matching item marked as "already
    // selected" means a mouse click directly on that same item produces no
    // detectable index change, so eventComboChangePosition (which runs our
    // actual apply+hideList logic) never fires and the dropdown stays open.
    comboBox->setIndexSelected(MyGUI::ITEM_NONE);
}

void PropertiesPanelDynamic::onAutoCompleteComboSelectAccept(MyGUI::ComboBox* sender, size_t index)
{
    if (index == MyGUI::ITEM_NONE)
    {
        return;
    }

    Ogre::String selectedItem = sender->getItemNameAt(index);

    MyGUI::EditBox* searchEdit = this->getLinkedSearchEdit(sender);
    if (nullptr != searchEdit)
    {
        searchEdit->setOnlyText(selectedItem);
    }

    sender->hideList();
    sender->setAutoHideList(true);

    if (nullptr != searchEdit)
    {
        MyGUI::InputManager::getInstancePtr()->setKeyFocusWidget(searchEdit);
        searchEdit->setTextCursor(searchEdit->getTextLength());
    }
}

size_t PropertiesPanelDynamic::findIndexByText(MyGUI::ComboBox* comboBox, const Ogre::String& text)
{
    if (nullptr == comboBox)
    {
        return MyGUI::ITEM_NONE;
    }

    for (size_t i = 0; i < comboBox->getItemCount(); i++)
    {
        if (comboBox->getItemNameAt(i) == text)
        {
            return i;
        }
    }

    return MyGUI::ITEM_NONE;
}

void PropertiesPanelDynamic::syncComboSelectionFromVariant(MyGUI::ComboBox* comboBox)
{
    if (nullptr == comboBox)
    {
        return;
    }

    NOWA::Variant** attribute = comboBox->getUserData<NOWA::Variant*>(false);
    if (nullptr == attribute)
    {
        return;
    }

    const Ogre::String selectedValue = (*attribute)->getListSelectedValue();
    if (true == selectedValue.empty())
    {
        return;
    }

    size_t idx = comboBox->findItemIndexWith(selectedValue);
    if (MyGUI::ITEM_NONE != idx)
    {
        comboBox->setIndexSelected(idx);
        comboBox->setOnlyText(selectedValue);
    }
}

void PropertiesPanelDynamic::scrollComboToSelected(MyGUI::ComboBox* comboBox)
{
    if (nullptr == comboBox)
    {
        return;
    }

    size_t index = comboBox->getIndexSelected();
    if (MyGUI::ITEM_NONE == index)
    {
        return;
    }

    // MyGUI ComboBox internally uses a ListBox for the drop list.
    // In most MyGUI versions this exists:
    MyGUI::ListBox* list = comboBox->getList();
    if (nullptr != list)
    {
        list->beginToItemAt(index);
    }
}

void PropertiesPanelDynamic::filterAutoCompleteCombo(MyGUI::EditBox* searchEdit, MyGUI::ComboBox* comboBox, const Ogre::String& filter)
{
    if (nullptr == comboBox)
    {
        return;
    }

    // Get the attribute to access original list
    NOWA::Variant** attribute = searchEdit->getUserData<NOWA::Variant*>(false);
    if (nullptr == attribute)
    {
        return;
    }

    // Clear the combo
    comboBox->removeAllItems();

    const std::vector<Ogre::String>& originalList = (*attribute)->getList();

    if (true == filter.empty())
    {
        // Show all items if filter is empty
        for (const auto& item : originalList)
        {
            comboBox->addItem(item);
        }
    }
    else
    {
        // Use AutoCompleteSearch for fuzzy matching
        this->autoCompleteSearch.reset();

        for (const auto& item : originalList)
        {
            this->autoCompleteSearch.addSearchText(item);
        }

        auto matchedResults = this->autoCompleteSearch.findMatchedItemWithInText(filter);

        for (size_t i = 0; i < matchedResults.getResults().size(); i++)
        {
            Ogre::String matchedItem = matchedResults.getResults()[i].getMatchedItemText();
            comboBox->addItem(matchedItem);
        }
    }

    // If this call is NOT an internal rebuild, we are filtering due to user input.
    // In that case, select the first entry so ArrowDown/Enter works immediately.
    // if (false == this->autoCompleteInternalUpdate)
    //{
    //	if (comboBox->getItemCount() > 0)
    //	{
    //		comboBox->setIndexSelected(0);

    //		// Optional: only do this if you want the combo text to change while typing
    //		// comboBox->setOnlyText(comboBox->getItemNameAt(0));
    //	}
    //}

    if (false == this->autoCompleteInternalUpdate)
    {
        if (comboBox->getItemCount() > 0)
        {
            comboBox->setIndexSelected(MyGUI::ITEM_NONE);
        }
    }
}

void PropertiesPanelDynamic::onAutoCompleteTextChange(MyGUI::EditBox* sender)
{
    MyGUI::ComboBox* comboBox = this->getLinkedComboBox(sender);
    if (nullptr == comboBox)
    {
        return;
    }

    Ogre::String filter = sender->getOnlyText();

    this->autoCompleteInternalUpdate = false;

    this->filterAutoCompleteCombo(sender, comboBox, filter);

    comboBox->setAutoHideList(false);
    comboBox->showList();
    comboBox->beginToItemSelected();

    // Keep typing focus on the edit box
    MyGUI::InputManager::getInstancePtr()->setKeyFocusWidget(sender);

    // Keep caret at the end (otherwise it may jump)
    sender->setTextCursor(sender->getTextLength());
}

void PropertiesPanelDynamic::onAutoCompleteKeyPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, MyGUI::Char ch)
{
    MyGUI::EditBox* searchEdit = sender->castType<MyGUI::EditBox>(false);
    if (nullptr == searchEdit)
    {
        this->onKeyButtonPressed(sender, key, ch);
        return;
    }

    MyGUI::ComboBox* comboBox = this->getLinkedComboBox(searchEdit);

    if (key == MyGUI::KeyCode::ArrowDown)
    {
        if (nullptr != comboBox)
        {
            // Move selection down in combo
            size_t currentIndex = comboBox->getIndexSelected();
            size_t itemCount = comboBox->getItemCount();

            if (currentIndex == MyGUI::ITEM_NONE)
            {
                if (itemCount > 0)
                {
                    comboBox->setIndexSelected(0);
                    comboBox->setOnlyText(comboBox->getItemNameAt(0));
                }
            }
            else if (currentIndex < itemCount - 1)
            {
                comboBox->setIndexSelected(currentIndex + 1);
                comboBox->setOnlyText(comboBox->getItemNameAt(currentIndex + 1));
            }
        }
    }
    else if (key == MyGUI::KeyCode::ArrowUp)
    {
        if (nullptr != comboBox)
        {
            // Move selection up in combo
            size_t currentIndex = comboBox->getIndexSelected();

            if (currentIndex != MyGUI::ITEM_NONE && currentIndex > 0)
            {
                comboBox->setIndexSelected(currentIndex - 1);
                comboBox->setOnlyText(comboBox->getItemNameAt(currentIndex - 1));
            }
        }
    }
    else if (key == MyGUI::KeyCode::Return || key == MyGUI::KeyCode::NumpadEnter)
    {
        if (nullptr != comboBox)
        {
            size_t currentIndex = comboBox->getIndexSelected();

            // No explicit arrow-key navigation happened yet (index still
            // ITEM_NONE after the filtering reset above), but there is at
            // least one filtered match -- default to accepting the first
            // (best) match, matching the old behavior when index 0 used to
            // be pre-selected automatically after filtering.
            if (currentIndex == MyGUI::ITEM_NONE && comboBox->getItemCount() > 0)
            {
                currentIndex = 0;
            }

            if (currentIndex != MyGUI::ITEM_NONE)
            {
                this->onAutoCompleteComboSelectAccept(comboBox, currentIndex);
            }
        }
    }
    else if (key == MyGUI::KeyCode::Escape)
    {
        searchEdit->setOnlyText("");

        if (nullptr != comboBox)
        {
            this->filterAutoCompleteCombo(searchEdit, comboBox, "");

            comboBox->hideList();
            comboBox->setAutoHideList(true);

            NOWA::Variant** attribute = searchEdit->getUserData<NOWA::Variant*>(false);
            if (nullptr != attribute)
            {
                comboBox->setOnlyText((*attribute)->getListSelectedValue());
            }
        }
    }
    else
    {
        // For other keys, call regular handler
        this->onKeyButtonPressed(sender, key, ch);
    }
}

void PropertiesPanelDynamic::onAutoCompleteComboChangePosition(MyGUI::ComboBox* sender, size_t index)
{
    if (MyGUI::ITEM_NONE == index)
    {
        return;
    }

    // Apply selection
    this->notifyComboChangedPosition(sender, index);

    // Close dropdown (because typing disabled autohide)
    sender->hideList();
    sender->setAutoHideList(true);

    // Optional: clear filter text if you want
    MyGUI::EditBox* searchEdit = this->getLinkedSearchEdit(sender);
    if (nullptr != searchEdit)
    {
        this->autoCompleteInternalUpdate = true;
        searchEdit->setOnlyText("");
        this->autoCompleteInternalUpdate = false;

        MyGUI::InputManager::getInstancePtr()->setKeyFocusWidget(searchEdit);
        searchEdit->setTextCursor(searchEdit->getTextLength());
    }
}

void PropertiesPanelComponent::onAutoCompleteComboSelectAccept(MyGUI::ComboBox* sender, size_t index)
{
    if (index == MyGUI::ITEM_NONE)
    {
        return;
    }

    Ogre::String selectedItem = sender->getItemNameAt(index);

    MyGUI::EditBox* searchEdit = this->getLinkedSearchEdit(sender);
    if (nullptr != searchEdit)
    {
        searchEdit->setOnlyText(selectedItem);
    }

    sender->hideList();
    sender->setAutoHideList(true);
    sender->setOnlyText(selectedItem);

    if (nullptr != searchEdit)
    {
        MyGUI::InputManager::getInstancePtr()->setKeyFocusWidget(searchEdit);
        searchEdit->setTextCursor(searchEdit->getTextLength());
    }

    NOWA::Variant** attribute = sender->getUserData<NOWA::Variant*>();
    if (nullptr == attribute)
    {
        return;
    }

    if (false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
    {
        this->editorManager->snapshotOldGameObjectComponentAttribute(this->gameObjects, this->gameObjectComponents, (*attribute)->getName());
    }

    NOWA::Variant* variantCopy = (*attribute)->clone();

    for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
    {
        auto currentAttribute = this->gameObjectComponents[i]->getAttribute((*attribute)->getName());
        variantCopy->setListSelectedOldValue(currentAttribute->getListSelectedValue());
        variantCopy->setListSelectedValue(selectedItem);
        this->gameObjectComponents[i]->actualizeValue(variantCopy);
    }

    delete variantCopy;

    if (false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
    {
        this->editorManager->snapshotNewGameObjectComponentAttribute(*attribute);

        if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNeedRefresh()))
        {
            boost::shared_ptr<NOWA::EventDataRefreshGui> r(new NOWA::EventDataRefreshGui());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(r);
        }
    }
}

void PropertiesPanelDynamic::onExecButtonHit(MyGUI::Widget* sender)
{
    MyGUI::Button* button = sender->castType<MyGUI::Button>(false);
    if (nullptr == button)
    {
        return;
    }

    NOWA::Variant** attribute = button->getUserData<NOWA::Variant*>(false);
    if (nullptr == attribute)
    {
        return;
    }

    Ogre::String execId = (*attribute)->getUserDataValue(NOWA::GameObject::AttrActionExecId());
    if (true == execId.empty())
    {
        return;
    }

    this->notifyExecAction((*attribute), execId);
}

void PropertiesPanelDynamic::notifyExecAction(NOWA::Variant* attribute, const Ogre::String& execId)
{
    // Base do nothing
}

MyGUI::Widget* PropertiesPanelDynamic::addSeparator(void)
{
    const int height = 4;
    const int widthStep = 3;

    const int left = widthStep;
    const int width = static_cast<int>(mWidgetClient->getWidth());

    // Set the key of the property
    MyGUI::Widget* separator = mWidgetClient->createWidget<MyGUI::Widget>("Separator3", MyGUI::IntCoord(left, this->heightCurrent, width, height), MyGUI::Align::HStretch | MyGUI::Align::Top);

    return separator;
}

void PropertiesPanelDynamic::notifyColourCancel(MyGUI::ColourPanel* sender)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender]()
    {
        MyGUI::InputManager::getInstancePtr()->removeWidgetModal(ColourPanelManager::getInstance()->getColourPanel()->getWidget());
        ColourPanelManager::getInstance()->getColourPanel()->setVisible(false);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PropertiesPanelDynamic::notifyColourCancel");
}

bool PropertiesPanelDynamic::showFileOpenDialog(const Ogre::String& action, const Ogre::String& fileMask, Ogre::String& resourceGroupName)
{
    // Threadsafe from the outside

    if (true == resourceGroupName.empty())
    {
        // See: [Models] in NOWA_Design.cfg
        resourceGroupName = "Models";
    }

    Ogre::String targetFolder;

    try
    {
        Ogre::ResourceGroupManager::LocationList resLocationsList = Ogre::ResourceGroupManager::getSingleton().getResourceLocationList(resourceGroupName);
        Ogre::ResourceGroupManager::LocationList::const_iterator it = resLocationsList.cbegin();
        Ogre::ResourceGroupManager::LocationList::const_iterator itEnd = resLocationsList.cend();

        for (; it != itEnd; ++it)
        {
            targetFolder = (*it)->archive->getName();
            if (Ogre::String::npos != targetFolder.find(resourceGroupName))
            {
                break;
            }
        }
    }
    catch (const Ogre::FileNotFoundException&)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ImageData] ERROR: Could not open file dialog because the resource name: '" + resourceGroupName + "' does not exist!");
        return false;
    }
    catch (...)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ImageData] ERROR: Could not open file dialog because the resource name: '" + resourceGroupName + "' does not exist!");
        return false;
    }

    // Set the target folder specified in scene resource group
    this->openSaveFileDialog->setCurrentFolder(targetFolder);
    // this->openSaveFileDialog->setRecentFolders(RecentFilesManager::getInstance().getRecentFolders());

    this->openSaveFileDialog->setDialogInfo(MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{OpenFile}"), MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{Open}"), MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{UpFolder}"),
        false);

    this->openSaveFileDialog->setMode(action);
    this->openSaveFileDialog->setFileMask(fileMask);
    this->openSaveFileDialog->setFileName("");
    this->openSaveFileDialog->doModal();
    MyGUI::InputManager::getInstancePtr()->setMouseFocusWidget(this->openSaveFileDialog->getMainWidget());
    MyGUI::InputManager::getInstancePtr()->setKeyFocusWidget(this->openSaveFileDialog->getMainWidget());

    // If user is in dialog prevent camera movement (asdf)
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(0.0f);
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(0.0f);

    return true;
}

//////////////////////////////////////////////////////////////////////////////////

PropertiesPanelGameObject::PropertiesPanelGameObject(const std::vector<NOWA::GameObject*>& gameObjects, const Ogre::String& name) : PropertiesPanelDynamic(gameObjects, name), listComponentsButton(nullptr)
{
}

PropertiesPanelGameObject::~PropertiesPanelGameObject()
{
}

void PropertiesPanelGameObject::initialise()
{
    PropertiesPanelDynamic::initialise();

    mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());

    // Add component button to list available components
    this->listComponentsButton = mPanelCell->getMainWidget()->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(10, 5, 22, 22), MyGUI::Align::Left | MyGUI::Align::Top, "listComponentsButton");
    this->listComponentsButton->setCaption("C");
    this->listComponentsButton->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
    this->listComponentsButton->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelGameObject::notifyMouseAddComponentClick);
    this->listComponentsButton->eventMouseSetFocus += MyGUI::newDelegate(static_cast<PropertiesPanelDynamic*>(this), &PropertiesPanelDynamic::setFocus);
    this->listComponentsButton->setUserString("Description", "Show components");
    this->itemsEdit.push_back(this->listComponentsButton);

    // this->maxNumComponentsForPage = 30;
    //// + 1 because of the fraction, e.g. 77, = 2 + 1 pages (+ 1) for the remaining 11 components
    // unsigned short maxPages = NOWA::GameObjectFactory::getInstance()->getComponentFactory()->getRegisteredNames().size() / maxNumComponentsForPage + 1;
    // this->componentsPopupMenus.resize(maxPages);

    //// The other ones are created on the fly, because they need to be referenced by an already created menu item
    // this->componentsPopupMenus[0] = mPanelCell->getMainWidget()->createWidget<MyGUI::PopupMenu>(MyGUI::WidgetStyle::Popup, "PopupMenu",
    //	/*this->listComponentsButton->getAbsoluteCoord() +*/ MyGUI::IntCoord(15, 38, 0, 0), MyGUI::Align::Default, "Popup", "componentsPopupMenu" + Ogre::StringConverter::toString(0));
    // this->componentsPopupMenus[0]->setRealPosition(0.52f, 0.1f);
    // this->componentsPopupMenus[0]->hideMenu();
}

void PropertiesPanelGameObject::notifyMouseAddComponentClick(MyGUI::Widget* sender)
{
    if (this->listComponentsButton == sender)
    {
        // Sent when a component panel with all components should be shown
        boost::shared_ptr<EventDataShowComponentsPanel> eventDataShowComponentsPanel(new EventDataShowComponentsPanel());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataShowComponentsPanel);
    }
}

void PropertiesPanelGameObject::addComponent(MyGUI::MenuItem* menuItem)
{
    Ogre::String componentName = menuItem->getCaption();

    // This should be handled via editormanager due to undo/redo functionality
    // GameObjectPtr is required, so get it from game object. Note: Only game object was available because of selection result, which never may be shared_ptr! because of reference count mess when
    // Ogre would hold those shared ptrs in user any

    std::vector<unsigned long> gameObjectIds(this->gameObjects.size());
    size_t i = 0;
    // Do not delete directly via selection manager, because when internally deleted, an event is sent out to selection manager to remove from map
    for (size_t i = 0; i < this->gameObjects.size(); i++)
    {
        gameObjectIds[i] = this->gameObjects[i]->getId();
    }
    if (0 == gameObjectIds.size())
    {
        return;
    }

    this->editorManager->addComponent(gameObjectIds, componentName, true);

    // Sent when a property has changed, so that the properties panel can be refreshed with new values
    boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
}

void PropertiesPanelGameObject::setNewAttributeValue(MyGUI::EditBox* sender, NOWA::Variant* attribute)
{
    // Ogre::LogManager::getSingletonPtr()->logMessage("notifyEditSelectAccept: " + sender->getOnlyText());

    switch (attribute->getType())
    {
    case NOWA::Variant::VAR_INT:
    {
        attribute->setValue(Ogre::StringConverter::parseInt(sender->getOnlyText()));

        sender->setOnlyText(attribute->getString());
        break;
    }
    case NOWA::Variant::VAR_UINT:
    {
        attribute->setValue(Ogre::StringConverter::parseUnsignedInt(sender->getOnlyText()));
        sender->setOnlyText(attribute->getString());
        break;
    }
    case NOWA::Variant::VAR_ULONG:
    {
        attribute->setValue(Ogre::StringConverter::parseUnsignedLong(sender->getOnlyText()));
        sender->setOnlyText(attribute->getString());
        break;
    }
    case NOWA::Variant::VAR_REAL:
    {
        attribute->setValue(Ogre::StringConverter::parseReal(sender->getOnlyText()));
        sender->setOnlyText(attribute->getString());
        break;
    }
    case NOWA::Variant::VAR_VEC2:
    {
        attribute->setValue(Ogre::StringConverter::parseVector2(sender->getOnlyText()));
        sender->setOnlyText(attribute->getString());
        break;
    }
    case NOWA::Variant::VAR_VEC3:
    {
        attribute->setValue(Ogre::StringConverter::parseVector3(sender->getOnlyText()));
        sender->setOnlyText(attribute->getString());
        break;
    }
    case NOWA::Variant::VAR_VEC4:
    {
        attribute->setValue(Ogre::StringConverter::parseVector4(sender->getOnlyText()));
        sender->setOnlyText(attribute->getString());
        break;
    }
    case NOWA::Variant::VAR_STRING:
    {
        attribute->setValue(sender->getOnlyText());
        sender->setOnlyText(attribute->getString());
        break;
    }
    }

    MyGUIHelper::getInstance()->showAcceptedImage(Ogre::Vector2(sender->getAbsolutePosition().left, sender->getAbsolutePosition().top), Ogre::Vector2(10.0f, 10.0f), 1.0f);
}

// -----------------------------------------------------------------------------
// 1.  PropertiesPanelGameObject::notifyEditSelectAccept
//
// CHANGES vs original:
//   • setNewAttributeValue() receives variantCopy instead of *attribute
//   • All actualizeValue() calls use variantCopy
//   • snapshotNew(*attribute) — UNCHANGED from original (after setter ran,
//     *attribute has the new value)
//   • BUG FIX: duplicate actualizeValue(*attribute) call removed from the
//     AttrOrientation multi-GO branch
//   • AttrCategory / AttrRenderCategory: kept original logic (they must modify
//     the actual GO Variant list in-place; variantCopy not needed there)
// -----------------------------------------------------------------------------
void PropertiesPanelGameObject::notifyEditSelectAccept(MyGUI::EditBox* sender)
{
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);

    NOWA::Variant** attribute = sender->getUserData<NOWA::Variant*>();

    Ogre::String editCaption = sender->getOnlyText();
    Ogre::String attributeString = (*attribute)->getString();

    // Several game objects: Position, orientation and scale are relative. The edit box shows "0 0 0" and e.g. "1 0 0" moves all selected game objects by 1 in x
    if (this->gameObjects.size() > 1 && (NOWA::GameObject::AttrPosition() == (*attribute)->getName() || NOWA::GameObject::AttrOrientation() == (*attribute)->getName() || NOWA::GameObject::AttrScale() == (*attribute)->getName()))
    {
        const Ogre::Vector3 delta = Ogre::StringConverter::parseVector3(editCaption, Ogre::Vector3::ZERO);

        // Back to "0 0 0", so that losing the focus or pressing enter again does not apply the delta a second time
        sender->setOnlyText("0 0 0");

        if (Ogre::Vector3::ZERO == delta)
        {
            return;
        }

        applyRelativeTransform(this->gameObjects, this->editorManager, (*attribute)->getName(), delta);

        MyGUIHelper::getInstance()->showAcceptedImage(Ogre::Vector2(sender->getAbsolutePosition().left, sender->getAbsolutePosition().top), Ogre::Vector2(10.0f, 10.0f), 1.0f);
        return;
    }

    if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionForceSet()))
    {
        // jump over equality check
    }
    else
    {
        if (attributeString == editCaption)
        {
            return;
        }
    }

    if ((*attribute)->getList().size() > 0)
    {
        if ((*attribute)->getListSelectedValue() == editCaption)
        {
            return;
        }
    }

    // snapshotOld — reads GO's own Variant, still has old value
    this->editorManager->snapshotOldGameObjectAttribute(this->gameObjects, (*attribute)->getName());

    // ---- AttrCategory / AttrRenderCategory: must modify the actual GO Variant list ----
    // These are handled with the original logic (no variantCopy needed).
    if (NOWA::GameObject::AttrCategory() == (*attribute)->getName())
    {
        for (size_t i = 0; i < this->gameObjects.size(); i++)
        {
            if (false == sender->getOnlyText().empty())
            {
                auto currentAttribute = this->gameObjects[i]->getAttribute((*attribute)->getName());
                currentAttribute->setListSelectedOldValue(currentAttribute->getListSelectedValue());
                auto list = currentAttribute->getList();
                list.emplace_back(sender->getOnlyText());
                currentAttribute->setValue(list);
                currentAttribute->setListSelectedValue(sender->getOnlyText());
                this->gameObjects[i]->actualizeValue(*attribute);
            }
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender]()
        {
            sender->setCaption("");
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelDynamic::onMouseDoubleClick");

        boost::shared_ptr<NOWA::EventDataGenerateCategories> eventDataGenerateCategories(new NOWA::EventDataGenerateCategories());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGenerateCategories);

        boost::shared_ptr<EventDataRefreshResourcesPanel> eventDataRefreshResourcesPanel(new EventDataRefreshResourcesPanel());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshResourcesPanel);

        this->editorManager->setGizmoToGameObjectsCenter();
        this->editorManager->snapshotNewGameObjectAttribute(*attribute);

        if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNeedRefresh()))
        {
            boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
        }
        return;
    }
    else if (NOWA::GameObject::AttrRenderCategory() == (*attribute)->getName())
    {
        for (size_t i = 0; i < this->gameObjects.size(); i++)
        {
            if (false == sender->getOnlyText().empty())
            {
                auto currentAttribute = this->gameObjects[i]->getAttribute((*attribute)->getName());
                currentAttribute->setListSelectedOldValue(currentAttribute->getListSelectedValue());
                auto list = currentAttribute->getList();
                list.emplace_back(sender->getOnlyText());
                currentAttribute->setValue(list);
                currentAttribute->setListSelectedValue(sender->getOnlyText());
                this->gameObjects[i]->actualizeValue(*attribute);
            }
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender]()
        {
            sender->setCaption("");
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelDynamic::notifyEditSelectAccept2");

        boost::shared_ptr<EventDataRefreshResourcesPanel> eventDataRefreshResourcesPanel(new EventDataRefreshResourcesPanel());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshResourcesPanel);

        this->editorManager->setGizmoToGameObjectsCenter();
        this->editorManager->snapshotNewGameObjectAttribute(*attribute);

        if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNeedRefresh()))
        {
            boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
        }
        return;
    }

    // ---- All other attributes: clone approach ----
    // variantCopy carries the new value; *attribute (GO's own Variant) keeps the old value
    // so that setters can read the correct old value from this->myVar.
    NOWA::Variant* variantCopy = (*attribute)->clone();
    this->setNewAttributeValue(sender, variantCopy);

    if (NOWA::GameObject::AttrPosition() == (*attribute)->getName())
    {
        if (1 == this->gameObjects.size())
        {
            if (nullptr == this->gameObject)
            {
                return;
            }
            auto physicsComponent = NOWA::makeStrongPtr(this->gameObject->getComponent<NOWA::PhysicsComponent>());
            if (nullptr != physicsComponent)
            {
                physicsComponent->setKinematicPositionOrientation(variantCopy->getVector3(), physicsComponent->getOrientation());
                syncNodeToBody(this->gameObject, physicsComponent.get());
            }
            else
            {
                releaseStaleNodeSlot(this->gameObject);
                this->gameObject->actualizeValue(variantCopy);
            }
        }
        else
        {
            for (size_t i = 0; i < this->gameObjects.size(); i++)
            {
                auto physicsComponent = NOWA::makeStrongPtr(this->gameObjects[i]->getComponent<NOWA::PhysicsComponent>());
                if (nullptr != physicsComponent)
                {
                    physicsComponent->setKinematicPositionOrientation(physicsComponent->getPosition() + variantCopy->getVector3(), physicsComponent->getOrientation());
                    syncNodeToBody(this->gameObjects[i], physicsComponent.get());
                }
                else
                {
                    releaseStaleNodeSlot(this->gameObjects[i]);
                    this->gameObjects[i]->actualizeValue(variantCopy);
                }
            }
        }
    }
    else if (NOWA::GameObject::AttrScale() == (*attribute)->getName())
    {
        if (1 == this->gameObjects.size())
        {
            auto physicsComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::PhysicsComponent>());
            if (nullptr != physicsComponent)
            {
                physicsComponent->setScale(variantCopy->getVector3());
            }
            else
            {
                releaseStaleNodeSlot(this->gameObject);
                this->gameObject->actualizeValue(variantCopy);
            }
        }
        else
        {
            for (size_t i = 0; i < this->gameObjects.size(); i++)
            {
                auto physicsComponent = NOWA::makeStrongPtr(this->gameObjects[i]->getComponent<NOWA::PhysicsComponent>());
                if (nullptr != physicsComponent)
                {
                    physicsComponent->setScale(variantCopy->getVector3());
                }
                else
                {
                    releaseStaleNodeSlot(this->gameObjects[i]);
                    this->gameObjects[i]->actualizeValue(variantCopy);
                }
            }
        }
    }
    else if (NOWA::GameObject::AttrOrientation() == (*attribute)->getName())
    {
        if (1 == this->gameObjects.size())
        {
            auto physicsComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::PhysicsComponent>());
            if (nullptr != physicsComponent)
            {
                physicsComponent->setKinematicPositionOrientation(physicsComponent->getPosition(), NOWA::MathHelper::getInstance()->degreesToQuat(variantCopy->getVector3()));
                syncNodeToBody(this->gameObject, physicsComponent.get());
            }
            else
            {
                releaseStaleNodeSlot(this->gameObject);
                this->gameObject->actualizeValue(variantCopy);
            }
        }
        else
        {
            for (size_t i = 0; i < this->gameObjects.size(); i++)
            {
                auto physicsComponent = NOWA::makeStrongPtr(this->gameObjects[i]->getComponent<NOWA::PhysicsComponent>());
                if (nullptr != physicsComponent)
                {
                    physicsComponent->setKinematicPositionOrientation(physicsComponent->getPosition(), NOWA::MathHelper::getInstance()->degreesToQuat(variantCopy->getVector3()));
                    syncNodeToBody(this->gameObjects[i], physicsComponent.get());
                }
                else
                {
                    releaseStaleNodeSlot(this->gameObjects[i]);
                    this->gameObjects[i]->actualizeValue(variantCopy);
                }
            }
        }
    }
    else if (NOWA::GameObject::AttrName() == (*attribute)->getName())
    {
        Ogre::String gameObjectName = variantCopy->getString();
        NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getValidatedGameObjectName(gameObjectName);

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender, gameObjectName]()
        {
            sender->setOnlyText(gameObjectName);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelDynamic::notifyEditSelectAccept3");

        variantCopy->setValue(gameObjectName);
        this->gameObject->actualizeValue(variantCopy);

        boost::shared_ptr<EventDataRefreshResourcesPanel> eventDataRefreshResourcesPanel(new EventDataRefreshResourcesPanel());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshResourcesPanel);
    }
    else
    {
        for (size_t i = 0; i < this->gameObjects.size(); i++)
        {
            this->gameObjects[i]->actualizeValue(variantCopy);
        }
    }

    delete variantCopy; // done before snapshotNew, same pattern as notifyEditSelectAccept for components

    this->editorManager->setGizmoToGameObjectsCenter();
    // snapshotNew uses *attribute — after setter ran, *attribute has the new value ✓
    this->editorManager->snapshotNewGameObjectAttribute(*attribute);

    if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNeedRefresh()))
    {
        boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
    }
}

// -----------------------------------------------------------------------------
// 2.  PropertiesPanelGameObject::buttonHit
//
// CHANGE: removed currentAttribute->setValue(). variantCopy carries new bool.
//         actualizeValue(variantCopy). snapshotNew(*attribute) — UNCHANGED.
// -----------------------------------------------------------------------------
void PropertiesPanelGameObject::buttonHit(MyGUI::Widget* sender)
{
    MyGUI::Button* button = sender->castType<MyGUI::Button>();
    if (nullptr != button)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, button]()
        {
            NOWA::Variant** attribute = button->getUserData<NOWA::Variant*>(false);

            // ColorDialog
            if (nullptr != attribute && true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionColorDialog()))
            {
                PropertiesPanel::setShowPropertiesFlag(false);
                NOWA::Variant* variantCopy = (*attribute)->clone();
                ColourPanelManager::getInstance()->getColourPanel()->getWidget()->setUserData(MyGUI::Any(variantCopy));
                if (NOWA::Variant::VAR_VEC3 == variantCopy->getType())
                {
                    ColourPanelManager::getInstance()->getColourPanel()->setColour(MyGUI::Colour(variantCopy->getVector3().x, variantCopy->getVector3().y, variantCopy->getVector3().z, 1.0f));
                }
                else if (NOWA::Variant::VAR_VEC4 == variantCopy->getType())
                {
                    ColourPanelManager::getInstance()->getColourPanel()->setColour(MyGUI::Colour(variantCopy->getVector4().x, variantCopy->getVector4().y, variantCopy->getVector4().z, variantCopy->getVector4().w));
                }
                ColourPanelManager::getInstance()->getColourPanel()->setVisible(true);
                MyGUI::InputManager::getInstancePtr()->addWidgetModal(ColourPanelManager::getInstance()->getColourPanel()->getWidget());
                ColourPanelManager::getInstance()->getColourPanel()->eventColourAccept = MyGUI::newDelegate(this, &PropertiesPanelGameObject::notifyColourAccept);
                ColourPanelManager::getInstance()->getColourPanel()->eventColourCancel = MyGUI::newDelegate((PropertiesPanelDynamic*)this, &PropertiesPanelGameObject::notifyColourCancel);
            }
            // FileOpenDialog
            else if (nullptr != attribute && true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionFileOpenDialog()))
            {
                PropertiesPanel::setShowPropertiesFlag(false);
                NOWA::Variant* variantCopy = (*attribute)->clone();
                Ogre::String resourceGroupName = variantCopy->getUserDataValue(NOWA::GameObject::AttrActionFileOpenDialog());
                this->openSaveFileDialog->getMainWidget()->setUserData(MyGUI::Any(variantCopy));
                MyGUI::InputManager::getInstancePtr()->setMouseFocusWidget(this->openSaveFileDialog->getMainWidget());
                MyGUI::InputManager::getInstancePtr()->setKeyFocusWidget(this->openSaveFileDialog->getMainWidget());

                Ogre::String fileType = "*";
                if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionFileType()))
                {
                    fileType = (*attribute)->getUserDataValue(NOWA::GameObject::AttrActionFileType());
                }

                this->showFileOpenDialog("FileOpen", "*." + fileType, resourceGroupName);
                return;
            }
            else
            {
                button->setStateCheck(!button->getStateCheck());
            }

            if (nullptr == attribute)
            {
                return;
            }

            // snapshotOld — *attribute still holds old value
            this->editorManager->snapshotOldGameObjectAttribute(this->gameObjects, (*attribute)->getName());

            // Clone carries new bool; *attribute (GO's own Variant) keeps old value
            NOWA::Variant* variantCopy = (*attribute)->clone();
            variantCopy->setValue(button->getStateCheck());

            for (size_t i = 0; i < this->gameObjects.size(); i++)
            {
                // Setter: this->myVar (= *attribute for GO[0]) = old, param = new → proceeds ✓
                // Setter writes new value into this->myVar (= *attribute)
                this->gameObjects[i]->actualizeValue(variantCopy);
            }

            delete variantCopy;

            // snapshotNew(*attribute) — IDENTICAL to original; setter just wrote new value there ✓
            this->editorManager->snapshotNewGameObjectAttribute(*attribute);

            if (nullptr != attribute && true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNeedRefresh()))
            {
                boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelGameObject::buttonHit");
    }
}

// -----------------------------------------------------------------------------
// 3.  PropertiesPanelGameObject::notifyComboChangedPosition
//
// CHANGE: removed currentAttribute->setListSelectedValue(). variantCopy carries
//         new selected value. actualizeValue(variantCopy). snapshotNew(*attribute).
// -----------------------------------------------------------------------------
void PropertiesPanelGameObject::notifyComboChangedPosition(MyGUI::ComboBox* sender, size_t index)
{
    NOWA::Variant** attribute = sender->getUserData<NOWA::Variant*>();

    this->editorManager->snapshotOldGameObjectAttribute(this->gameObjects, (*attribute)->getName());

    // Clone carries new selected value; *attribute (GO's own Variant) keeps old selected value
    NOWA::Variant* variantCopy = (*attribute)->clone();

    for (size_t i = 0; i < this->gameObjects.size(); i++)
    {
        auto currentAttribute = this->gameObjects[i]->getAttribute((*attribute)->getName());
        // Preserve old selected value for changeCategory() and undo/redo
        variantCopy->setListSelectedOldValue(currentAttribute->getListSelectedValue());
        variantCopy->setListSelectedValue(sender->getItem(index));
        // Setter: this->myList (= *attribute for GO[0]) = old selected, param = new → proceeds ✓
        // Setter writes new selected into this->myList (= *attribute)
        this->gameObjects[i]->actualizeValue(variantCopy);
    }

    delete variantCopy;

    // snapshotNew(*attribute) — setter just wrote new selected value into *attribute ✓
    this->editorManager->snapshotNewGameObjectAttribute(*attribute);

    boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
}

void PropertiesPanelGameObject::notifyColourAccept(MyGUI::ColourPanel* sender)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender]()
    {
        Ogre::Vector3 colour(sender->getColour().red, sender->getColour().green, sender->getColour().blue);

        NOWA::Variant** copiedAttribute = sender->getWidget()->getUserData<NOWA::Variant*>();
        (*copiedAttribute)->setValue(colour);
        MyGUI::InputManager::getInstancePtr()->removeWidgetModal(ColourPanelManager::getInstance()->getColourPanel()->getWidget());
        ColourPanelManager::getInstance()->getColourPanel()->setVisible(false);

        // Snapshot the old attribute name
        this->editorManager->snapshotOldGameObjectAttribute(this->gameObjects, (*copiedAttribute)->getName());

        for (size_t i = 0; i < this->gameObjects.size(); i++)
        {
            auto currentAttribute = this->gameObjects[i]->getAttribute((*copiedAttribute)->getName());
            this->gameObjects[i]->actualizeValue(*copiedAttribute);
        }

        // Snapshot the new attribute
        this->editorManager->snapshotNewGameObjectAttribute(*copiedAttribute);

        // Sent when a property has changed, so that the properties panel can be refreshed with new values
        boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelGameObject::notifyColourAccept");
}

void PropertiesPanelGameObject::notifyEndDialog(tools::Dialog* sender, bool result)
{
    int brems = 0;
    brems = 1;
}

void PropertiesPanelGameObject::notifyScrollChangePosition(MyGUI::ScrollBar* sender, size_t position)
{
    MyGUI::ScrollBar* scrollBar = sender->castType<MyGUI::ScrollBar>(false);
    if (nullptr != scrollBar)
    {

        // TODO: implement when necessary
    }
}

void PropertiesPanelGameObject::notifySliderMouseRelease(MyGUI::Widget* sender, int x, int y, MyGUI::MouseButton button)
{
    // TODO: implement when necessary
}

void PropertiesPanelGameObject::notifySetItemBoxData(MyGUI::ItemBox* sender, const Ogre::String& resourceName)
{
    NOWA::Variant** attribute = sender->getUserData<NOWA::Variant*>();

    this->editorManager->snapshotOldGameObjectAttribute(this->gameObjects, (*attribute)->getName());

    NOWA::Variant* variantCopy = (*attribute)->clone();

    for (size_t i = 0; i < this->gameObjects.size(); i++)
    {
        auto currentAttribute = this->gameObjects[i]->getAttribute((*attribute)->getName());
        variantCopy->setListSelectedOldValue(currentAttribute->getListSelectedValue());
        variantCopy->setListSelectedValue(resourceName);
        this->gameObjects[i]->actualizeValue(variantCopy);
    }

    delete variantCopy;

    this->editorManager->snapshotNewGameObjectAttribute(*attribute);

    boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
}

///////////////////////////////////////////////////////////////////////////////

PropertiesPanelComponent::PropertiesPanelComponent(const std::vector<NOWA::GameObject*>& gameObjects, const std::vector<NOWA::GameObjectComponent*>& gameObjectComponents, const Ogre::String& name) :
    PropertiesPanelDynamic(gameObjects, name),
    gameObjectComponents(gameObjectComponents),
    appendComponentButton(nullptr),
    deleteComponentButton(nullptr),
    debugDataComponentButton(nullptr),
    moveUpComponentButton(nullptr),
    moveDownComponentButton(nullptr)
{
}

PropertiesPanelComponent::~PropertiesPanelComponent()
{
}

void PropertiesPanelComponent::initialise()
{
    PropertiesPanelDynamic::initialise();
    mPanelCell->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());

    this->appendComponentButton = mPanelCell->getMainWidget()->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(4, 5, 22, 22), MyGUI::Align::Left | MyGUI::Align::Top, "addComponentsButton");
    this->appendComponentButton->setCaption("C");
    this->appendComponentButton->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
    this->appendComponentButton->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelComponent::buttonHit);
    this->appendComponentButton->eventMouseSetFocus += MyGUI::newDelegate(static_cast<PropertiesPanelDynamic*>(this), &PropertiesPanelDynamic::setFocus);
    this->appendComponentButton->setUserString("Description", "Append component");
    this->itemsEdit.push_back(this->appendComponentButton);

    this->deleteComponentButton = mPanelCell->getMainWidget()->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(29, 5, 22, 22), MyGUI::Align::Left | MyGUI::Align::Top, "deleteComponentsButton");
    this->deleteComponentButton->setCaption("X");
    this->deleteComponentButton->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
    this->deleteComponentButton->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelComponent::buttonHit);
    this->deleteComponentButton->eventMouseSetFocus += MyGUI::newDelegate(static_cast<PropertiesPanelDynamic*>(this), &PropertiesPanelDynamic::setFocus);
    this->deleteComponentButton->setUserString("Description", "Delete component");
    this->itemsEdit.push_back(this->deleteComponentButton);

    this->debugDataComponentButton = mPanelCell->getMainWidget()->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(54, 5, 22, 22), MyGUI::Align::Left | MyGUI::Align::Top, "debugComponentsButton");
    this->debugDataComponentButton->setCaption("D");
    this->debugDataComponentButton->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
    this->debugDataComponentButton->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelComponent::buttonHit);
    this->debugDataComponentButton->eventMouseSetFocus += MyGUI::newDelegate(static_cast<PropertiesPanelDynamic*>(this), &PropertiesPanelDynamic::setFocus);
    this->debugDataComponentButton->setUserString("Description", "Show debug data");
    if (false == this->gameObjectComponents.empty())
    {
        this->debugDataComponentButton->setStateCheck(this->gameObjectComponents[0]->getShowDebugData());
    }
    this->itemsEdit.push_back(this->debugDataComponentButton);

    this->moveUpComponentButton = mPanelCell->getMainWidget()->createWidget<MyGUI::Button>("ButtonUpSkin", MyGUI::IntCoord(79, 7, 16, 16), MyGUI::Align::Left | MyGUI::Align::Top, "upComponentsButton");
    this->moveUpComponentButton->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
    this->moveUpComponentButton->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelComponent::buttonHit);
    this->moveUpComponentButton->eventMouseSetFocus += MyGUI::newDelegate(static_cast<PropertiesPanelDynamic*>(this), &PropertiesPanelDynamic::setFocus);
    this->moveUpComponentButton->setUserString("Description", "Move component up");
    this->itemsEdit.push_back(this->moveUpComponentButton);

    this->moveDownComponentButton = mPanelCell->getMainWidget()->createWidget<MyGUI::Button>("ButtonDownSkin", MyGUI::IntCoord(100, 7, 16, 16), MyGUI::Align::Left | MyGUI::Align::Top, "downComponentsButton");
    this->moveDownComponentButton->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
    this->moveDownComponentButton->eventMouseButtonClick += MyGUI::newDelegate(this, &PropertiesPanelComponent::buttonHit);
    this->moveDownComponentButton->eventMouseSetFocus += MyGUI::newDelegate(static_cast<PropertiesPanelDynamic*>(this), &PropertiesPanelDynamic::setFocus);
    this->moveDownComponentButton->setUserString("Description", "Move component down");
    this->itemsEdit.push_back(this->moveDownComponentButton);
}

void PropertiesPanelComponent::setNewAttributeValue(MyGUI::EditBox* sender, NOWA::Variant* attribute)
{
    // Ogre::LogManager::getSingletonPtr()->logMessage("notifyEditSelectAccept: " + sender->getOnlyText());

    switch (attribute->getType())
    {
    case NOWA::Variant::VAR_INT:
    {
        attribute->setValue(Ogre::StringConverter::parseInt(sender->getOnlyText()));
        sender->setOnlyText(attribute->getString());
        break;
    }
    case NOWA::Variant::VAR_UINT:
    {
        attribute->setValue(Ogre::StringConverter::parseUnsignedInt(sender->getOnlyText()));
        sender->setOnlyText(attribute->getString());
        break;
    }
    case NOWA::Variant::VAR_ULONG:
    {
        attribute->setValue(Ogre::StringConverter::parseUnsignedLong(sender->getOnlyText()));
        sender->setOnlyText(attribute->getString());
        break;
    }
    case NOWA::Variant::VAR_REAL:
    {
        attribute->setValue(Ogre::StringConverter::parseReal(sender->getOnlyText()));
        // Only set formatted number, if not an e number, because else it will not be accepted and set to 0
        size_t found = attribute->getString().find("e");
        if (Ogre::String::npos == found)
        {
            sender->setOnlyText(attribute->getString());
        }
        break;
    }
    case NOWA::Variant::VAR_VEC2:
    {
        attribute->setValue(Ogre::StringConverter::parseVector2(sender->getOnlyText()));
        // Only set formatted number, if not an e number, because else it will not be accepted and set to 0
        size_t found = attribute->getString().find("e");
        if (Ogre::String::npos == found)
        {
            sender->setOnlyText(attribute->getString());
        }
        break;
    }
    case NOWA::Variant::VAR_VEC3:
    {
        attribute->setValue(Ogre::StringConverter::parseVector3(sender->getOnlyText()));
        // Only set formatted number, if not an e number, because else it will not be accepted and set to 0
        size_t found = attribute->getString().find("e");
        if (Ogre::String::npos == found)
        {
            sender->setOnlyText(attribute->getString());
        }
        break;
    }
    case NOWA::Variant::VAR_VEC4:
    {
        attribute->setValue(Ogre::StringConverter::parseVector4(sender->getOnlyText()));
        // Only set formatted number, if not an e number, because else it will not be accepted and set to 0
        size_t found = attribute->getString().find("e");
        if (Ogre::String::npos == found)
        {
            sender->setOnlyText(attribute->getString());
        }
        break;
    }
    default:
    {
        // Remove all hashes (but not if its a color), because its an internal code character for MyGUI
        Ogre::String text = sender->getOnlyText();
        // text.erase(std::remove(text.begin(), text.end(), '#'), text.end());
        text = removeHashesExceptForColor(text);
        attribute->setValue(text);
        sender->setOnlyText(attribute->getString());
        break;
    }
    }

    MyGUIHelper::getInstance()->showAcceptedImage(Ogre::Vector2(sender->getAbsolutePosition().left, sender->getAbsolutePosition().top), Ogre::Vector2(10.0f, 10.0f), 1.0f);
}

// -----------------------------------------------------------------------------
// 11.  PropertiesPanelComponent::notifyEditSelectAccept
//
//  This function already used variantCopy for actualizeValue() and *attribute
//  for snapshotNew() — both correct.  Two bugs fixed here:
//
//  BUG A (memory leak): variantCopy was created before the early-return checks.
//         Both early returns leaked the clone. Fixed by moving clone creation
//         to AFTER all early-return checks.
//
//  BUG B (harmless but inconsistent): snapshotNew(*attribute) was called after
//         delete variantCopy. This was actually correct (setter had written the
//         new value into *attribute), but confusing. Kept exactly as-is since
//         it matches the proven pattern: delete clone first, then snapshot
//         *attribute which now holds the new value.
// -----------------------------------------------------------------------------
void PropertiesPanelComponent::notifyEditSelectAccept(MyGUI::EditBox* sender)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender]()
    {
        NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
        NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);

        NOWA::Variant** attribute = sender->getUserData<NOWA::Variant*>();

        Ogre::String editCaption = sender->getOnlyText();

        // ---- Slider sync (read-only on *attribute — no writes, no clone needed yet) ----
        Ogre::Real editValue = Ogre::StringConverter::parseReal(editCaption);
        Ogre::String sliderName = sender->getUserString("slider" + sender->getName());
        if (false == sliderName.empty())
        {
            if (editValue < (*attribute)->getConstraints().first)
            {
                editValue = (*attribute)->getConstraints().first;
                editCaption = Ogre::StringConverter::toString(editValue);
                sender->setOnlyText(editCaption);
            }
            else if (editValue > (*attribute)->getConstraints().second)
            {
                editValue = (*attribute)->getConstraints().second;
                editCaption = Ogre::StringConverter::toString(editValue);
                sender->setOnlyText(editCaption);
            }

            MyGUI::ScrollBar* slider = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::ScrollBar>(sliderName, false);
            if (nullptr != slider)
            {
                Ogre::Real lowBorder = (*attribute)->getConstraints().first;
                Ogre::Real highBorder = (*attribute)->getConstraints().second;

                if ((*attribute)->getType() == NOWA::Variant::VAR_INT || (*attribute)->getType() == NOWA::Variant::VAR_UINT || (*attribute)->getType() == NOWA::Variant::VAR_ULONG)
                {
                    int value;
                    std::istringstream iss(editCaption);
                    if (iss >> value)
                    {
                        if (value < lowBorder)
                        {
                            value = static_cast<int>(lowBorder);
                        }
                        if (value > highBorder)
                        {
                            value = static_cast<int>(highBorder);
                        }
                        slider->setScrollPosition(static_cast<size_t>(value - lowBorder));
                    }
                }
                else
                {
                    Ogre::Real value;
                    std::istringstream iss(editCaption);
                    if (iss >> value)
                    {
                        if (value < lowBorder)
                        {
                            value = lowBorder;
                        }
                        if (value > highBorder)
                        {
                            value = highBorder;
                        }
                        slider->setScrollPosition(static_cast<size_t>((value - lowBorder) / (highBorder - lowBorder) * 1000.0f));
                    }
                }
            }
        }

        // ---- Early-return checks — NO variantCopy created yet, so no leak (BUG A fixed) ----
        // *attribute still holds OLD value here (not pre-written), so comparisons are correct
        if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionForceSet()))
        {
            // skip equality check — force re-apply even if value looks unchanged
        }
        else
        {
            if ((*attribute)->getString() == editCaption)
            {
                return; // no variantCopy exists yet — nothing to leak ✓
            }
        }

        if ((*attribute)->getList().size() > 0)
        {
            if ((*attribute)->getListSelectedValue() == editCaption)
            {
                return; // no variantCopy exists yet — nothing to leak ✓
            }
        }

        // snapshotOld — *attribute still holds old value
        this->editorManager->snapshotOldGameObjectComponentAttribute(this->gameObjects, this->gameObjectComponents, (*attribute)->getName());

        // Clone AFTER early returns — carries new value; *attribute keeps old value
        NOWA::Variant* variantCopy = (*attribute)->clone();
        this->setNewAttributeValue(sender, variantCopy);

        for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
        {
            // Setter: this->myVar (= *attribute) = old value, param = new value → proceeds ✓
            // Setter writes new value into this->myVar (= *attribute)
            this->gameObjectComponents[i]->actualizeValue(variantCopy);
        }

        delete variantCopy;

        // snapshotNew(*attribute) — IDENTICAL to original ordering; setter just wrote new value ✓
        this->editorManager->snapshotNewGameObjectComponentAttribute(*attribute);

        if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNeedRefresh()))
        {
            boost::shared_ptr<NOWA::EventDataRefreshGui> r(new NOWA::EventDataRefreshGui());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(r);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelComponent::notifyEditSelectAccept");
}

void PropertiesPanelComponent::notifyScrollChangePosition(MyGUI::ScrollBar* sender, size_t position)
{
    MyGUI::ScrollBar* scrollBar = sender->castType<MyGUI::ScrollBar>(false);
    if (nullptr != scrollBar)
    {
        MyGUI::EditBox** editPair = sender->getUserData<MyGUI::EditBox*>(false);
        if (nullptr != editPair)
        {
            // Send the text box change to the game object and internally actualize the data
            NOWA::Variant** attribute = (*editPair)->getUserData<NOWA::Variant*>(false);
            Ogre::Real value = 0.0f;
            if (NOWA::Variant::VAR_REAL == (*attribute)->getType())
            {
                value = (*attribute)->getConstraints().first + static_cast<float>(position) * ((*attribute)->getConstraints().second - (*attribute)->getConstraints().first) / 1000.0f;
            }
            else
            {
                value = position + (*attribute)->getConstraints().first;
            }

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, editPair, value]()
            {
                (*editPair)->setOnlyText(Ogre::StringConverter::toString(value));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelComponent::notifyScrollChangePosition");

            if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionForceSet()))
            {
                // Do nothing but jump over the next condition, so that the value will be reset, even its the same value
            }
            else
            {
                // Only proceed if a value changed
                if (Ogre::Math::RealEqual((*attribute)->getReal(), value))
                {
                    return;
                }
            }
#if 0
			// TODO: For undo Redo, is called to often! Just set those values on edit box! when final value is set via slider!
			if (false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
			{
				// Snapshot the old attribute name
				this->editorManager->snapshotOldGameObjectComponentAttribute(this->gameObjects, this->gameObjectComponents, (*attribute)->getName());
			}

			for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
			{
				NOWA::Variant* currentAttribute = this->gameObjectComponents[i]->getAttribute((*attribute)->getName());
				currentAttribute->setValue(value);
			}

			for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
			{
				this->gameObjectComponents[i]->actualizeValue(*attribute);
			}

			if (false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
			{
				this->editorManager->snapshotNewGameObjectComponentAttribute(*attribute);

				if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNeedRefresh()))
				{
					boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
					NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
				}
			}
#endif
        }
    }
}

// -----------------------------------------------------------------------------
// 9.  PropertiesPanelComponent::notifySliderMouseRelease
//
// CHANGE: merged two loops into one. variantCopy carries new real value.
//         actualizeValue(variantCopy). snapshotNew(*attribute).
// -----------------------------------------------------------------------------
void PropertiesPanelComponent::notifySliderMouseRelease(MyGUI::Widget* sender, int x, int y, MyGUI::MouseButton button)
{
    MyGUI::ScrollBar* scrollBar = sender->castType<MyGUI::ScrollBar>(false);
    if (nullptr == scrollBar)
    {
        return;
    }

    MyGUI::EditBox** editPair = sender->getUserData<MyGUI::EditBox*>(false);
    if (nullptr == editPair)
    {
        return;
    }

    NOWA::Variant** attribute = (*editPair)->getUserData<NOWA::Variant*>(false);
    if (nullptr == attribute)
    {
        return;
    }

    if (false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
    {
        this->editorManager->snapshotOldGameObjectComponentAttribute(this->gameObjects, this->gameObjectComponents, (*attribute)->getName());
    }

    // Clone carries new real value; *attribute (component's own Variant) keeps old value
    NOWA::Variant* variantCopy = (*attribute)->clone();
    variantCopy->setValue(Ogre::StringConverter::parseReal((*editPair)->getOnlyText()));

    for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
    {
        // Setter: this->myVar (= *attribute) = old, param = new → proceeds ✓
        this->gameObjectComponents[i]->actualizeValue(variantCopy);
    }

    delete variantCopy;

    if (false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
    {
        // snapshotNew(*attribute) — UNCHANGED from original; setter wrote new value there ✓
        this->editorManager->snapshotNewGameObjectComponentAttribute(*attribute);

        if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNeedRefresh()))
        {
            boost::shared_ptr<NOWA::EventDataRefreshGui> r(new NOWA::EventDataRefreshGui());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(r);
        }
    }
}

void PropertiesPanelComponent::notifySetItemBoxData(MyGUI::ItemBox* sender, const Ogre::String& resourceName)
{
    this->showDescription(sender);

    NOWA::Variant** attribute = sender->getUserData<NOWA::Variant*>();

    if (false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
    {
        this->editorManager->snapshotOldGameObjectComponentAttribute(this->gameObjects, this->gameObjectComponents, (*attribute)->getName());
    }

    NOWA::Variant* variantCopy = (*attribute)->clone();

    for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
    {
        auto currentAttribute = this->gameObjectComponents[i]->getAttribute((*attribute)->getName());
        variantCopy->setListSelectedOldValue(currentAttribute->getListSelectedValue());
        variantCopy->setListSelectedValue(resourceName);
        this->gameObjectComponents[i]->actualizeValue(variantCopy);
    }

    delete variantCopy;

    if (false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
    {
        this->editorManager->snapshotNewGameObjectComponentAttribute(*attribute);

        if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNeedRefresh()))
        {
            boost::shared_ptr<NOWA::EventDataRefreshGui> r(new NOWA::EventDataRefreshGui());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(r);
        }
    }
}

void PropertiesPanelComponent::notifyExecAction(NOWA::Variant* attribute, const Ogre::String& execId)
{
    if (true == execId.empty())
    {
        return;
    }

    if (false == attribute->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
    {
        this->editorManager->snapshotOldGameObjectComponentAttribute(this->gameObjects, this->gameObjectComponents, attribute->getName());
    }

    for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
    {
        this->gameObjectComponents[i]->executeAction(execId, attribute);
    }

    if (false == attribute->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
    {
        this->editorManager->snapshotNewGameObjectComponentAttribute(attribute);

        if (true == attribute->hasUserDataKey(NOWA::GameObject::AttrActionNeedRefresh()))
        {
            boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
        }
    }
}

// -----------------------------------------------------------------------------
// 5.  PropertiesPanelComponent::buttonHit
//
// CHANGE (else branch only): removed currentAttribute->setValue(). variantCopy
//         carries new bool. actualizeValue(variantCopy). snapshotNew(*attribute).
//         All other branches (dialogs, lua, append/delete/move/debug) unchanged.
// -----------------------------------------------------------------------------
void PropertiesPanelComponent::buttonHit(MyGUI::Widget* sender)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender]()
    {
        this->showDescription(sender);

        MyGUI::Button* button = sender->castType<MyGUI::Button>();
        bool hasAttribute = false;
        if (nullptr == button)
        {
            return;
        }

        NOWA::Variant** attribute = button->getUserData<NOWA::Variant*>(false);
        if (nullptr != attribute)
        {
            hasAttribute = true;
        }

        // ColorDialog
        if (true == hasAttribute && true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionColorDialog()))
        {
            PropertiesPanel::setShowPropertiesFlag(false);
            NOWA::Variant* variantCopy = (*attribute)->clone();
            ColourPanelManager::getInstance()->getColourPanel()->getWidget()->setUserData(MyGUI::Any(variantCopy));
            if (NOWA::Variant::VAR_VEC3 == variantCopy->getType())
            {
                ColourPanelManager::getInstance()->getColourPanel()->setColour(MyGUI::Colour(variantCopy->getVector3().x, variantCopy->getVector3().y, variantCopy->getVector3().z, 1.0f));
            }
            else if (NOWA::Variant::VAR_VEC4 == variantCopy->getType())
            {
                ColourPanelManager::getInstance()->getColourPanel()->setColour(MyGUI::Colour(variantCopy->getVector4().x, variantCopy->getVector4().y, variantCopy->getVector4().z, variantCopy->getVector4().w));
            }
            ColourPanelManager::getInstance()->getColourPanel()->setVisible(true);
            MyGUI::InputManager::getInstancePtr()->addWidgetModal(ColourPanelManager::getInstance()->getColourPanel()->getWidget());
            ColourPanelManager::getInstance()->getColourPanel()->eventColourAccept = MyGUI::newDelegate(this, &PropertiesPanelComponent::notifyColourAccept);
            ColourPanelManager::getInstance()->getColourPanel()->eventColourCancel = MyGUI::newDelegate((PropertiesPanelDynamic*)this, &PropertiesPanelDynamic::notifyColourCancel);

            // Attention: a modal dialog is open now. The refresh block at the end of this
            // lambda would queue EventDataRefreshGui, which rebuilds the properties panel
            // and takes the dialog down with it. The refresh has to happen when the dialog
            // is accepted or cancelled, not here.
            return;
        }
        // FileOpenDialog
        else if (true == hasAttribute && true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionFileOpenDialog()))
        {
            PropertiesPanel::setShowPropertiesFlag(false);
            NOWA::Variant* variantCopy = (*attribute)->clone();
            Ogre::String resourceGroupName = variantCopy->getUserDataValue(NOWA::GameObject::AttrActionFileOpenDialog());
            if (true == resourceGroupName.empty())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ImageData] ERROR: Could not open file dialog because the resource name is empty!");
                delete variantCopy;
                return;
            }
            this->openSaveFileDialog->getMainWidget()->setUserData(MyGUI::Any(variantCopy));

            Ogre::String fileType = "*";
            if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionFileType()))
            {
                fileType = (*attribute)->getUserDataValue(NOWA::GameObject::AttrActionFileType());
            }

            this->showFileOpenDialog("FileOpen", "*." + fileType, resourceGroupName);

            // Attention: focus is set AFTER doModal(). Before it, the dialog's main widget is
            // still invisible, and MyGUI drops mouse/key focus for invisible widgets, so the
            // two calls had no effect and the dialog opened without keyboard focus.
            MyGUI::InputManager::getInstancePtr()->setMouseFocusWidget(this->openSaveFileDialog->getMainWidget());
            MyGUI::InputManager::getInstancePtr()->setKeyFocusWidget(this->openSaveFileDialog->getMainWidget());

            // Attention: see the ColorDialog branch - no refresh while a modal dialog is up.
            return;
        }
        // LuaScript
        else if (nullptr != attribute && true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionLuaScript()))
        {
            Ogre::String absoluteLuaScriptFilePathName = (*attribute)->getUserDataValue(NOWA::GameObject::AttrActionLuaScript());
            NOWA::DeployResourceModule::getInstance()->openNOWALuaScriptEditor(absoluteLuaScriptFilePathName);
        }
        // GenerateLuaFunction
        else if (true == hasAttribute && true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionGenerateLuaFunction()))
        {
            if (nullptr != this->gameObject->getLuaScript())
            {
                NOWA::AppStateManager::getSingletonPtr()->getLuaScriptModule()->generateLuaFunctionName(this->gameObject->getLuaScript()->getScriptName(), (*attribute)->getUserDataValue(NOWA::GameObject::AttrActionGenerateLuaFunction()),
                    this->gameObject->getGlobal());
            }
        }
        // Append component
        else if (button == this->appendComponentButton)
        {
            int index = this->gameObjects[0]->getIndexFromComponent(this->gameObjectComponents[0]);
            if (-1 != index)
            {
                boost::shared_ptr<EventDataShowComponentsPanel> eventDataShowComponentsPanel(new EventDataShowComponentsPanel(index));
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataShowComponentsPanel);
            }
        }
        // Delete component
        else if (button == this->deleteComponentButton)
        {
            std::vector<unsigned long> gameObjectIds(this->gameObjects.size());
            for (size_t i = 0; i < this->gameObjects.size(); i++)
            {
                Ogre::String className = this->gameObjectComponents[0]->getClassName();
                if (NOWA::GameObjectController::MAIN_GAMEOBJECT_ID == this->gameObjects[i]->getId())
                {
                    if (className == NOWA::NodeComponent::getStaticClassName())
                    {
                        return;
                    }
                }
                else if (NOWA::GameObjectController::MAIN_LIGHT_ID == this->gameObjects[i]->getId())
                {
                    if (className == NOWA::LightDirectionalComponent::getStaticClassName())
                    {
                        return;
                    }
                }
                else if (NOWA::GameObjectController::MAIN_CAMERA_ID == this->gameObjects[i]->getId())
                {
                    if (className == NOWA::CameraComponent::getStaticClassName())
                    {
                        return;
                    }
                }
                gameObjectIds[i] = this->gameObjects[i]->getId();
            }
            int index = this->gameObjects[0]->getIndexFromComponent(this->gameObjectComponents[0]);
            if (-1 != index)
            {
                this->editorManager->deleteComponent(gameObjectIds, static_cast<unsigned int>(index));
            }

            boost::shared_ptr<NOWA::EventDataRefreshGui> r(new NOWA::EventDataRefreshGui());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(r);
            boost::shared_ptr<NOWA::EventDataGenerateCategories> c(new NOWA::EventDataGenerateCategories());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(c);
        }
        // Debug data
        else if (button == this->debugDataComponentButton)
        {
            for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
            {
                this->gameObjectComponents[i]->showDebugData();
            }
            this->debugDataComponentButton->setStateCheck(this->gameObjectComponents[0]->getShowDebugData());
        }
        // Move up
        else if (button == this->moveUpComponentButton)
        {
            for (size_t i = 0; i < this->gameObjects.size(); i++)
            {
                int index = this->gameObjects[i]->getIndexFromComponent(this->gameObjectComponents[0]);
                if (-1 != index)
                {
                    this->gameObjects[i]->moveComponentUp(index);
                }
            }
            boost::shared_ptr<NOWA::EventDataSceneModified> s(new NOWA::EventDataSceneModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(s);
            boost::shared_ptr<NOWA::EventDataRefreshGui> r(new NOWA::EventDataRefreshGui());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(r);
            boost::shared_ptr<NOWA::EventDataGenerateCategories> c(new NOWA::EventDataGenerateCategories());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(c);
        }
        // Move down
        else if (button == this->moveDownComponentButton)
        {
            for (size_t i = 0; i < this->gameObjects.size(); i++)
            {
                int index = this->gameObjects[i]->getIndexFromComponent(this->gameObjectComponents[0]);
                if (-1 != index)
                {
                    this->gameObjects[i]->moveComponentDown(index);
                }
            }
            boost::shared_ptr<NOWA::EventDataSceneModified> s(new NOWA::EventDataSceneModified());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(s);
            boost::shared_ptr<NOWA::EventDataRefreshGui> r(new NOWA::EventDataRefreshGui());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(r);
            boost::shared_ptr<NOWA::EventDataGenerateCategories> c(new NOWA::EventDataGenerateCategories());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(c);
        }
        // ---- Bool checkbox (generic component attribute) ---- THE KEY FIX ----
        else
        {
            button->setStateCheck(!button->getStateCheck());
            attribute = button->getUserData<NOWA::Variant*>();
            hasAttribute = (nullptr != attribute);

            if (true == hasAttribute)
            {
                if (NOWA::PhysicsActiveComponent::AttrSleep() == (*attribute)->getName())
                {
                    return;
                }

                if (false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
                {
                    // snapshotOld — component's own Variant (*attribute) still holds old value
                    this->editorManager->snapshotOldGameObjectComponentAttribute(this->gameObjects, this->gameObjectComponents, (*attribute)->getName());
                }

                // Clone carries new bool; *attribute (component's own Variant) keeps old value
                NOWA::Variant* variantCopy = (*attribute)->clone();
                variantCopy->setValue(button->getStateCheck());

                for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
                {
                    // Setter: this->myVar (= *attribute) = old, param = new → proceeds ✓
                    // Setter writes new value into this->myVar (= *attribute)
                    this->gameObjectComponents[i]->actualizeValue(variantCopy);
                }

                delete variantCopy;

                if (false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
                {
                    // snapshotNew(*attribute) — UNCHANGED from original; setter wrote new value there ✓
                    this->editorManager->snapshotNewGameObjectComponentAttribute(*attribute);
                }
            }
        }

        if (true == hasAttribute && false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
        {
            if (nullptr != attribute && true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNeedRefresh()))
            {
                boost::shared_ptr<NOWA::EventDataRefreshGui> r(new NOWA::EventDataRefreshGui());
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(r);
            }
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelComponent::buttonHit");
}

// -----------------------------------------------------------------------------
// 6.  PropertiesPanelComponent::notifyComboChangedPosition
//
// CHANGE: removed currentAttribute->setListSelectedValue(). variantCopy carries
//         new selected. actualizeValue(variantCopy). snapshotNew(*attribute).
// -----------------------------------------------------------------------------
void PropertiesPanelComponent::notifyComboChangedPosition(MyGUI::ComboBox* sender, size_t index)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender]()
    {
        this->showDescription(sender);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelComponent::notifyComboChangedPosition");

    NOWA::Variant** attribute = sender->getUserData<NOWA::Variant*>();

    if (false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
    {
        this->editorManager->snapshotOldGameObjectComponentAttribute(this->gameObjects, this->gameObjectComponents, (*attribute)->getName());
    }

    // Clone carries new selected value; *attribute (component's own Variant) keeps old selected
    NOWA::Variant* variantCopy = (*attribute)->clone();

    for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
    {
        auto currentAttribute = this->gameObjectComponents[i]->getAttribute((*attribute)->getName());
        variantCopy->setListSelectedOldValue(currentAttribute->getListSelectedValue());
        variantCopy->setListSelectedValue(sender->getItem(index));
        // Setter: this->myList (= *attribute for comp[0]) = old selected, param = new → proceeds ✓
        // Setter writes new selected into this->myList
        this->gameObjectComponents[i]->actualizeValue(variantCopy);
    }

    delete variantCopy;

    if (false == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
    {
        // snapshotNew(*attribute) — IDENTICAL to original; setter wrote new selected there ✓
        this->editorManager->snapshotNewGameObjectComponentAttribute(*attribute);

        if (true == (*attribute)->hasUserDataKey(NOWA::GameObject::AttrActionNeedRefresh()))
        {
            boost::shared_ptr<NOWA::EventDataRefreshGui> r(new NOWA::EventDataRefreshGui());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(r);
        }
    }
}

void PropertiesPanelComponent::notifyColourAccept(MyGUI::ColourPanel* sender)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender]()
    {
        Ogre::Vector4 colour(sender->getColour().red, sender->getColour().green, sender->getColour().blue, sender->getColour().alpha);

        NOWA::Variant** copiedAttribute = sender->getWidget()->getUserData<NOWA::Variant*>();
        if (NOWA::Variant::VAR_VEC3 == (*copiedAttribute)->getType())
        {
            (*copiedAttribute)->setValue(Ogre::Vector3(colour.x, colour.y, colour.z));
        }
        else
        {
            (*copiedAttribute)->setValue(colour);
        }

        MyGUI::InputManager::getInstancePtr()->removeWidgetModal(ColourPanelManager::getInstance()->getColourPanel()->getWidget());
        ColourPanelManager::getInstance()->getColourPanel()->setVisible(false);

        if (false == (*copiedAttribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
        {
            // Snapshot the old attribute name
            this->editorManager->snapshotOldGameObjectComponentAttribute(this->gameObjects, this->gameObjectComponents, (*copiedAttribute)->getName());
        }

        for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
        {
            auto currentAttribute = this->gameObjectComponents[i]->getAttribute((*copiedAttribute)->getName());
            this->gameObjectComponents[i]->actualizeValue(*copiedAttribute);
        }

        if (false == (*copiedAttribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
        {
            // Snapshot the new attribute
            this->editorManager->snapshotNewGameObjectComponentAttribute(*copiedAttribute);
        }
        // Delete the copied attribute
        delete (*copiedAttribute);

        // Sent when a property has changed, so that the properties panel can be refreshed with new values
        boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelComponent::notifyColourAccept");
}

void PropertiesPanelComponent::notifyEndDialog(tools::Dialog* sender, bool result)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender, result]()
    {
        if (true == result)
        {
            PropertiesPanel::setShowPropertiesFlag(true);
            if (this->openSaveFileDialog->getMode() == "FileOpen")
            {
                MyGUI::InputManager::getInstancePtr()->setMouseFocusWidget(this->openSaveFileDialog->getMainWidget());
                MyGUI::InputManager::getInstancePtr()->setKeyFocusWidget(this->openSaveFileDialog->getMainWidget());
                NOWA::Variant** copiedAttribute = sender->getMainWidget()->getUserData<NOWA::Variant*>();
                Ogre::String tempFileName = this->openSaveFileDialog->getFileName();
                (*copiedAttribute)->setValue(tempFileName);
                (*copiedAttribute)->addUserData("PathToFolder", this->openSaveFileDialog->getCurrentFolder());

                if (false == (*copiedAttribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
                {
                    // Snapshot the old attribute name
                    this->editorManager->snapshotOldGameObjectComponentAttribute(this->gameObjects, this->gameObjectComponents, (*copiedAttribute)->getName());
                }

                for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
                {
                    auto currentAttribute = this->gameObjectComponents[i]->getAttribute((*copiedAttribute)->getName());
                    currentAttribute->copyUserData(*copiedAttribute);
                    this->gameObjectComponents[i]->actualizeValue(*copiedAttribute);
                }

                if (false == (*copiedAttribute)->hasUserDataKey(NOWA::GameObject::AttrActionNoUndo()))
                {
                    // Snapshot the new attribute
                    this->editorManager->snapshotNewGameObjectComponentAttribute(*copiedAttribute);
                }
                // Delete the copied attribute
                delete (*copiedAttribute);

                // Sent when a property has changed, so that the properties panel can be refreshed with new values
                boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);
            }
        }
        if (nullptr != this->openSaveFileDialog)
        {
            this->openSaveFileDialog->endModal();
            MyGUI::InputManager::getInstancePtr()->_resetMouseFocusWidget();
            MyGUI::InputManager::getInstancePtr()->resetKeyFocusWidget();
            // Lets the camera move again
            NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
            NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PropertiesPanelComponent::notifyEndDialog");
}
