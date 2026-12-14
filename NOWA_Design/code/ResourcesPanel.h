#ifndef RESOURCES_PANEL_H
#define RESOURCES_PANEL_H

#include "BaseLayout/BaseLayout.h"
#include "PanelView/BasePanelView.h"
#include "PanelView/BasePanelViewItem.h"
#include "TreeControl/TreeControl.h"
#include "TreeControl/TreeControlItem.h"

class ProjectManager;

class ResourcesPanelCell : public wraps::BasePanelViewCell
{
public:
    ResourcesPanelCell(MyGUI::Widget* parent) : BasePanelViewCell("ResourcesPanelCell.layout", parent)
    {
        assignWidget(mTextCaption, "text_Caption");
        assignWidget(this->buttonMinimize, "button_Minimize");
        assignWidget(mWidgetClient, "widget_Client");
        mTextCaption->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &ResourcesPanelCell::notifyMouseButtonDoubleClick);
        this->buttonMinimize->eventMouseButtonPressed += MyGUI::newDelegate(this, &ResourcesPanelCell::notfyMouseButtonPressed);
    }

    virtual void setMinimized(bool _minimized)
    {
        wraps::BasePanelViewCell::setMinimized(_minimized);
        this->buttonMinimize->setStateSelected(isMinimized());
    }

private:
    void notfyMouseButtonPressed(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id)
    {
        if (id == MyGUI::MouseButton::Left)
        {
            setMinimized(!isMinimized());
        }
    }

    void notifyMouseButtonDoubleClick(MyGUI::Widget* sender)
    {
        setMinimized(!isMinimized());
    }

private:
    MyGUI::Button* buttonMinimize;
};

/////////////////////////////////////////////////////////////////////////

class ResourcesPanelView : public wraps::BasePanelView<ResourcesPanelCell>
{
public:
    ResourcesPanelView(MyGUI::Widget* parent) : wraps::BasePanelView<ResourcesPanelCell>("", parent)
    {
    }
};

///////////////////////////////////////////////////////////////////////

class ResourcesPanelMeshes;
class ResourcesPanelGameObjects;
class ResourcesPanelMeshPreview;
class ResourcesPanelDataBlocks;
class ResourcesPanelTextures;
class ResourcesPanelProject;
class ResourcesPanelLuaScript;
class ResourcesPanelPlugins;

class ResourcesPanel : public wraps::BaseLayout
{
public:
    ResourcesPanel(const MyGUI::FloatCoord& coords);

    void setEditorManager(NOWA::EditorManager* editorManager);

    void setProjectManager(ProjectManager* projectManager);

    void destroyContent(void);

    void setVisible(bool show);

    void refresh(void);

    void clear(void);

private:
    NOWA::EditorManager* editorManager;
    ResourcesPanelView* resourcesPanelView1;
    ResourcesPanelView* resourcesPanelView2;
    ResourcesPanelView* resourcesPanelView3;
    ResourcesPanelView* resourcesPanelView4;
    ResourcesPanelMeshes* resourcesPanelMeshes;
    ResourcesPanelGameObjects* resourcesPanelGameObjects;
    ResourcesPanelDataBlocks* resourcesPanelDataBlocks;
    ResourcesPanelTextures* resourcesPanelTextures;
    ResourcesPanelProject* resourcesPanelProject;
    ResourcesPanelLuaScript* resourcesPanelLuaScript;
    ResourcesPanelPlugins* resourcesPanelPlugins;
    ResourcesPanelMeshPreview* resourcesPanelMeshPreview;
};

////////////////////////////////////////////////////////////////////////

class ResourcesPanelMeshes : public wraps::BasePanelViewItem
{
public:
    ResourcesPanelMeshes();

    void setEditorManager(NOWA::EditorManager* editorManager);

    virtual void initialise();
    virtual void shutdown();

    void clear(void);

    void notifyTreeNodePrepare(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node);
    void notifyTreeNodeSelected(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node);
    void editTextChange(MyGUI::Widget* sender);

    // The preview panel, that shows the mesh selected in this tree
    void setMeshPreview(ResourcesPanelMeshPreview* meshPreview);

private:
    void loadMeshes(const Ogre::String& filter);
    // Event delegates
    void handleRefreshMeshResources(NOWA::EventDataPtr eventData);

private:
    MyGUI::EditBox* resourcesSearchEdit;
    NOWA::AutoCompleteSearch autoCompleteSearch;
    MyGUI::TreeControl* meshesTree;
    NOWA::EditorManager* editorManager;
    MyGUI::ImageBox* imageBox;
    ResourcesPanelMeshPreview* meshPreview = nullptr;
};

///////////////////////////////////////////////////////////////////////

/**
 * @brief	Preview of a mesh below the meshes tree. The mesh is rendered by an own camera in an own small scene manager into a render texture,
 *			which an ImageBox shows. The camera distance is fitted to the bounding sphere of the mesh, so the mesh always fits into the panel.
 *			Left mouse drag inside the panel rotates the mesh, double click resets the view. Shown for a mesh selected in the meshes tree or
 *			for the mesh of a game object selected in the game objects tree.
 * @note	All Ogre and MyGUI work runs on the render thread.
 */
class ResourcesPanelMeshPreview : public wraps::BasePanelViewItem
{
public:
    ResourcesPanelMeshPreview();

    void setEditorManager(NOWA::EditorManager* editorManager);

    virtual void initialise();
    virtual void shutdown();

    /**
     * @brief	Shows the given mesh (e.g. "Case1.mesh"). An empty name or a mesh that cannot be loaded clears the preview.
     */
    void showMesh(const Ogre::String& meshName);

    /**
     * @brief	Removes the shown mesh, the panel stays empty.
     */
    void clear(void);

private:
    void showMeshOnRenderThread(const Ogre::String& meshName);
    void createPreviewScene(void);
    void destroyPreviewScene(void);
    void destroyPreviewItem(void);
    void applyRotation(void);
    void fitCamera(void);

    void notifyMouseButtonPressed(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id);
    void notifyMouseDrag(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id);
    void notifyMouseButtonDoubleClick(MyGUI::Widget* sender);

private:
    NOWA::EditorManager* editorManager;
    MyGUI::ImageBox* previewImage;

    Ogre::SceneManager* previewSceneManager;
    Ogre::Camera* previewCamera;
    Ogre::Light* previewLight;
    Ogre::SceneNode* lightNode;
    Ogre::SceneNode* rotateNode;
    Ogre::SceneNode* modelNode;
    Ogre::Item* previewItem;
    Ogre::TextureGpu* previewTexture;
    Ogre::CompositorWorkspace* previewWorkspace;
    Ogre::String currentMeshName;

    Ogre::Real yawDegree;
    Ogre::Real pitchDegree;
    int lastMouseX;
    int lastMouseY;
};

///////////////////////////////////////////////////////////////////////

class ResourcesPanelGameObjects : public wraps::BasePanelViewItem
{
public:
    ResourcesPanelGameObjects();

    void setEditorManager(NOWA::EditorManager* editorManager);

    virtual void initialise();
    virtual void shutdown();

    void clear(void);
    void refresh(const Ogre::String& filter);

    // The preview panel, that shows the mesh of the game object selected in this tree
    void setMeshPreview(ResourcesPanelMeshPreview* meshPreview);

protected:
    void notifyTreeNodeSelected(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node);
    void keyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, MyGUI::Char _char);
    void keyButtonReleased(MyGUI::Widget* sender, MyGUI::KeyCode key);
    void editTextChange(MyGUI::Widget* sender);
    void mouseLostFocus(MyGUI::Widget* sender, MyGUI::Widget* oldWidget);
    void mouseRootChangeFocus(MyGUI::Widget* sender, bool bFocus);
    void onMouseClick(MyGUI::Widget* sender);

private:
    // Event delegates
    void handleRefreshGameObjectsPanel(NOWA::EventDataPtr eventData);

    void handleGameObjectDeleted(NOWA::EventDataPtr eventData);

    void selectAllNodes(MyGUI::TreeControl* treeControl);

    void deleteSelectedGameObjects(void);

private:
    MyGUI::EditBox* resourcesSearchEdit;
    NOWA::AutoCompleteSearch autoCompleteSearch;
    MyGUI::TreeControl* gameObjectsTree;
    NOWA::EditorManager* editorManager;
    MyGUI::ImageBox* imageBox;
    Ogre::String oldSelectedText;
    bool ctrlPressed;
    bool selectAll;
    std::set<unsigned long> pendingDeletionIds;
    ResourcesPanelMeshPreview* meshPreview = nullptr;
};

///////////////////////////////////////////////////////////////////////

class ResourcesPanelDataBlocks : public wraps::BasePanelViewItem
{
public:
    ResourcesPanelDataBlocks();

    void setEditorManager(NOWA::EditorManager* editorManager);

    virtual void initialise();
    virtual void shutdown();

    void clear(void);

    void notifyTreeNodeSelected(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node);
    void notifyKeyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, MyGUI::Char ch);
    void notifyTreeContextMenu(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node);
    void editTextChange(MyGUI::Widget* sender);

private:
    void loadDataBlocks(const Ogre::String& filter);

private:
    MyGUI::EditBox* resourcesSearchEdit;
    NOWA::AutoCompleteSearch autoCompleteSearch;
    NOWA::EditorManager* editorManager;
    MyGUI::TreeControl* dataBlocksTree;
    Ogre::String selectedText;
    MyGUI::ImageBox* datablockPreview;
};

///////////////////////////////////////////////////////////////////////

class ResourcesPanelTextures : public wraps::BasePanelViewItem
{
public:
    ResourcesPanelTextures();

    void setEditorManager(NOWA::EditorManager* editorManager);

    virtual void initialise();
    virtual void shutdown();

    void clear(void);

    void notifyTreeNodeSelected(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node);
    void notifyKeyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, MyGUI::Char ch);
    void notifyTreeContextMenu(MyGUI::TreeControl* treeControl, MyGUI::TreeControl::Node* node);
    void editTextChange(MyGUI::Widget* sender);

private:
    void loadTextures(const Ogre::String& filter);

private:
    MyGUI::EditBox* resourcesSearchEdit;
    NOWA::AutoCompleteSearch autoCompleteSearch;
    NOWA::EditorManager* editorManager;
    MyGUI::TreeControl* texturesTree;
    Ogre::String selectedText;
    MyGUI::ImageBox* texturePreview;
};

///////////////////////////////////////////////////////////////////////

class ResourcesPanelProject : public wraps::BasePanelViewItem
{
public:
    ResourcesPanelProject();
    virtual ~ResourcesPanelProject();

    void setEditorManager(NOWA::EditorManager* editorManager);
    void setProjectManager(ProjectManager* projectManager);

    void initialise(void) override;
    void shutdown(void) override;
    void clear(void);

    void populateFilesTree(const Ogre::String& folderPath);

private:
    void handleSingleClick(MyGUI::TreeControl::Node* node);
    void handleDoubleClick(MyGUI::TreeControl::Node* node);

    void sortTreeNodesByName(MyGUI::TreeControl::Node* parentNode);
    // void sortTreeNodesByExtension(MyGUI::TreeControl::Node* parentNode);
private:
    void handleEventDataResourceCreated(NOWA::EventDataPtr eventData);
    void handleSceneModified(NOWA::EventDataPtr eventData);
    void handleEventDataGameObjectMadeGlobal(NOWA::EventDataPtr eventData);

private:
    void notifyKeyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, MyGUI::Char ch);
    void notifyTreeNodeClick(MyGUI::TreeControl* sender, MyGUI::TreeControl::Node* node);
    void notifyTreeNodeDoubleClick(MyGUI::TreeControl* sender, MyGUI::TreeControl::Node* node);
    void notifyMessageBoxEndLoad(MyGUI::Message* sender, MyGUI::MessageBoxStyle result);

private:
    MyGUI::TreeControl* filesTreeControl;
    NOWA::EditorManager* editorManager;
    ProjectManager* projectManager;

    std::string selectedText;
    std::chrono::steady_clock::time_point lastClickTime;
    MyGUI::TreeControl::Node* lastClickedNode;
    bool hasSceneChanges;
    Ogre::String currentSceneName;
};

///////////////////////////////////////////////////////////////////////

class ResourcesPanelLuaScript : public wraps::BasePanelViewItem
{
public:
    ResourcesPanelLuaScript();
    virtual ~ResourcesPanelLuaScript();

    void setEditorManager(NOWA::EditorManager* editorManager);
    void setProjectManager(ProjectManager* projectManager);

    void initialise(void) override;
    void shutdown(void) override;
    void clear(void);

    void populateListBox(void);

private:
    void buttonHit(MyGUI::Widget* sender);

    void handleLuaScriptModified(NOWA::EventDataPtr eventData);

private:
    MyGUI::ListBox* listBox;
    MyGUI::Button* upButton;
    MyGUI::Button* downButton;
    NOWA::EditorManager* editorManager;
    ProjectManager* projectManager;

    Ogre::String selectedText;
};

///////////////////////////////////////////////////////////////////////

class ResourcesPanelPlugins : public wraps::BasePanelViewItem
{
public:
    ResourcesPanelPlugins();
    virtual ~ResourcesPanelPlugins();

    void setEditorManager(NOWA::EditorManager* editorManager);
    void setProjectManager(ProjectManager* projectManager);

    void initialise(void) override;
    void shutdown(void) override;
    void clear(void);

    void populateListBox(void);

private:
    void onListBoxItemSelected(MyGUI::ListBox* sender, size_t index);

private:
    MyGUI::ListBox* listBox;
    MyGUI::EditBox* infoTextBox;
    MyGUI::Button* buyButton;
    NOWA::EditorManager* editorManager;
    ProjectManager* projectManager;

    Ogre::String selectedText;
};

#endif
