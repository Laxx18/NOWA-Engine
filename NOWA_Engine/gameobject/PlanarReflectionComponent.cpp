#include "NOWAPrecompiled.h"
#include "PlanarReflectionComponent.h"
#include "GameObjectController.h"
#include "PhysicsArtifactComponent.h"
#include "PhysicsComponent.h"
#include "PlaneComponent.h"
#include "WorkspaceComponents.h"
#include "camera/CameraManager.h"
#include "editor/EditorManager.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/ProcessManager.h"
#include "modules/DeployResourceModule.h"
#include "modules/GraphicsModule.h"
#include "modules/WorkspaceModule.h"
#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

#include "Compositor/OgreCompositorManager2.h"
#include "Compositor/OgreCompositorNodeDef.h"
#include "Compositor/OgreCompositorWorkspace.h"
#include "Compositor/OgreCompositorWorkspaceDef.h"
#include "Compositor/OgreCompositorWorkspaceListener.h"
#include "Compositor/Pass/PassScene/OgreCompositorPassSceneDef.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreHlmsUnlitDatablock.h"
#include "OgreTextureGpuManager.h"

#include "RenderQueueEnums.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    // Hooks the mirror into the rendering of its own workspace. That workspace is added in front of all others, so it renders before the main workspace,
    // after the scene graph has been updated for this frame (the active camera already has its interpolated transform).
    class MirrorWorkspaceListener : public Ogre::CompositorWorkspaceListener
    {
    public:
        MirrorWorkspaceListener(PlanarReflectionComponent* planarReflectionComponent) : planarReflectionComponent(planarReflectionComponent)
        {
        }

        virtual ~MirrorWorkspaceListener()
        {
        }

        virtual void workspacePreUpdate(Ogre::CompositorWorkspace* workspace) override
        {
            this->planarReflectionComponent->onMirrorPreUpdate();
        }

        virtual void workspacePosUpdate(Ogre::CompositorWorkspace* workspace) override
        {
            this->planarReflectionComponent->onMirrorPosUpdate();
        }

    private:
        PlanarReflectionComponent* planarReflectionComponent;
    };

    /////////////////////////////////////////////////////////////////////////////////////////

    PlanarReflectionComponent::PlanarReflectionComponent() :
        GameObjectComponent(),
        useAccurateLighting(new Variant(PlanarReflectionComponent::AttrAccurateLighting(), true, this->attributes)),
        imageSize(new Variant(PlanarReflectionComponent::AttrImageSize(), Ogre::Vector2(0.0f, 0.0f), this->attributes)),
        mirrorSize(new Variant(PlanarReflectionComponent::AttrMirrorSize(), Ogre::Vector2(1.0f, 1.0f), this->attributes)),
        datablockName(new Variant(PlanarReflectionComponent::AttrDatablockName(), "", this->attributes)),
        backgroundColor(new Variant(PlanarReflectionComponent::AttrBackgroundColor(), Ogre::Vector3(0.3f, 0.5f, 0.8f), this->attributes)),
        planarReflectionMeshCreated(false),
        mirrorPlaneItem(nullptr),
        mirrorCamera(nullptr),
        mirrorTexture(nullptr),
        mirrorWorkspace(nullptr),
        mirrorWorkspaceListener(nullptr),
        mirrorDatablock(nullptr),
        usePbsMirror(false),
        sourceCamera(nullptr),
        mirrorEnabled(true),
        wasPlaneVisible(true)
    {
        this->useAccurateLighting->setDescription("When true, the lights are culled for the mirror camera too: accurate lighting in the mirror, a little more CPU. "
                                                  "Note: Value change will be applied when scene is loaded next time.");
        this->imageSize->setDescription("Resolution of the mirror texture. 0 0 = size of the render window (sharpest). Smaller is cheaper, e.g. half the window size on the Steam Deck. "
                                        "The mirror is sampled in screen space, so any size fits.");
        this->datablockName->setDescription("Empty: perfect unlit mirror. Name of a pbs datablock (e.g. NOWAGlassRoughness2): a copy of it is used, with the reflection as emissive map. "
                                            "Diffuse color, roughness, roughness map etc. of the datablock lie on top of the reflection (e.g. wet glass). A darker diffuse color shows more of the reflection.");
        this->backgroundColor->setDescription("Clear color of the mirror: what the mirror shows where nothing is in front of it (the sky and background layers are not part of the scene).");

        this->backgroundColor->addUserData(GameObject::AttrActionColorDialog());
    }

    PlanarReflectionComponent::~PlanarReflectionComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanarReflectionComponent] Destructor planar reflection component for game object: " + this->gameObjectPtr->getName());
    }

    bool PlanarReflectionComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AccurateLighting")
        {
            this->useAccurateLighting->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ImageSize")
        {
            this->imageSize->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Older scenes: no longer used, skipped
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Mipmaps")
        {
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MipmapMethodCompute")
        {
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MirrorSize")
        {
            this->mirrorSize->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DatablockName")
        {
            this->datablockName->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Older scenes: no longer used, skipped
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TransformUpdateRateSec")
        {
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BackgroundColor")
        {
            this->backgroundColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr PlanarReflectionComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PlanarReflectionCompPtr clonedCompPtr(boost::make_shared<PlanarReflectionComponent>());

        clonedCompPtr->setUseAccurateLighting(this->useAccurateLighting->getBool());
        clonedCompPtr->setImageSize(this->imageSize->getVector2());
        clonedCompPtr->setMirrorSize(this->mirrorSize->getVector2());
        clonedCompPtr->setDatablockName(this->datablockName->getString());
        clonedCompPtr->setBackgroundColor(this->backgroundColor->getVector3());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool PlanarReflectionComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanarReflectionComponent] Init planar reflection component for game object: " + this->gameObjectPtr->getName());

        if (false == this->planarReflectionMeshCreated)
        {
            this->createPlane();
        }
        this->createMirror();

        return true;
    }

    void PlanarReflectionComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->destroyMirror();

        this->gameObjectPtr->getAttribute(GameObject::AttrUseReflection())->setVisible(true);
        this->gameObjectPtr->getAttribute(GameObject::AttrMeshName())->setVisible(true);
        this->gameObjectPtr->getAttribute(GameObject::AttrScale())->setVisible(true);
    }

    void PlanarReflectionComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (nullptr == this->mirrorWorkspace)
        {
            return;
        }

        // The mirror follows the camera that is rendering now (MainCamera in the editor, the GameCamera in the game).
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        this->sourceCamera.store(camera);

        // An extra scene render per frame: only while the camera is near enough and the mirror is visible
        bool enable = nullptr != camera && true == this->gameObjectPtr->isVisible();
        if (true == enable)
        {
            const Ogre::Real renderDistance = static_cast<Ogre::Real>(this->gameObjectPtr->getRenderDistance());
            if (renderDistance > 0.0f && camera->getDerivedPosition().squaredDistance(this->gameObjectPtr->getPosition()) > renderDistance * renderDistance)
            {
                enable = false;
            }
        }

        if (enable != this->mirrorEnabled)
        {
            this->mirrorEnabled = enable;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, enable]()
            {
                if (nullptr != this->mirrorWorkspace)
                {
                    this->mirrorWorkspace->setEnabled(enable);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanarReflectionComponent::update setEnabled");
        }
    }

    void PlanarReflectionComponent::createPlane(void)
    {
        if (nullptr != this->gameObjectPtr && (false == this->planarReflectionMeshCreated || nullptr == this->mirrorPlaneItem))
        {
            this->gameObjectPtr->setUseReflection(false);
            this->gameObjectPtr->getAttribute(GameObject::AttrUseReflection())->setVisible(false);
            this->gameObjectPtr->getAttribute(GameObject::AttrMeshName())->setVisible(false);
            this->gameObjectPtr->getAttribute(GameObject::AttrScale())->setVisible(false);

            // The mirror datablock belongs to the item, that is replaced now
            this->destroyMirror();

            // Create new mirror plane
            Ogre::String meshName = this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_PlaneMirrorUnlit";

            // Do not scale twice!
            Ogre::Vector2 planeScale = Ogre::Vector2::UNIT_SCALE;
            if (1.0f == this->gameObjectPtr->getSceneNode()->getScale().x)
            {
                planeScale = this->mirrorSize->getVector2().x;
            }
            if (1.0f == this->gameObjectPtr->getSceneNode()->getScale().y)
            {
                planeScale = this->mirrorSize->getVector2().y;
            }

            Ogre::ResourcePtr resourceV1 = Ogre::v1::MeshManager::getSingletonPtr()->getResourceByName(meshName);
            // Destroy a potential plane v1, because an error occurs (plane with name ... already exists)
            if (nullptr != resourceV1)
            {
                Ogre::v1::MeshManager::getSingletonPtr()->destroyResourcePool(meshName);
                Ogre::v1::MeshManager::getSingletonPtr()->remove(resourceV1->getHandle());
            }

            // Destroy a potential plane v2, because an error occurs (plane with name ... already exists)
            Ogre::ResourcePtr resourceV2 = Ogre::MeshManager::getSingletonPtr()->getResourceByName(meshName);
            if (nullptr != resourceV2)
            {
                Ogre::MeshManager::getSingletonPtr()->destroyResourcePool(meshName);
                Ogre::MeshManager::getSingletonPtr()->remove(resourceV2->getHandle());
            }

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, meshName, planeScale]()
            {
                Ogre::v1::MeshPtr planeMeshV1 = Ogre::v1::MeshManager::getSingleton().createPlane(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, Ogre::Plane(Ogre::Vector3::UNIT_Z, 0.0f), planeScale.x, planeScale.y, 1, 1, true, 1,
                    1.0f, 1.0f, Ogre::Vector3::UNIT_Y, Ogre::v1::HardwareBuffer::HBU_STATIC, Ogre::v1::HardwareBuffer::HBU_STATIC);

                Ogre::MeshPtr planeMesh = Ogre::MeshManager::getSingleton().createByImportingV1(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, planeMeshV1.get(), true, true, true);

                // Later: Make scene node and entity static!
                this->mirrorPlaneItem = this->gameObjectPtr->getSceneManager()->createItem(planeMesh, Ogre::SCENE_DYNAMIC);

                this->gameObjectPtr->setDynamic(true);
                this->mirrorPlaneItem->setCastShadows(this->gameObjectPtr->getCastShadows());
                this->gameObjectPtr->getSceneNode()->attachObject(this->mirrorPlaneItem);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanarReflectionComponent::createPlane");

            // Set the here newly created entity for this game object
            this->gameObjectPtr->init(this->mirrorPlaneItem);

            // Get the used data block name 0
            /*Ogre::String dataBlock = this->gameObjectPtr->getAttribute(GameObject::AttrDataBlock() + "0")->getString();
            if ("Missing" != dataBlock)
                this->mirrorPlaneItem->setDatablock(dataBlock);*/

            this->mirrorPlaneItem->setName(this->gameObjectPtr->getName() + "mesh");

            this->mirrorPlaneItem->setVisible(this->gameObjectPtr->isVisible());

            // Check if a physics artifact component does exist for this game object and recreate the collision shape when the plane has changed
            auto physicsArtifactComponent = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsArtifactComponent>());
            if (nullptr != physicsArtifactComponent)
            {
                // Attention: what is with joints in post init, is it required to recreate also the joints, if the collision does change for the physics body??????????
                if (nullptr != physicsArtifactComponent->getBody())
                {
                    physicsArtifactComponent->reCreateCollision();
                }
                else
                {
                    physicsArtifactComponent->createStaticBody();
                }
            }

            // - 1 else other v2 items will not by visible
            this->gameObjectPtr->setRenderQueueIndex(NOWA::RENDER_QUEUE_V2_MESH - 1);

            // Register after the component has been created
            AppStateManager::getSingletonPtr()->getGameObjectController()->registerGameObject(gameObjectPtr);

            this->gameObjectPtr->getSceneNode()->setScale(Ogre::Vector3(this->mirrorSize->getVector2().x, this->mirrorSize->getVector2().y, 1.0f));
            // If there is a physics component, it needs to be scaled too
            auto physicsCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponent<PhysicsComponent>());
            if (nullptr != physicsCompPtr)
            {
                physicsCompPtr->setScale(this->gameObjectPtr->getSceneNode()->getScale());
            }

            this->planarReflectionMeshCreated = true;
        }
    }

    void PlanarReflectionComponent::createMirror(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        this->destroyMirror();

        Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr == item)
        {
            return;
        }

        // The camera the mirror follows. update() only runs while simulating, so set it here too: in the editor and after each camera switch
        // (the workspace is recreated then and calls connectToPlanarReflections) the mirror follows the right camera.
        this->sourceCamera.store(AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera());

        // With HDR the lit scene has values far above 1, only the tone mapping of the main workspace brings them down. The mirror must keep them.
        Ogre::PixelFormatGpu pixelFormat = Ogre::PFG_RGBA8_UNORM_SRGB;
        WorkspaceBaseComponent* workspaceBaseComponent = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getPrimaryWorkspaceComponent();
        if (nullptr != workspaceBaseComponent && true == workspaceBaseComponent->getUseHdr())
        {
            pixelFormat = Ogre::PFG_RGBA16_FLOAT;
        }

        const Ogre::String idString = Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        this->mirrorNodeName = "NOWAMirrorNode_" + idString;
        this->mirrorWorkspaceName = "NOWAMirrorWorkspace_" + idString;
        this->mirrorDatablockName = "NOWAMirror_" + idString;

        const bool accurateLighting = this->useAccurateLighting->getBool();
        const Ogre::Vector2 imageSize = this->imageSize->getVector2();
        const Ogre::Vector3 color = this->backgroundColor->getVector3();

        // Pbs mirror: the texture covers the mirror rectangle, so it gets the aspect ratio of the mirror
        const Ogre::Vector3 mirrorWorldSize = item->getLocalAabb().getSize() * this->gameObjectPtr->getSceneNode()->getScale();
        const Ogre::Real mirrorAspect = (mirrorWorldSize.y > 0.0f) ? (mirrorWorldSize.x / mirrorWorldSize.y) : 1.0f;

        Ogre::HlmsPbsDatablock* sourcePbsDatablock = nullptr;
        const Ogre::String sourceDatablockName = this->datablockName->getString();
        if (false == sourceDatablockName.empty())
        {
            sourcePbsDatablock = dynamic_cast<Ogre::HlmsPbsDatablock*>(Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(sourceDatablockName));
            if (nullptr == sourcePbsDatablock)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[PlanarReflectionComponent] Datablock: '" + sourceDatablockName + "' does not exist or is no pbs datablock, the unlit mirror is used. Affected game object: " + this->gameObjectPtr->getName());
            }
        }
        this->usePbsMirror = nullptr != sourcePbsDatablock;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, item, pixelFormat, idString, accurateLighting, imageSize, color, mirrorAspect, sourcePbsDatablock]()
        {
            Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
            Ogre::CompositorManager2* compositorManager = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getCompositorManager();
            Ogre::TextureGpuManager* textureGpuManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();

            // 1. The mirror camera. Its transform and projection are taken over from the active camera each frame, see onMirrorPreUpdate.
            this->mirrorCamera = sceneManager->createCamera("NOWAMirrorCamera_" + idString, accurateLighting);
            this->mirrorCamera->setAutoAspectRatio(false);

            // 2. The texture
            unsigned int width = static_cast<unsigned int>(imageSize.x);
            unsigned int height = static_cast<unsigned int>(imageSize.y);
            if (0 == width || 0 == height)
            {
                Ogre::TextureGpu* windowTexture = Core::getSingletonPtr()->getOgreRenderWindow()->getTexture();
                width = windowTexture->getWidth();
                height = windowTexture->getHeight();
                if (nullptr != sourcePbsDatablock)
                {
                    // The mirror is never bigger than the window on screen: window height as height, width by the aspect ratio of the mirror
                    width = std::max(1u, static_cast<unsigned int>(static_cast<Ogre::Real>(height) * mirrorAspect));
                }
            }

            this->mirrorTexture = textureGpuManager->createTexture("NOWAMirrorTexture_" + idString, Ogre::GpuPageOutStrategy::Discard, Ogre::TextureFlags::RenderToTexture, Ogre::TextureTypes::Type2D);
            this->mirrorTexture->setResolution(width, height);
            this->mirrorTexture->setPixelFormat(pixelFormat);
            this->mirrorTexture->setNumMipmaps(1u);
            this->mirrorTexture->_transitionTo(Ogre::GpuResidency::Resident, (Ogre::uint8*)nullptr);

            // 3. The workspace: clear and render the scene. No shadow node: the mirror shows the scene without shadows, which saves the shadow maps.
            if (false == compositorManager->hasNodeDefinition(this->mirrorNodeName))
            {
                Ogre::CompositorNodeDef* nodeDef = compositorManager->addNodeDefinition(this->mirrorNodeName);
                nodeDef->addTextureSourceName("rt0", 0, Ogre::TextureDefinitionBase::TEXTURE_INPUT);
                nodeDef->setNumTargetPass(1);

                Ogre::CompositorTargetDef* targetDef = nodeDef->addTargetPass("rt0");
                targetDef->setNumPasses(1);

                Ogre::CompositorPassSceneDef* passScene = static_cast<Ogre::CompositorPassSceneDef*>(targetDef->addPass(Ogre::PASS_SCENE));
                passScene->setAllLoadActions(Ogre::LoadAction::Clear);
                passScene->mClearColour[0] = Ogre::ColourValue(color.x, color.y, color.z, 1.0f);
                passScene->setAllStoreActions(Ogre::StoreAction::DontCare);
                passScene->mStoreActionColour[0] = Ogre::StoreAction::Store;
                passScene->mIncludeOverlays = false;
                // Everything except the gizmo and what comes after it
                passScene->mFirstRQ = 0;
                passScene->mLastRQ = NOWA::RENDER_QUEUE_GIZMO;
                passScene->mProfilingId = "NOWA_Mirror_Pass_Scene";
            }

            if (false == compositorManager->hasWorkspaceDefinition(this->mirrorWorkspaceName))
            {
                Ogre::CompositorWorkspaceDef* workspaceDef = compositorManager->addWorkspaceDefinition(this->mirrorWorkspaceName);
                workspaceDef->connectExternal(0, this->mirrorNodeName, 0);
            }

            // Position 0: in front of the main workspace, so the main workspace samples the reflection of this very frame
            this->mirrorWorkspace = compositorManager->addWorkspace(sceneManager, this->mirrorTexture, this->mirrorCamera, this->mirrorWorkspaceName, true, 0);
            this->mirrorWorkspaceListener = new MirrorWorkspaceListener(this);
            this->mirrorWorkspace->addListener(this->mirrorWorkspaceListener);

            // 4. The datablock
            Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();
            Ogre::HlmsDatablock* existingDatablock = hlmsManager->getDatablockNoDefault(this->mirrorDatablockName);
            if (nullptr != existingDatablock)
            {
                existingDatablock->getCreator()->destroyDatablock(existingDatablock->getName());
            }

            if (nullptr != sourcePbsDatablock)
            {
                // Pbs: a copy of the datablock, so that other objects with that datablock are not touched. The reflection is the emissive map:
                // it fits the uv of the plane, see updatePbsMirrorCamera. Lighting, roughness etc. of the datablock lie on top.
                Ogre::HlmsPbsDatablock* pbsDatablock = static_cast<Ogre::HlmsPbsDatablock*>(sourcePbsDatablock->clone(this->mirrorDatablockName));
                pbsDatablock->setTexture(Ogre::PBSM_EMISSIVE, this->mirrorTexture);
                this->mirrorDatablock = pbsDatablock;
            }
            else
            {
                // Unlit: samples the texture in screen space (gl_FragCoord / window size)
                Ogre::Hlms* hlmsUnlit = hlmsManager->getHlms(Ogre::HLMS_UNLIT);
                Ogre::HlmsMacroblock macroblock;
                Ogre::HlmsBlendblock blendblock;
                Ogre::HlmsUnlitDatablock* unlitDatablock = static_cast<Ogre::HlmsUnlitDatablock*>(hlmsUnlit->createDatablock(this->mirrorDatablockName, this->mirrorDatablockName, macroblock, blendblock, Ogre::HlmsParamVec()));
                unlitDatablock->setTexture(0, this->mirrorTexture);
                unlitDatablock->setEnablePlanarReflection(0, true);
                this->mirrorDatablock = unlitDatablock;
            }

            item->setDatablock(this->mirrorDatablock);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanarReflectionComponent::createMirror");

        this->mirrorEnabled = true;
    }

    void PlanarReflectionComponent::destroyMirror(void)
    {
        if (nullptr == this->mirrorWorkspace && nullptr == this->mirrorDatablock && nullptr == this->mirrorTexture && nullptr == this->mirrorCamera)
        {
            return;
        }

        this->sourceCamera.store(nullptr);

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            Ogre::CompositorManager2* compositorManager = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getCompositorManager();

            if (nullptr != this->mirrorWorkspace)
            {
                this->mirrorWorkspace->removeListener(this->mirrorWorkspaceListener);
                compositorManager->removeWorkspace(this->mirrorWorkspace);
                this->mirrorWorkspace = nullptr;
            }
            if (nullptr != this->mirrorWorkspaceListener)
            {
                delete this->mirrorWorkspaceListener;
                this->mirrorWorkspaceListener = nullptr;
            }
            if (true == compositorManager->hasWorkspaceDefinition(this->mirrorWorkspaceName))
            {
                compositorManager->removeWorkspaceDefinition(this->mirrorWorkspaceName);
            }
            if (true == compositorManager->hasNodeDefinition(this->mirrorNodeName))
            {
                compositorManager->removeNodeDefinition(this->mirrorNodeName);
            }

            if (nullptr != this->mirrorDatablock)
            {
                // The plane must not keep the datablock that is destroyed now
                Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
                if (nullptr != item)
                {
                    for (size_t i = 0; i < item->getNumSubItems(); i++)
                    {
                        if (item->getSubItem(i)->getDatablock() == this->mirrorDatablock)
                        {
                            item->getSubItem(i)->setDatablock(Ogre::Root::getSingletonPtr()->getHlmsManager()->getHlms(Ogre::HLMS_UNLIT)->getDefaultDatablock());
                        }
                    }
                }
                this->mirrorDatablock->getCreator()->destroyDatablock(this->mirrorDatablock->getName());
                this->mirrorDatablock = nullptr;
            }

            if (nullptr != this->mirrorCamera)
            {
                this->gameObjectPtr->getSceneManager()->destroyCamera(this->mirrorCamera);
                this->mirrorCamera = nullptr;
            }

            if (nullptr != this->mirrorTexture)
            {
                Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager()->destroyTexture(this->mirrorTexture);
                this->mirrorTexture = nullptr;
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanarReflectionComponent::destroyMirror");
    }

    void PlanarReflectionComponent::onMirrorPreUpdate(void)
    {
        // Render thread
        Ogre::Camera* camera = this->sourceCamera.load();
        Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr == camera || nullptr == this->mirrorCamera || nullptr == item)
        {
            return;
        }

        if (true == this->usePbsMirror)
        {
            this->updatePbsMirrorCamera(camera);

            // The mirror must not render itself into its own texture
            this->wasPlaneVisible = item->getVisible();
            item->setVisible(false);
            return;
        }

        // The same view as the active camera ...
        this->mirrorCamera->setPosition(camera->getDerivedPosition());
        this->mirrorCamera->setOrientation(camera->getDerivedOrientation());
        this->mirrorCamera->setNearClipDistance(camera->getNearClipDistance());
        this->mirrorCamera->setFarClipDistance(camera->getFarClipDistance());
        this->mirrorCamera->setAspectRatio(camera->getAspectRatio());
        this->mirrorCamera->setFOVy(camera->getFOVy());
        this->mirrorCamera->setProjectionType(camera->getProjectionType());
        this->mirrorCamera->setOrthoWindowHeight(camera->getOrthoWindowHeight());

        // FollowCamera2D blends perspective and orthographic with a custom projection matrix at the level edges
        if (true == camera->isCustomProjectionMatrixEnabled())
        {
            this->mirrorCamera->setCustomProjectionMatrix(true, camera->getProjectionMatrix());
        }
        else
        {
            this->mirrorCamera->setCustomProjectionMatrix(false);
        }

        if (true == camera->getFrustumExtentsManuallySet())
        {
            Ogre::Real left, right, top, bottom;
            camera->getFrustumExtents(left, right, top, bottom);
            this->mirrorCamera->setFrustumExtents(left, right, top, bottom, Ogre::FET_PROJ_PLANE_POS);
        }
        else
        {
            this->mirrorCamera->resetFrustumExtents();
        }

        // ... reflected at the mirror plane. The plane mesh faces +Z of the game object. Hlms clips everything behind the plane for a reflected camera.
        Ogre::SceneNode* sceneNode = this->gameObjectPtr->getSceneNode();
        const Ogre::Vector3 normal = sceneNode->_getDerivedOrientation() * Ogre::Vector3::UNIT_Z;
        this->mirrorCamera->enableReflection(Ogre::Plane(normal, sceneNode->_getDerivedPosition()));

        // The mirror must not render itself into its own texture
        this->wasPlaneVisible = item->getVisible();
        item->setVisible(false);
    }

    void PlanarReflectionComponent::updatePbsMirrorCamera(Ogre::Camera* camera)
    {
        // Render thread
        Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        Ogre::SceneNode* sceneNode = this->gameObjectPtr->getSceneNode();

        const Ogre::Vector3 planePosition = sceneNode->_getDerivedPosition();
        const Ogre::Quaternion planeOrientation = sceneNode->_getDerivedOrientation();
        const Ogre::Vector3 normal = planeOrientation * Ogre::Vector3::UNIT_Z;
        const Ogre::Vector3 eyePosition = camera->getDerivedPosition();

        // Distance of the eye to the mirror plane. Behind the mirror nothing is to be seen, the last image stays.
        const Ogre::Real distance = normal.dotProduct(eyePosition - planePosition);
        if (distance < 0.001f)
        {
            return;
        }

        // The mirror camera sits at the eye and looks perpendicular onto the mirror: its axes are the axes of the plane (camera looks along -z = into the mirror).
        // The frustum goes exactly through the corners of the mirror rectangle, the near plane is the mirror plane. So the image fills the plane uv:
        // u = 0 at local -x (left), v = 0 at local +y (top), like the plane mesh. Reflected, the image is what the eye sees in the mirror.
        this->mirrorCamera->setPosition(eyePosition);
        this->mirrorCamera->setOrientation(planeOrientation);
        this->mirrorCamera->setProjectionType(Ogre::PT_PERSPECTIVE);
        this->mirrorCamera->setCustomProjectionMatrix(false);
        this->mirrorCamera->setNearClipDistance(distance);
        this->mirrorCamera->setFarClipDistance(camera->getFarClipDistance());

        const Ogre::Aabb localAabb = item->getLocalAabb();
        const Ogre::Matrix4 fullTransform = sceneNode->_getFullTransform();
        const Ogre::Quaternion inverseOrientation = planeOrientation.Inverse();

        Ogre::Real left = std::numeric_limits<Ogre::Real>::max();
        Ogre::Real right = -std::numeric_limits<Ogre::Real>::max();
        Ogre::Real bottom = std::numeric_limits<Ogre::Real>::max();
        Ogre::Real top = -std::numeric_limits<Ogre::Real>::max();

        for (int i = 0; i < 4; i++)
        {
            const Ogre::Vector3 localCorner(localAabb.mCenter.x + ((i & 1) ? localAabb.mHalfSize.x : -localAabb.mHalfSize.x), localAabb.mCenter.y + ((i & 2) ? localAabb.mHalfSize.y : -localAabb.mHalfSize.y), 0.0f);

            // Corner in the view space of the mirror camera (the corners lie on the plane, the reflection does not move them)
            const Ogre::Vector3 viewCorner = inverseOrientation * ((fullTransform * localCorner) - eyePosition);

            // Tangent of the angles: x and y on the near plane, which is at the distance
            left = std::min(left, viewCorner.x / distance);
            right = std::max(right, viewCorner.x / distance);
            bottom = std::min(bottom, viewCorner.y / distance);
            top = std::max(top, viewCorner.y / distance);
        }

        this->mirrorCamera->setFrustumExtents(left, right, top, bottom, Ogre::FET_TAN_HALF_ANGLES);

        this->mirrorCamera->enableReflection(Ogre::Plane(normal, planePosition));
    }

    void PlanarReflectionComponent::onMirrorPosUpdate(void)
    {
        // Render thread
        Ogre::Item* item = this->gameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr != item)
        {
            item->setVisible(this->wasPlaneVisible);
        }
    }

    void PlanarReflectionComponent::connectToPlanarReflections(void)
    {
        // The workspace has been (re)created: HDR may have been switched, the texture format follows it
        this->createMirror();
    }

    void PlanarReflectionComponent::disconnectFromPlanarReflections(Ogre::PlanarReflections* planarReflections)
    {
    }

    void PlanarReflectionComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (PlanarReflectionComponent::AttrAccurateLighting() == attribute->getName())
        {
            this->setUseAccurateLighting(attribute->getBool());
        }
        else if (PlanarReflectionComponent::AttrImageSize() == attribute->getName())
        {
            this->setImageSize(attribute->getVector2());
        }
        else if (PlanarReflectionComponent::AttrMirrorSize() == attribute->getName())
        {
            this->setMirrorSize(attribute->getVector2());
        }
        else if (PlanarReflectionComponent::AttrDatablockName() == attribute->getName())
        {
            this->setDatablockName(attribute->getString());
        }
        else if (PlanarReflectionComponent::AttrBackgroundColor() == attribute->getName())
        {
            this->setBackgroundColor(attribute->getVector3());
        }
    }

    void PlanarReflectionComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AccurateLighting"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useAccurateLighting->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ImageSize"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->imageSize->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MirrorSize"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->mirrorSize->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DatablockName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->datablockName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BackgroundColor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->backgroundColor->getVector3())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String PlanarReflectionComponent::getClassName(void) const
    {
        return "PlanarReflectionComponent";
    }

    Ogre::String PlanarReflectionComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void PlanarReflectionComponent::setUseAccurateLighting(bool accurateLighting)
    {
        this->useAccurateLighting->setValue(accurateLighting);
    }

    bool PlanarReflectionComponent::getUseAccurateLighting(void) const
    {
        return this->useAccurateLighting->getBool();
    }

    void PlanarReflectionComponent::setImageSize(const Ogre::Vector2& imageSize)
    {
        this->imageSize->setValue(imageSize);
        if (nullptr != this->mirrorWorkspace)
        {
            this->createMirror();
        }
    }

    Ogre::Vector2 PlanarReflectionComponent::getImageSize(void) const
    {
        return this->imageSize->getVector2();
    }

    void PlanarReflectionComponent::setMirrorSize(const Ogre::Vector2& mirrorSize)
    {
        this->mirrorSize->setValue(mirrorSize);
        if (nullptr != this->gameObjectPtr)
        {
            this->gameObjectPtr->getSceneNode()->setScale(Ogre::Vector3(this->mirrorSize->getVector2().x, this->mirrorSize->getVector2().y, 1.0f));
            // If there is a physics component, it needs to be scaled too
            auto physicsCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponent<PhysicsComponent>());
            if (nullptr != physicsCompPtr)
            {
                physicsCompPtr->setScale(this->gameObjectPtr->getSceneNode()->getScale());
            }
        }
    }

    Ogre::Vector2 PlanarReflectionComponent::getMirrorSize(void) const
    {
        return this->mirrorSize->getVector2();
    }

    void PlanarReflectionComponent::setDatablockName(const Ogre::String& datablockName)
    {
        this->datablockName->setValue(datablockName);
        if (nullptr != this->mirrorWorkspace)
        {
            this->createMirror();
        }
    }

    Ogre::String PlanarReflectionComponent::getDatablockName(void) const
    {
        return this->datablockName->getString();
    }

    void PlanarReflectionComponent::setBackgroundColor(const Ogre::Vector3& backgroundColor)
    {
        this->backgroundColor->setValue(backgroundColor);
        // The clear color is part of the node definition
        if (nullptr != this->mirrorWorkspace)
        {
            this->createMirror();
        }
    }

    Ogre::Vector3 PlanarReflectionComponent::getBackgroundColor(void) const
    {
        return this->backgroundColor->getVector3();
    }

}; // namespace end
