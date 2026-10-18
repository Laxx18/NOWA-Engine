#ifndef PROPERTIES_PANEL_H
#define PROPERTIES_PANEL_H

#include "BaseLayout/BaseLayout.h"
#include "ColourPanelManager.h"
#include "OpenSaveFileDialogExtended.h"
#include "PanelView/BasePanelView.h"
#include "PanelView/BasePanelViewItem.h"

#include <map>
#include <vector>

class ImageData
{
public:
    ImageData();

    ~ImageData();

    void setResourceName(const Ogre::String& resourceName);

    bool isEmpty() const;

    MyGUI::ResourceImageSetPtr getResourceImagePtr(void) const;

    void setImageBoxBack(MyGUI::ImageBox* imageBack);

    void setImageBoxItem(MyGUI::ImageBox* imageItem);

    MyGUI::ImageBox* getImageBoxBack(void) const;

    MyGUI::ImageBox* getImageBoxItem(void) const;

private:
    Ogre::String resourceName;

    MyGUI::ResourceImageSetPtr resourceImage;
    MyGUI::ImageBox* imageBack;
    MyGUI::ImageBox* imageItem;
};

//////////////////////////////////////////////////////////////////)

class PropertiesPanelCell : public wraps::BasePanelViewCell
{
public:
    PropertiesPanelCell(MyGUI::Widget* parent) : BasePanelViewCell("PropertiesPanelCell.layout", parent), component(nullptr)
    {
        assignWidget(mTextCaption, "text_Caption");
        assignWidget(this->buttonMinimize, "button_Minimize");
        assignWidget(mWidgetClient, "widget_Client");
        mTextCaption->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &PropertiesPanelCell::notifyMouseButtonDoubleClick);
        this->buttonMinimize->eventMouseButtonPressed += MyGUI::newDelegate(this, &PropertiesPanelCell::notfyMouseButtonPressed);
    }

    virtual void setMinimized(bool _minimized)
    {
        wraps::BasePanelViewCell::setMinimized(_minimized);
        this->buttonMinimize->setStateSelected(isMinimized());

        // NOWA::GameObjectComponent* tempComponent = reinterpret_cast<NOWA::GameObjectComponent*>(Ogre::StringConverter::parseSizeT(strComponentAdress));
        NOWA::GameObjectComponent** tempComponent = this->getMainWidget()->getUserData<NOWA::GameObjectComponent*>(false);

        if (tempComponent != nullptr)
        {
            this->component = *tempComponent;
        }

        if (nullptr != this->component)
        {
            this->component->setIsExpanded(false == isMinimized());
        }
    }

private:
    void notfyMouseButtonPressed(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id)
    {
        if (this->buttonMinimize == sender)
        {
            if (id == MyGUI::MouseButton::Left)
            {
                setMinimized(!isMinimized());
            }
        }
    }

    void notifyMouseButtonDoubleClick(MyGUI::Widget* sender)
    {
        setMinimized(!isMinimized());
    }

private:
    MyGUI::Button* buttonMinimize;
    NOWA::GameObjectComponent* component;
};

/////////////////////////////////////////////////////////////////////////

class PropertiesPanelView : public wraps::BasePanelView<PropertiesPanelCell>
{
public:
    PropertiesPanelView(MyGUI::Widget* parent) : wraps::BasePanelView<PropertiesPanelCell>("", parent)
    {
    }
};

///////////////////////////////////////////////////////////////////////

class PropertiesPanelDirector;
class PropertiesPanelDynamic;
class PropertiesPanelInfo;

class PropertiesPanel : public wraps::BaseLayout
{
public:
    PropertiesPanel(const MyGUI::FloatCoord& coords);

    void setEditorManager(NOWA::EditorManager* editorManager);

    void clearProperties(void);

    void destroyContent(void);

    void setVisible(bool show);

    void showProperties(unsigned int componentIndex = 0);

    void showProperties(std::vector<NOWA::GameObject*> gameObjects, unsigned int componentIndex = 0);

    PropertiesPanelDynamic* getPropertiesPanelItem(size_t index);

    // Writes the current position, orientation and scale of the single selected game object into the existing edit boxes, without rebuilding the panel. Render thread only.
    void refreshTransformValues(void);

public:
    static void setShowPropertiesFlag(bool bShowProperties);

    static bool getShowPropertiesFlag(void);

private:
    // Event delegates
    void handleRefreshPropertiesPanel(NOWA::EventDataPtr eventData);
    void onMouseWheel(MyGUI::Widget* sender, int rel);
    void onMouseRelease(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id);

    // Incremental properties build (see NOWA_PROPERTIES_INCREMENTAL_BUILD in PropertiesPanel.cpp). Everything here runs on the render thread only.
    void beginIncrementalBuild(const std::vector<NOWA::GameObject*>& gameObjects, unsigned int componentIndex);
    void cancelIncrementalBuild(void);
    void finishIncrementalBuild(void);
    bool validateIncrementalBuild(void);
    bool processIncrementalBuildStep(void);
    void runIncrementalBuildChunk(void);
    void applyPanelCreationWidth(void);
    void restorePanelClientWidth(void);
    void onIncrementalBuildFrameStart(float timeSinceLastFrame);

    // Keeps the shown position, orientation and scale up to date, when the game object is moved (gizmo, physics, undo, lua etc.). Runs on the render thread.
    void onTransformRefreshFrameStart(float timeSinceLastFrame);

private:
    static bool bShowProperties;

    struct IncrementalBuild
    {
        enum Stage
        {
            GAME_OBJECT_ATTRIBUTES = 0,
            COMPONENT_PANEL,
            COMPONENT_ATTRIBUTES,
            INFO_DATA,
            DONE
        };

        bool active = false;
        bool frameListenerAdded = false;
        // Increased for each new build, so that a re-entry during a step is detected
        unsigned int buildId = 0;
        Stage stage = DONE;
        std::vector<unsigned long> gameObjectIds;
        std::vector<NOWA::GameObject*> gameObjects;
        // [component index][game object index]
        std::vector<std::vector<NOWA::GameObjectComponent*>> components;
        std::map<Ogre::String, bool> gameObjectSameValues;
        std::map<Ogre::String, bool> componentSameValues;
        bool componentsAreSame = true;
        unsigned int componentIndex = 0;
        size_t nextComponent = 0;
        size_t nextAttribute = 0;
        PropertiesPanelDynamic* currentPanel = nullptr;
        // addProperty lays out with the client width and relies on MyGUI's alignment to stretch the widgets, when the panel view sets the real width.
        // Properties added after that would be laid out with the real width and look different, so the client is shrunk to its creation width while adding.
        int panelCreationClientWidth = 0;
        int panelRestoreClientWidth = 0;
        bool panelClientShrunk = false;
        int infoCreationClientWidth = 0;
        int overallScrollPosition = 0;
        int componentScrollPosition = 0;
        bool hasComponentScrollPosition = false;
        int restoreScrollPosition = -1;
        double startTimeMs = 0.0;
        double maxChunkMs = 0.0;
        unsigned int chunkCount = 0;
    };

private:
    NOWA::EditorManager* editorManager;
    PropertiesPanelView* propertiesPanelView1;
    PropertiesPanelView* propertiesPanelView2;
    PropertiesPanelDirector* propertiesPanelDirector;
    PropertiesPanelInfo* propertiesPanelInfo;
    OpenSaveFileDialogExtended* openSaveFileDialog;
    IncrementalBuild incrementalBuild;
    // Id of the single game object, whose transform values are kept up to date (0 = none)
    unsigned long transformRefreshGameObjectId;
    float transformRefreshTimer;
    bool transformRefreshListenerAdded;
};

////////////////////////////////////////////////////////////////////////

class PropertiesPanelInfo : public wraps::BasePanelViewItem
{
public:
    friend class PropertiesPanel;

    PropertiesPanelInfo();

    void setInfo(const Ogre::String& info);

    void listData(NOWA::GameObject* gameObject);

    virtual void initialise();
    virtual void shutdown();

private:
    MyGUI::EditBox* propertyInfo;
    MyGUI::VectorWidgetPtr itemsText;
    MyGUI::VectorWidgetPtr itemsEdit;
    int heightCurrent;
    MyGUI::ScrollView* infoScrollView;
};

///////////////////////////////////////////////////////////////////////

class PropertiesPanelDynamic : public wraps::BasePanelViewItem
{
public:
    friend class PropertiesPanel;

    PropertiesPanelDynamic(const std::vector<NOWA::GameObject*>& gameObjects, const Ogre::String& name);

    virtual ~PropertiesPanelDynamic();

    void setEditorManager(NOWA::EditorManager* editorManager);
    void setPropertiesPanelInfo(PropertiesPanelInfo* propertiesPanelInfo);

    virtual void initialise() override;
    virtual void shutdown() override;
    virtual void notifyEditSelectAccept(MyGUI::EditBox* sender) = 0;
    virtual void buttonHit(MyGUI::Widget* sender) = 0;
    virtual void setFocus(MyGUI::Widget* sender, MyGUI::Widget* oldWidget);
    virtual void mouseLostFocus(MyGUI::Widget* sender, MyGUI::Widget* oldWidget);
    virtual void mouseRootChangeFocus(MyGUI::Widget* sender, bool bFocus);
    virtual void editTextChange(MyGUI::Widget* sender);
    virtual void onKeyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode code, MyGUI::Char c);
    virtual void notifyComboChangedPosition(MyGUI::ComboBox* sender, size_t index) = 0;
    virtual void notifyColourAccept(MyGUI::ColourPanel* sender) = 0;
    virtual void notifyEndDialog(tools::Dialog* sender, bool result) = 0;
    virtual void notifyScrollChangePosition(MyGUI::ScrollBar* sender, size_t position) = 0;
    virtual void notifySliderMouseRelease(MyGUI::Widget* sender, int x, int y, MyGUI::MouseButton button) = 0;
    virtual void notifySetItemBoxData(MyGUI::ItemBox* sender, const Ogre::String& resourceName) = 0;
    virtual void onAutoCompleteComboSelectAccept(MyGUI::ComboBox* sender, size_t index);
    virtual void onExecButtonHit(MyGUI::Widget* sender);

    virtual void notifyExecAction(NOWA::Variant* attribute, const Ogre::String& execId);

    void onMouseDoubleClick(MyGUI::Widget* sender);
    void onMouseClick(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id);
    void notifyColourCancel(MyGUI::ColourPanel* sender);
    void requestCoordItem(MyGUI::ItemBox* sender, MyGUI::IntCoord& coord, bool drag);
    void requestCreateWidgetItem(MyGUI::ItemBox* sender, MyGUI::Widget* item);
    void requestDrawItem(MyGUI::ItemBox* sender, MyGUI::Widget* item, const MyGUI::IBDrawItemInfo& info);

    bool showFileOpenDialog(const Ogre::String& action, const Ogre::String& fileMask, Ogre::String& resourceGroupName);

    void setVisibleCount(unsigned int count);
    void addProperty(NOWA::GameObject* gameObject, const Ogre::String& name, NOWA::Variant* attribute, bool allValuesSame);

    void createRealSlider(const int& valueWidth, const int& valueLeft, const int& height, const Ogre::String& name, NOWA::Variant*& attribute);

    void createIntSlider(const int& valueWidth, const int& valueLeft, const int& height, const Ogre::String& name, NOWA::Variant*& attribute);

    MyGUI::Widget* addSeparator(void);

protected:
    void showDescription(MyGUI::Widget* sender);

    // Helper methods for autocomplete
    void filterAutoCompleteCombo(MyGUI::EditBox* searchEdit, MyGUI::ComboBox* comboBox, const Ogre::String& filter);
    MyGUI::ComboBox* getLinkedComboBox(MyGUI::EditBox* searchEdit);
    MyGUI::EditBox* getLinkedSearchEdit(MyGUI::ComboBox* comboBox);

    // size_t findItemIndexByText(MyGUI::ComboBox* comboBox, const Ogre::String& text);

    // Event handlers for autocomplete
    void onAutoCompleteTextChange(MyGUI::EditBox* sender);
    void onAutoCompleteKeyPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, MyGUI::Char ch);
    void onAutoCompleteComboChangePosition(MyGUI::ComboBox* sender, size_t index);
    void onAutoCompleteComboMousePressed(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id);

    size_t findIndexByText(MyGUI::ComboBox* comboBox, const Ogre::String& text);
    void syncComboSelectionFromVariant(MyGUI::ComboBox* comboBox);
    void scrollComboToSelected(MyGUI::ComboBox* comboBox);

protected:
    NOWA::EditorManager* editorManager;
    const std::vector<NOWA::GameObject*> gameObjects;
    NOWA::GameObject* gameObject;
    Ogre::String name;
    MyGUI::VectorWidgetPtr itemsText;
    MyGUI::VectorWidgetPtr itemsEdit;
    int heightCurrent;
    PropertiesPanelInfo* propertiesPanelInfo;
    OpenSaveFileDialogExtended* openSaveFileDialog;
    // AutoComplete support
    NOWA::AutoCompleteSearch autoCompleteSearch;
    bool autoCompleteInternalUpdate;
};

/////////////////////////////////////////////////////////////////////////

class PropertiesPanelGameObject : public PropertiesPanelDynamic
{
public:
    PropertiesPanelGameObject(const std::vector<NOWA::GameObject*>& gameObjects, const Ogre::String& name);

    virtual ~PropertiesPanelGameObject();

    virtual void initialise() override;

    virtual void notifyEditSelectAccept(MyGUI::EditBox* sender) override;
    virtual void buttonHit(MyGUI::Widget* sender) override;
    virtual void notifyComboChangedPosition(MyGUI::ComboBox* sender, size_t index) override;
    virtual void notifyColourAccept(MyGUI::ColourPanel* sender) override;
    virtual void notifyEndDialog(tools::Dialog* sender, bool result) override;
    virtual void notifyScrollChangePosition(MyGUI::ScrollBar* sender, size_t position) override;
    virtual void notifySliderMouseRelease(MyGUI::Widget* sender, int x, int y, MyGUI::MouseButton button) override;
    virtual void notifySetItemBoxData(MyGUI::ItemBox* sender, const Ogre::String& resourceName) override;

    void notifyMouseAddComponentClick(MyGUI::Widget* sender);

private:
    void addComponent(MyGUI::MenuItem* menuItem);
    void setNewAttributeValue(MyGUI::EditBox* sender, NOWA::Variant* attribute);

private:
    MyGUI::Button* listComponentsButton;
    std::vector<MyGUI::PopupMenu*> componentsPopupMenus;
    unsigned short maxNumComponentsForPage;
};

/////////////////////////////////////////////////////////////////////////

class PropertiesPanelComponent : public PropertiesPanelDynamic
{
public:
    PropertiesPanelComponent(const std::vector<NOWA::GameObject*>& gameObjects, const std::vector<NOWA::GameObjectComponent*>& gameObjectComponents, const Ogre::String& name);

    virtual ~PropertiesPanelComponent();

    virtual void initialise() override;

    virtual void notifyEditSelectAccept(MyGUI::EditBox* sender) override;
    virtual void buttonHit(MyGUI::Widget* sender) override;
    virtual void notifyComboChangedPosition(MyGUI::ComboBox* sender, size_t index) override;
    virtual void notifyColourAccept(MyGUI::ColourPanel* sender) override;
    virtual void notifyEndDialog(tools::Dialog* sender, bool result) override;
    virtual void notifyScrollChangePosition(MyGUI::ScrollBar* sender, size_t position) override;
    virtual void notifySliderMouseRelease(MyGUI::Widget* sender, int x, int y, MyGUI::MouseButton button) override;
    virtual void notifySetItemBoxData(MyGUI::ItemBox* sender, const Ogre::String& resourceName) override;

    virtual void notifyExecAction(NOWA::Variant* attribute, const Ogre::String& execId) override;

protected:
    void setNewAttributeValue(MyGUI::EditBox* sender, NOWA::Variant* attribute);

    void onAutoCompleteComboSelectAccept(MyGUI::ComboBox* sender, size_t index) override;

protected:
    std::vector<NOWA::GameObjectComponent*> gameObjectComponents;
    MyGUI::Button* appendComponentButton;
    MyGUI::Button* deleteComponentButton;
    MyGUI::Button* debugDataComponentButton;
    MyGUI::Button* moveUpComponentButton;
    MyGUI::Button* moveDownComponentButton;
};

#endif
