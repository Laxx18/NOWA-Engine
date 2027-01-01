#include "NOWAPrecompiled.h"
#include "WorkspaceComponents.h"
#include "CameraComponent.h"
#include "Compositor/Pass/PassMipmap/OgreCompositorPassMipmapDef.h"
#include "Compositor/Pass/PassQuad/OgreCompositorPassQuad.h"
#include "Compositor/Pass/PassQuad/OgreCompositorPassQuadDef.h"
#include "Compositor/Pass/PassScene/OgreCompositorPassScene.h"
#include "CompositorEffectComponents.h"
#include "Cubemaps/OgreParallaxCorrectedCubemapAuto.h"
#include "DatablockPbsComponent.h"
#include "GameObjectController.h"
#include "LightDirectionalComponent.h"
#include "Modules/WorkspaceModule.h"
#include "OceanComponent.h"
#include "OgreBitwise.h"
#include "OgreFrameListener.h"
#include "OgreHlmsListener.h"
#include "PlanarReflectionComponent.h"
#include "ReflectionCameraComponent.h"
#include "camera/BaseCamera.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

#include "Compositor/OgreCompositorShadowNodeDef.h"
#include "Compositor/OgreCompositorWorkspaceListener.h"
#include "Compositor/Pass/PassIblSpecular/OgreCompositorPassIblSpecularDef.h"

#include "TerraShadowMapper.h"
#include "ocean/OgreHlmsOcean.h"

#include "OgreImage2.h"
#include "OgreMaterialManager.h"
#include "OgrePass.h"
#include "OgrePixelFormatGpuUtils.h"
#include "OgreTechnique.h"
#include "OgreTextureGpuManager.h"
#include "RenderQueueEnums.h"
#include <functional>

#include "modules/LuaScriptApi.h"

// #define GPU_PARTICLES

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    class HlmsDebugLogListener : public Ogre::HlmsListener
    {
    public:
        void propertiesMergedPreGenerationStep(const Ogre::String& shaderProfile, const Ogre::HlmsCache& passCache, const Ogre::HlmsPropertyVec& renderableCacheProperties, const Ogre::PiecesMap renderableCachePieces[Ogre::NumShaderTypes],
            const Ogre::HlmsPropertyVec& properties, const Ogre::QueuedRenderable& queuedRenderable)
        {
            std::stringstream ss;
            ss << "\n";
            ss << "shaderProfile: " << shaderProfile << "\n";
            ss << "renderableCacheProperties:\n";
            for (const auto& p : renderableCacheProperties)
            {
                std::string key = p.keyName.getFriendlyText();
                ss << key << "=" << p.value << " ";
            }
            ss << "\n";
            ss << "properties:\n";
            for (const auto& p : properties)
            {
                std::string key = p.keyName.getFriendlyText();
                ss << key << "=" << p.value << " ";
            }
            ss << "\n";
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceBaseComponent] Hlms Debug Log: " + ss.str());
        }
    };

    ////////////////////////////////////////////////////////////////////////////////////////////////////

    class PlanarReflectionsWorkspaceListener : public Ogre::CompositorWorkspaceListener
    {
    public:
        PlanarReflectionsWorkspaceListener(Ogre::PlanarReflections* planarReflections) : planarReflections(planarReflections)
        {
        }

        virtual ~PlanarReflectionsWorkspaceListener()
        {
            Ogre::String id = "PlanarReflectionsWorkspaceListener_ParticleFxModule::workspacePreUpdate";
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);
        }

        virtual void workspacePreUpdate(Ogre::CompositorWorkspace* workspace)
        {
            auto closureFunction = [this](Ogre::Real renderDt)
            {
                this->planarReflections->beginFrame();
            };
            Ogre::String id = "PlanarReflectionsWorkspaceListener_ParticleFxModule::workspacePreUpdate";
            NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
        }

        virtual void passEarlyPreExecute(Ogre::CompositorPass* pass)
        {
            // Ignore non-scene passes
            if (pass->getType() != Ogre::PASS_SCENE)
            {
                return;
            }

            assert(dynamic_cast<const Ogre::CompositorPassSceneDef*>(pass->getDefinition()));

            const Ogre::CompositorPassSceneDef* passDef = static_cast<const Ogre::CompositorPassSceneDef*>(pass->getDefinition());

            // Ignore scene passes that belong to a shadow node.
            if (passDef->mShadowNodeRecalculation == Ogre::SHADOW_NODE_CASTER_PASS)
            {
                return;
            }

            // Ignore scene passes we haven't specifically tagged to receive reflections
            if (passDef->mIdentifier != 25001)
            {
                return;
            }

            // No mirror registered yet: no update, else the camera matches and HlmsPbs would use the planar reflections without any actor slot
            if (0 == this->planarReflections->getMaxActiveActors())
            {
                return;
            }

            Ogre::CompositorPassScene* passScene = static_cast<Ogre::CompositorPassScene*>(pass);
            Ogre::Camera* camera = passScene->getCamera();

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, camera, pass]()
            {
                // Note: The Aspect Ratio must match that of the camera we're reflecting.
                this->planarReflections->update(camera, camera->getAutoAspectRatio() ? pass->getViewportAspectRatio(0u) : camera->getAspectRatio());
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanarReflectionsWorkspaceListener::passEarlyPreExecute");
        }

    private:
        Ogre::PlanarReflections* planarReflections;
    };

    /////////////////////////////////////////////////////////////////////////////////////////

    WorkspaceBaseComponent::WorkspaceBaseComponent() :
        GameObjectComponent(),
        backgroundColor(new Variant(WorkspaceBaseComponent::AttrBackgroundColor(), Ogre::Vector3(0.0f, 0.0f, 0.0f), this->attributes)),
        viewportRect(new Variant(WorkspaceBaseComponent::AttrViewportRect(), Ogre::Vector4(0.0f, 0.0f, 1.0f, 1.0f), this->attributes)),
        superSampling(new Variant(WorkspaceBaseComponent::AttrSuperSampling(), Ogre::Real(1.0f), this->attributes)),
        useHdr(false),
        useReflection(new Variant(WorkspaceBaseComponent::AttrUseReflection(), false, this->attributes)),
        reflectionCameraGameObjectId(new Variant(WorkspaceBaseComponent::AttrReflectionCameraGameObjectId(), static_cast<unsigned long>(0), this->attributes, true)),
        usePlanarReflection(new Variant(WorkspaceBaseComponent::AttrUsePlanarReflection(), false, this->attributes)),
        useSSAO(false),
        useDistortion(new Variant(WorkspaceBaseComponent::AttrUseDistortion(), false, this->attributes)),
        useWaterVolume(new Variant(WorkspaceBaseComponent::AttrUseWaterVolume(), false, this->attributes)),
        useCustomVolume(new Variant(WorkspaceBaseComponent::AttrUseCustomVolume(), false, this->attributes)),
        useMSAA(new Variant(WorkspaceBaseComponent::AttrUseMSAA(), false, this->attributes)),
        usePCC(new Variant(WorkspaceBaseComponent::AttrUsePCC(), false, this->attributes)),
        shadowGlobalBias(new Variant(WorkspaceBaseComponent::AttrShadowGlobalBias(), Ogre::Real(1.0f), this->attributes)),
        shadowGlobalNormalOffset(new Variant(WorkspaceBaseComponent::AttrShadowGlobalNormalOffset(), Ogre::Real(90.0f), this->attributes)),
        shadowPSSMLambda(new Variant(WorkspaceBaseComponent::AttrShadowPSSMLambda(), Ogre::Real(0.95f), this->attributes)),
        shadowSplitBlend(new Variant(WorkspaceBaseComponent::AttrShadowSplitBlend(), Ogre::Real(0.025f), this->attributes)),
        shadowSplitFade(new Variant(WorkspaceBaseComponent::AttrShadowSplitFade(), Ogre::Real(0.313f), this->attributes)),
        shadowSplitPadding(new Variant(WorkspaceBaseComponent::AttrShadowSplitPadding(), Ogre::Real(1.0f), this->attributes)),
        autoShadowDistance(new Variant(WorkspaceBaseComponent::AttrAutoShadowDistance(), false, this->attributes)),
        shadowStableSplits(new Variant(WorkspaceBaseComponent::AttrShadowStableSplits(), static_cast<unsigned int>(0), this->attributes)),
        cameraComponent(nullptr),
        oceanComponent(nullptr),
        workspace(nullptr),
        msaaLevel(1),
        oldBackgroundColor(backgroundColor->getVector3()),
        hlms(nullptr),
        pbs(nullptr),
        unlit(nullptr),
        hlmsManager(nullptr),
        compositorManager(nullptr),
        workspaceCubemap(nullptr),
        cubemapTexture(nullptr),
        canUseReflection(false),
        planarReflections(nullptr),
        planarReflectionsWorkspaceListener(nullptr),
        useTerra(false),
        terra(nullptr),
        useOcean(false),
        canUseOcean(false),
        oceanUnderwaterActive(false),
        hlmsListener(nullptr),
        hlmsWind(nullptr),
        involvedInSplitScreen(false),
        parallaxCorrectedCubemap(nullptr),
        workspacePccProbes(nullptr),
        externalChannelConnected(false),
        autoShadowMaxDistance(0.0f),
        autoShadowClosureRegistered(false)
    {
        this->autoShadowDistance->setDescription("Calculates the shadow far distance every frame: the distance along the view direction to the farthest point of the scene bounds, "
                                                 "plus 10 percent, never more than the shadow far distance of the scene. The shadow maps only cover what is visible, "
                                                 "so the same bias values (Shadow Global Bias, Shadow Global Normal Offset) fit every scene.");
        this->shadowStableSplits->setConstraints(0, 3);
        this->shadowStableSplits->setDescription("Number of PSSM splits (from the nearest one on) with stable shadow cameras: a sphere around the camera, snapped to whole "
                                                 "shadow texels. Turning the camera does not change the shadows anymore, no shimmering. Costs some resolution. "
                                                 "Use 3 for free 3D cameras (e.g. on planets), 0 for the fixed 2.5D camera.");
        this->backgroundColor->addUserData(GameObject::AttrActionColorDialog());
        this->superSampling->setDescription("Sets the supersampling for whole scene texture rendering. E.g. a value of 0.25 will pixelize the scene for retro Game experience.");
        this->useReflection
            ->setDescription("Activates reflection, which is rendered by a dynamic cubemap. This component works in conjunction with a ReflectionCameraComponent. Attention: Activating this mode decreases the application's performance considerably!");
        this->usePlanarReflection->setDescription("Activates planar reflection, which is used for mirror planes in conjunction with a PlanarReflectionComponent.");
        this->useDistortion->setDescription("Activates distortion. Distortion setup can be used to create blastwave effects, mix with fire particle effects "
                                            "to get heat distortion etc. This component works in conjunction with a DistortionComponent.");
        this->useWaterVolume->setDescription("Activates water volumes: regions (e.g. a scaled box) in which everything behind/inside is distorted, fogged and tinted like "
                                             "being under water, with an animated waterline. Independent from the ocean underwater effect. "
                                             "This component works in conjunction with a WaterVolumeComponent.");
        this->useCustomVolume->setDescription("Activates custom volumes: regions (e.g. a scaled sphere) in which everything behind/inside is tinted, distorted by "
                                              "waves and gets a glowing rim. Few values, meant to be driven at runtime, e.g. by a music spectrum via lua. "
                                              "This component works in conjunction with a CustomVolumeComponent.");
        this->referenceId->setVisible(false);
        this->reflectionCameraGameObjectId->setVisible(false);

        this->useMSAA->setDescription("Sets whether to use MSAA (Enhanced Subpixel Morphological Antialiasing). It can also only be used if the ogre.cfg configured anti aliasing level is higher as 1.");

        this->useReflection->addUserData(GameObject::AttrActionNeedRefresh());

        this->usePCC->setDescription("Enable Parallax Corrected Cubemap (PCC) system for automatic reflection probe placement. "
                                     "This provides better quality reflections in interior spaces. "
                                     "Cannot be used with manual reflection cameras.");
        this->usePCC->setReadOnly(true);
        // this->usePCC->addUserData(GameObject::AttrActionNeedRefresh());
    }

    WorkspaceBaseComponent::~WorkspaceBaseComponent()
    {
        if (true == this->autoShadowClosureRegistered)
        {
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->gameObjectPtr->getName() + this->getClassName() + "::autoShadowDistance" + Ogre::StringConverter::toString(this->index));
            this->autoShadowClosureRegistered = false;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceBaseComponent] Destructor workspace base component for game object: " + this->gameObjectPtr->getName());

        this->cameraComponent = nullptr;
        this->oceanComponent = nullptr;
    }

    bool WorkspaceBaseComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BackgroundColor")
        {
            this->backgroundColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ViewportRect")
        {
            this->setViewportRect(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SuperSampling")
        {
            this->superSampling->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UseReflection")
        {
            this->setUseReflection(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ReflectionCameraGameObjectId")
        {
            this->reflectionCameraGameObjectId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UsePlanarReflection")
        {
            bool hasAnyMirror = this->hasAnyMirrorForPlanarReflections();

            if (true == hasAnyMirror)
            {
                this->usePlanarReflection->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            }
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UseDistortion")
        {
            this->useDistortion->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional: older scene files do not contain this property, the next check then simply reads "UseMSAA".
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UseWaterVolume")
        {
            this->useWaterVolume->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional as well: older scene files do not contain this property.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UseCustomVolume")
        {
            this->useCustomVolume->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UseMSAA")
        {
            this->useMSAA->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UsePCC")
        {
            this->usePCC->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UseTerra")
        {
            this->useTerra = XMLConverter::getAttribBool(propertyElement, "data");
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UseOcean")
        {
            this->useOcean = XMLConverter::getAttribBool(propertyElement, "data");
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShadowGlobalBias")
        {
            this->shadowGlobalBias->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShadowGlobalNormalOffset")
        {
            this->shadowGlobalNormalOffset->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShadowPSSMLambda")
        {
            this->shadowPSSMLambda->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShadowSplitBlend")
        {
            this->shadowSplitBlend->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShadowSplitFade")
        {
            this->shadowSplitFade->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShadowSplitPadding")
        {
            this->shadowSplitPadding->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional: older scenes do not have it.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AutoShadowDistance")
        {
            this->autoShadowDistance->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional: older scenes do not have it.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShadowStableSplits")
        {
            this->shadowStableSplits->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    GameObjectCompPtr WorkspaceBaseComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool WorkspaceBaseComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceBaseComponent] Init workspace base component for game object: " + this->gameObjectPtr->getName());

        // Get hlms data
        this->hlms = Core::getSingletonPtr()->getOgreRoot()->getHlmsManager()->getHlms(Ogre::HLMS_PBS);
        // assert(dynamic_cast<Ogre::HlmsPbs*>(hlms));
        this->pbs = static_cast<Ogre::HlmsPbs*>(hlms);
        // assert(dynamic_cast<Ogre::HlmsUnlit*>(hlms));
        this->unlit = static_cast<Ogre::HlmsUnlit*>(hlms);
        this->hlmsManager = Core::getSingletonPtr()->getOgreRoot()->getHlmsManager();
        this->compositorManager = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getCompositorManager();

        auto cameraCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<CameraComponent>());
        if (nullptr != cameraCompPtr)
        {
            this->cameraComponent = cameraCompPtr.get();
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[WorkspaceBaseComponent] Could not get prior CameraComponent. This component must be set under the CameraComponent! Affected game object: " + this->gameObjectPtr->getName());
            return false;
        }

        // Not active, skip workspace creation
        // TODO: What todo on split screen?
        /*if (false == this->cameraComponent->isActivated())
        {
            return true;
        }*/

        bool hasAnyMirror = this->hasAnyMirrorForPlanarReflections();

        this->usePlanarReflection->setValue(hasAnyMirror);

        // HDR and SSAO are owned by the HdrEffectComponent and SSAOComponent plugins. All components of the game object are already
        // created and initialized (including their Activated attribute) before any postInit is called. Deriving the flags here builds
        // the workspace only once on scene load, the plugin components' setUseHdr(true) / setUseSSAO(true) is then a no-op.
        this->useHdr = this->hasActivatedComponentWithClassName("HdrEffectComponent");
        this->useSSAO = this->hasActivatedComponentWithClassName("SSAOComponent");

        if (true == this->useSSAO)
        {
            this->createSSAONoiseTexture();
        }

        return this->createWorkspace();
    }

    bool WorkspaceBaseComponent::connect(void)
    {
        // Only create workspace for active camera
        if (nullptr != this->cameraComponent && false == this->cameraComponent->isActivated() && false == this->involvedInSplitScreen)
        {
            return true;
        }

        GraphicsModule::getInstance()->beginWorkspaceTransition();

        this->canUseOcean = this->useOcean;

        auto compositorEffectComponents = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectComponents<CompositorEffectBaseComponent>();

        for (auto component : compositorEffectComponents)
        {
            component->enableEffect(component->effectName, component->isActivated());
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->reconnectAllNodes();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::connect");

        GraphicsModule::getInstance()->endWorkspaceTransition();
        return true;
    }

    bool WorkspaceBaseComponent::disconnect(void)
    {
        GraphicsModule::getInstance()->beginWorkspaceTransition();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->canUseOcean = false;
            if (nullptr != this->workspace)
            {
                Ogre::CompositorWorkspaceDef* workspaceDef = this->workspace->getCompositorManager()->getWorkspaceDefinitionNoThrow(this->workspaceName);
                if (nullptr != workspaceDef)
                {
                    workspaceDef->clearAll();
                    workspaceDef->clearOutputConnections();
                    this->externalChannelConnected = false;
                }
            }

            auto compositorEffectComponents = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectComponents<CompositorEffectBaseComponent>();

            for (auto component : compositorEffectComponents)
            {
                component->enableEffect(component->effectName, false);
            }

            this->reconnectAllNodes();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObject::disconnect");

        GraphicsModule::getInstance()->endWorkspaceTransition();

        return true;
    }

    void WorkspaceBaseComponent::internalInitWorkspaceData(void)
    {
        // The GameObject id alone is NOT unique across app states. Default GameObjects like
        // MainCamera carry a fixed id (1111111112) in every scene, so IntroState, MenuState and
        // ConfigurationState all named their workspace "NOWAWorkspace1111111112".
        //
        // With changeAppState that stays invisible, because the old state is fully torn down
        // before the new one is built. With pushAppState both states are alive at once, and then
        // createWorkspace's workspaceDef->clearAll() wipes the definition the paused state is
        // still rendering, while removeWorkspace deletes workspace and node definitions out from
        // under it. Ogre's CompositorManager2 is global and keyed purely by name - it cannot know
        // that two app states meant two different things by the same string.
        //
        // The app state name is the missing discriminator. AppStateManager's ordering makes it
        // correct at every point this runs: internalPushAppState pushes the new state onto the
        // stack BEFORE calling enter(), and internalPopAppState calls exit() BEFORE pop_back() -
        // so the state doing the creating or removing is always the one on top.
        //
        // getCurrentAppState() is used rather than getCurrentAppStateName(), because the latter
        // dereferences activeStateStack.back() without checking for an empty stack, which would
        // crash if this ever ran during shutdown after the last state was popped.
        Ogre::String statePostfix;
        AppState* currentAppState = AppStateManager::getSingletonPtr()->getCurrentAppState();
        if (nullptr != currentAppState)
        {
            statePostfix = currentAppState->getName();
            std::string::iterator endPos = std::remove(statePostfix.begin(), statePostfix.end(), ' ');
            statePostfix.erase(endPos, statePostfix.end());
        }

        Ogre::String workspacePostfix = statePostfix + Ogre::StringConverter::toString(this->gameObjectPtr->getId());

        this->workspaceName = "NOWAWorkspace" + workspacePostfix;
        this->renderingNodeName = "NOWARenderingNode" + workspacePostfix;
        this->finalRenderingNodeName = "NOWAFinalCompositionNode" + workspacePostfix;

        this->underwaterNodeName = "NOWAUnderwaterNode" + workspacePostfix;
        this->waterVolumeNodeName = "NOWAWaterVolumeNode" + workspacePostfix;
        this->customVolumeNodeName = "NOWACustomVolumeNode" + workspacePostfix;
        if (true == this->usePlanarReflection->getBool())
        {
            this->planarReflectionReflectiveRenderingNode = "PlanarReflectionsReflectiveRenderingNode" + workspacePostfix;
            this->planarReflectionReflectiveWorkspaceName = "NOWAPlanarReflectionsReflectiveWorkspace" + workspacePostfix;
        }

        if (true == this->useDistortion->getBool())
        {
            this->distortionNode = "DistortionNode" + workspacePostfix;
        }
    }

    bool WorkspaceBaseComponent::createWorkspace(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return true;
        }

        Ogre::String name = this->gameObjectPtr->getName();

        // NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.5f));
        // auto ptrFunction = [this]() {
        if (nullptr == this->compositorManager)
        {
            return true;
        }

        // Only create workspace if the camera is activated and there are no custom external channels (from split screen component)
        if (false == this->cameraComponent->isActivated() && false == this->involvedInSplitScreen)
        {
            return true;
        }

        this->internalInitWorkspaceData();

        this->removeWorkspace();

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            std::vector<bool> reflections(AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects()->size());
            auto gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();

            Ogre::String cubemapRenderingNode;

            if (true == this->useReflection->getBool())
            {
                // Store, which game object has used reflections

                unsigned int i = 0;
                for (auto it = gameObjects->begin(); it != gameObjects->end(); ++it)
                {
                    auto gameObjectPtr = it->second;
                    if (nullptr != gameObjectPtr)
                    {
                        reflections[i++] = gameObjectPtr->getUseReflection();
                        // gameObjectPtr->getAttribute(GameObject::AttrUseReflection())->setVisible(true);
                        gameObjectPtr->setUseReflection(false);
                    }
                }

                WorkspacePbsComponent* workspacePbsComponent = dynamic_cast<WorkspacePbsComponent*>(this);
                WorkspaceSkyComponent* workspaceSkyComponent = nullptr;
                WorkspaceBackgroundComponent* workspaceBackgroundComponent = nullptr;
                WorkspaceCustomComponent* workspaceCustomComponent = nullptr;

                // TODO:  const IdString cubemapRendererNode = renderWindow->getSampleDescription().isMultisample()
                // ? "CubemapRendererNodeMsaa"
                // 	: "CubemapRendererNode";
                if (nullptr == workspacePbsComponent)
                {
                    workspaceSkyComponent = dynamic_cast<WorkspaceSkyComponent*>(this);
                    if (nullptr == workspaceSkyComponent)
                    {
                        workspaceBackgroundComponent = dynamic_cast<WorkspaceBackgroundComponent*>(this);
                        if (nullptr != workspaceBackgroundComponent)
                        {
                            cubemapRenderingNode = "NOWABackgroundDynamicCubemapProbeRendererNode";
                        }
                        else
                        {
                            workspaceCustomComponent = dynamic_cast<WorkspaceCustomComponent*>(this);
                            if (nullptr != workspaceCustomComponent)
                            {
                                cubemapRenderingNode = "NOWASkyDynamicCubemapProbeRendererNode";
                            }
                        }
                    }
                    else
                    {
                        cubemapRenderingNode = "NOWASkyDynamicCubemapProbeRendererNode";
                    }
                }
                else
                {
                    cubemapRenderingNode = "NOWAPbsDynamicCubemapProbeRendererNode";
                }
            }
            /*else
            {
                for (auto it = gameObjects->begin(); it != gameObjects->end(); ++it)
                {
                    auto gameObjectPtr = it->second;
                    if (nullptr != gameObjectPtr)
                    {
                        gameObjectPtr->getAttribute(GameObject::AttrUseReflection())->setVisible(false);
                    }
                }
            }*/

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceBaseComponent] Creating workspace: " + this->workspaceName);

            const Ogre::IdString workspaceNameId(this->workspaceName);
            if (false == this->compositorManager->hasWorkspaceDefinition(workspaceNameId))
            {
                Ogre::ColourValue color(this->backgroundColor->getVector3().x, this->backgroundColor->getVector3().y, this->backgroundColor->getVector3().z);
                this->compositorManager->createBasicWorkspaceDef(this->workspaceName, color, Ogre::IdString());
            }

            Ogre::CompositorWorkspaceDef* workspaceDef = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getCompositorManager()->getWorkspaceDefinition(this->workspaceName);
            workspaceDef->clearAll();

            this->externalChannelConnected = false;

            Ogre::CompositorManager2::CompositorNodeDefMap nodeDefs = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getCompositorManager()->getNodeDefinitions();

            // Iterate through Compositor Managers resources
            Ogre::CompositorManager2::CompositorNodeDefMap::const_iterator it = nodeDefs.begin();
            Ogre::CompositorManager2::CompositorNodeDefMap::const_iterator end = nodeDefs.end();

            Ogre::IdString compositorId = "Ogre/Postprocess";

            // Add all compositor resources to the view container
            while (it != end)
            {
                if (it->second->mCustomIdentifier == compositorId)
                {
                    // this->compositorNames.emplace_back(it->second->getNameStr());

                    // Manually disable the node and add it to the workspace without any connection
                    it->second->setStartEnabled(false);
                    workspaceDef->addNodeAlias(it->first, it->first);
                }

                ++it;
            }

            if (true == this->useReflection->getBool())
            {
                GameObjectPtr reflectionCameraGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->reflectionCameraGameObjectId->getULong());
                if (nullptr != reflectionCameraGameObjectPtr)
                {
                    auto reflectionCameraCompPtr = NOWA::makeStrongPtr(reflectionCameraGameObjectPtr->getComponent<ReflectionCameraComponent>());
                    if (nullptr != reflectionCameraCompPtr)
                    {
                        // Set this component as back reference, because when reflection camera is deleted, reflection must be disabled immediately, else a render crash occurs
                        reflectionCameraCompPtr->workspaceBaseComponent = this;

                        this->canUseReflection = true;

                        // We first create the Cubemap workspace and pass it to the final workspace
                        // that does the real rendering.
                        //
                        // If in your application you need to create a workspace but don't have a cubemap yet,
                        // you can either programatically modify the workspace definition (which is cumbersome)
                        // or just pass a PF_NULL texture that works as a dud and barely consumes any memory.

                        unsigned int iblSpecularFlag = 0;
                        if (Ogre::Root::getSingletonPtr()->getRenderSystem()->getCapabilities()->hasCapability(Ogre::RSC_COMPUTE_PROGRAM))
                        {
                            iblSpecularFlag = Ogre::TextureFlags::Uav | Ogre::TextureFlags::Reinterpretable;
                        }

                        Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();

                        /*
                        this->cubemap = textureManager->createTexture("cubemap", Ogre::GpuPageOutStrategy::Discard,
                            Ogre::TextureFlags::RenderToTexture | Ogre::TextureFlags::AllowAutomipmaps, Ogre::TextureTypes::TypeCube);*/

                        this->cubemapTexture =
                            textureManager->createOrRetrieveTexture("cubemap", Ogre::GpuPageOutStrategy::Discard, Ogre::TextureFlags::RenderToTexture | Ogre::TextureFlags::AllowAutomipmaps | iblSpecularFlag, Ogre::TextureTypes::TypeCube);
                        this->cubemapTexture->scheduleTransitionTo(Ogre::GpuResidency::OnStorage);

                        unsigned int cubeTextureSize = Ogre::StringConverter::parseUnsignedInt(reflectionCameraCompPtr->getCubeTextureSize());

                        this->cubemapTexture->setResolution(cubeTextureSize, cubeTextureSize);
                        this->cubemapTexture->setNumMipmaps(Ogre::PixelFormatGpuUtils::getMaxMipmapCount(cubeTextureSize, cubeTextureSize));
                        this->cubemapTexture->setPixelFormat(Ogre::PFG_RGBA8_UNORM_SRGB);
                        this->cubemapTexture->_transitionTo(Ogre::GpuResidency::Resident, (Ogre::uint8*)0);

                        this->pbs->resetIblSpecMipmap(0u);

                        // Setup the cubemap's compositor.
                        Ogre::CompositorChannelVec cubemapExternalChannels(1);
                        // Any of the cubemap's render targets will do
                        cubemapExternalChannels[0] = this->cubemapTexture;

                        Ogre::String workspaceCubemapName = this->workspaceName + "_cubemap";

                        if (false == this->compositorManager->hasWorkspaceDefinition(workspaceCubemapName))
                        {
                            Ogre::CompositorWorkspaceDef* workspaceDef = this->compositorManager->addWorkspaceDefinition(workspaceCubemapName);
                            // "NOWALocalCubemapProbeRendererNode" has been defined in scripts.
                            // Very handy (as it 99% the same for everything)
                            workspaceDef->connectExternal(0, cubemapRenderingNode, 0);
                        }

                        // If camera has not been created yet, do it!
                        if (nullptr == reflectionCameraCompPtr->getCamera())
                        {
                            reflectionCameraCompPtr->postInit();
                        }

                        this->workspaceCubemap = this->compositorManager->addWorkspace(this->gameObjectPtr->getSceneManager(), cubemapExternalChannels, reflectionCameraCompPtr->getCamera(), workspaceCubemapName, true);

                        /*this->workspaceCubemap = this->compositorManager->addWorkspace(this->gameObjectPtr->getSceneManager(), cubemapExternalChannels, reflectionCameraCompPtr->getCamera(),
                            workspaceCubemapName, true, -1, (Ogre::UavBufferPackedVec*)0, &this->initialCubemapLayouts, &this->initialCubemapUavAccess);*/

                        // Now setup the regular renderer
                        this->externalChannels.resize(2);
                        // Render window
                        this->externalChannels[0] = Core::getSingletonPtr()->getOgreRenderWindow()->getTexture();
                        this->externalChannels[1] = this->cubemapTexture;
                    }
                    else
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                            "[WorkspaceBaseComponent] Warning reflections will not work, because the given game object id: " + Ogre::StringConverter::toString(this->reflectionCameraGameObjectId->getULong()) + " has no " +
                                CameraComponent::getStaticClassName() + ". Affected game object : " + this->gameObjectPtr->getName());
                    }
                }
                else
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceBaseComponent] Warning reflections will not work, because the given game object id: " +
                                                                                           Ogre::StringConverter::toString(this->reflectionCameraGameObjectId->getULong()) + " does not exist. Affected game object : " + this->gameObjectPtr->getName());
                }
            }

            if (true == this->usePCC->getBool())
            {
                // PCC doesn't need a separate cubemap texture initially
                // because ParallaxCorrectedCubemapAuto manages its own textures

                // Create the probe renderer node and workspace definitions
                this->createLocalCubemapProbeRendererNode();
                this->createLocalCubemapsProbeWorkspace();

                // Note: The actual PCC system will be created by
                // PccPerPixelGridPlacementComponent after workspace is ready
            }

            if (true == this->useMSAA->getBool())
            {
                this->msaaLevel = this->getMSAA();
            }
            else
            {
                this->msaaLevel = 1;
            }

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBaseComponent][MSAA] createWorkspace resolved msaaLevel=" + Ogre::StringConverter::toString(this->msaaLevel) + " for '" + this->workspaceName + "'");

            this->internalCreateCompositorNode();

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBaseComponent][MSAA] createWorkspace resolved msaaLevel=" + Ogre::StringConverter::toString(this->msaaLevel) + " for '" + this->workspaceName + "'");

            if (true == this->useTerra || true == this->canUseOcean)
            {
                unsigned char channelCount = 1;
                if (true == this->canUseReflection)
                {
                    channelCount++;
                }

                this->externalChannels.resize(channelCount);
            }

            if (true == this->usePlanarReflection->getBool())
            {
                if (false == this->compositorManager->hasWorkspaceDefinition(this->planarReflectionReflectiveWorkspaceName))
                {
                    Ogre::ColourValue color(this->backgroundColor->getVector3().x, this->backgroundColor->getVector3().y, this->backgroundColor->getVector3().z);
                    this->compositorManager->createBasicWorkspaceDef(this->planarReflectionReflectiveWorkspaceName, color, Ogre::IdString());

                    Ogre::CompositorWorkspaceDef* workspaceDef = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getCompositorManager()->getWorkspaceDefinition(this->planarReflectionReflectiveWorkspaceName);

                    workspaceDef->connectExternal(0, this->planarReflectionReflectiveRenderingNode, 0);
                }
            }

            bool success = this->internalCreateWorkspace(workspaceDef);

            if (true == this->usePlanarReflection->getBool() && true == success)
            {
                // Setup PlanarReflections, 1.0 = max distance
                this->planarReflections = new Ogre::PlanarReflections(this->gameObjectPtr->getSceneManager(), this->compositorManager, 1.0f, nullptr);
                this->planarReflectionsWorkspaceListener = new PlanarReflectionsWorkspaceListener(this->planarReflections);
                this->workspace->addListener(this->planarReflectionsWorkspaceListener);

                // Attention: Only one planar reflection setting is possible! HlmsPbs gets them not until a mirror has been registered,
                // see connectPlanarReflectionMirrors and updatePbsPlanarReflections.
                if (this->pbs->getPlanarReflections() != this->planarReflections)
                {
                    this->pbs->setPlanarReflections(nullptr);
                }
            }

            if (true == this->canUseReflection || true == this->usePlanarReflection->getBool())
            {
                // Restore the reflections
                unsigned int j = 0;
                for (auto it = gameObjects->begin(); it != gameObjects->end(); ++it)
                {
                    auto gameObjectPtr = it->second;
                    if (nullptr != gameObjectPtr)
                    {
                        // Refresh reflections
                        gameObjectPtr->setUseReflection(reflections[j]);

                        j++;
                    }
                }
            }

            this->hlmsWind = dynamic_cast<HlmsWind*>(Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_USER0));
            this->hlmsWind->setup(this->gameObjectPtr->getSceneManager());

            // Signals that the workspace has been (re)created. The flag carries whether HDR is in use, so that listeners
            // (HdrEffectComponent) do not apply HDR lighting to an LDR pipeline.
            boost::shared_ptr<EventDataHdrActivated> eventDataHdrActivated(new EventDataHdrActivated(gameObjectPtr->getId(), this->useHdr));
            AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataHdrActivated);

            this->updateShadowGlobalBias();
        };
        Ogre::String message = "WorkspaceBaseComponent::createWorkspace for: " + name;
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), message.data());

        // TODO: Check if -> and condition this->involvedInSplitScreen is necessary!
        if (nullptr != this->cameraComponent)
        {
            AppStateManager::getSingletonPtr()->getWorkspaceModule()->setPrimaryWorkspace(this->gameObjectPtr->getSceneManager(), this->cameraComponent->getCamera(), this);
        }

        // The new workspace has new, empty planar reflections: the mirrors register again (after setPrimaryWorkspace, the mirrors use the primary workspace)
        if (nullptr != this->planarReflections)
        {
            this->connectPlanarReflectionMirrors();
        }

        return true;
    }

    void WorkspaceBaseComponent::removeWorkspace(void)
    {
        Ogre::String name = this->gameObjectPtr->getName();

        if (nullptr == this->workspace)
        {
            return;
        }

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->resetReflectionForAllEntities();

            this->destroyPccSystem();

            Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();

            if (nullptr != this->workspaceCubemap)
            {
                this->compositorManager->removeWorkspace(this->workspaceCubemap);
                this->workspaceCubemap = nullptr;
            }
            if (nullptr != this->cubemapTexture)
            {
                textureManager->destroyTexture(this->cubemapTexture);
                this->cubemapTexture = nullptr;
            }
            if (nullptr != this->workspace)
            {
                if (nullptr != this->planarReflectionsWorkspaceListener)
                {
                    this->workspace->removeListener(this->planarReflectionsWorkspaceListener);
                }

                if (true == this->useTerra || true == this->canUseOcean)
                {
                    unsigned short externalInputTextureId = 1;
                    if (true == this->canUseReflection)
                    {
                        externalInputTextureId = 2;
                    }

                    if (this->workspace->getExternalRenderTargets().size() > externalInputTextureId)
                    {
                        Ogre::TextureGpu* terraShadowTex = this->workspace->getExternalRenderTargets()[externalInputTextureId];
                        if (terraShadowTex->getPixelFormat() == Ogre::PFG_NULL)
                        {
                            textureManager->destroyTexture(terraShadowTex);
                        }
                    }
                }

                this->compositorManager->removeWorkspace(this->workspace);

                if (true == this->compositorManager->hasWorkspaceDefinition(this->workspaceName + "_cubemap"))
                {
                    this->compositorManager->removeWorkspaceDefinition(this->workspaceName + "_cubemap");
                }
                // Note: Each time addWorkspaceDefinition is called, an "AutoGen Hash..." node is internally created by Ogre, this one must also be removed, else a crash occurs (bug in Ogre?)
                if (true == this->compositorManager->hasNodeDefinition("AutoGen " + Ogre::IdString(this->workspaceName + "/Node").getReleaseText()))
                {
                    this->compositorManager->removeNodeDefinition("AutoGen " + Ogre::IdString(this->workspaceName + "/Node").getReleaseText());
                }
                if (true == this->compositorManager->hasWorkspaceDefinition(this->workspaceName))
                {
                    this->compositorManager->removeWorkspaceDefinition(this->workspaceName);
                }

                if (true == this->compositorManager->hasNodeDefinition(this->underwaterNodeName))
                {
                    this->compositorManager->removeNodeDefinition(this->underwaterNodeName);
                }

                if (true == this->compositorManager->hasNodeDefinition(this->waterVolumeNodeName))
                {
                    this->compositorManager->removeNodeDefinition(this->waterVolumeNodeName);
                }

                if (true == this->compositorManager->hasNodeDefinition(this->customVolumeNodeName))
                {
                    this->compositorManager->removeNodeDefinition(this->customVolumeNodeName);
                }

                if (true == this->compositorManager->hasNodeDefinition(this->renderingNodeName))
                {
                    this->compositorManager->removeNodeDefinition(this->renderingNodeName);
                }

                // When SSAO is active it contains scene passes that hold a shadow node reference.
                // If this node definition outlives the SceneManager, CompositorManager2::~CompositorManager2()
                // calls destroyAllNodes() on the surviving shadow node whose camera scene node
                // is already deleted -> crash at getParentSceneNode() returning 0xFFFFFFFF.
                if (true == this->compositorManager->hasNodeDefinition(this->finalRenderingNodeName))
                {
                    this->compositorManager->removeNodeDefinition(this->finalRenderingNodeName);
                }

                this->workspace = nullptr;
                this->externalChannelConnected = false;
                this->externalChannels.clear();

                this->customExternalChannels.clear();

                if (nullptr != this->planarReflectionsWorkspaceListener)
                {
                    delete this->planarReflectionsWorkspaceListener;
                    this->planarReflectionsWorkspaceListener = nullptr;
                }
                if (nullptr != this->planarReflections)
                {
                    // The mirrors must let go of the planar reflections, before they are deleted. Else their renderables keep the custom parameter
                    // of the dead planar reflections and HlmsPbs takes them for mirrors of the next planar reflections.
                    auto gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();
                    for (auto it = gameObjects->begin(); it != gameObjects->end(); ++it)
                    {
                        if (nullptr != it->second)
                        {
                            auto planarReflectionCompPtr = NOWA::makeStrongPtr(it->second->getComponent<PlanarReflectionComponent>());
                            if (nullptr != planarReflectionCompPtr)
                            {
                                planarReflectionCompPtr->disconnectFromPlanarReflections(this->planarReflections);
                            }
                        }
                    }

                    if (nullptr != this->pbs && this->pbs->getPlanarReflections() == this->planarReflections)
                    {
                        this->pbs->setPlanarReflections(nullptr);
                    }
                    delete this->planarReflections;
                    this->planarReflections = nullptr;
                }
                this->planarReflectionActors.clear();

                if (true == this->compositorManager->hasNodeDefinition(this->planarReflectionReflectiveRenderingNode))
                {
                    this->compositorManager->removeNodeDefinition(this->planarReflectionReflectiveRenderingNode);
                }
                if (true == this->compositorManager->hasNodeDefinition(this->distortionNode))
                {
                    this->compositorManager->removeNodeDefinition(this->distortionNode);
                }
                if (true == this->compositorManager->hasNodeDefinition("AutoGen " + Ogre::IdString(this->planarReflectionReflectiveWorkspaceName + "/Node").getReleaseText()))
                {
                    this->compositorManager->removeNodeDefinition("AutoGen " + Ogre::IdString(this->planarReflectionReflectiveWorkspaceName + "/Node").getReleaseText());
                }

                if (true == this->compositorManager->hasWorkspaceDefinition(this->planarReflectionReflectiveWorkspaceName))
                {
                    this->compositorManager->removeWorkspaceDefinition(this->planarReflectionReflectiveWorkspaceName);
                }

                if (true == this->compositorManager->hasNodeDefinition("LocalCubemapProbeRendererNode"))
                {
                    this->compositorManager->removeNodeDefinition("LocalCubemapProbeRendererNode");
                }

                if (true == this->compositorManager->hasWorkspaceDefinition("LocalCubemapsProbeWorkspace"))
                {
                    this->compositorManager->removeWorkspaceDefinition("LocalCubemapsProbeWorkspace");
                }

                // Destroy it here so the TextureGpuManager does not hold a dangling reference.
                // In ogre sample its not destroyed at all! And if i destroy it, then suddently its no more possible to load another scene, it will hang in render thread yield forever, what the fuck is going on?
                /* if (true == this->useSSAO)
                {
                    Ogre::TextureGpu* noiseTexture = textureManager->findTextureNoThrow("noiseTexture");
                    if (nullptr != noiseTexture)
                    {
                        textureManager->destroyTexture(noiseTexture);
                    }
                }*/

                if (nullptr != this->hlmsWind)
                {
                    this->hlmsWind->shutdown(this->gameObjectPtr->getSceneManager());
                    this->hlmsWind = nullptr;
                }

                if (nullptr != this->hlmsListener)
                {
                    delete this->hlmsListener;
                    this->hlmsListener = nullptr;
                }
            }
        };

        Ogre::String message = "WorkspaceBaseComponent::removeWorkspace for: " + name;
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), message.data());
    }

    void WorkspaceBaseComponent::nullWorkspace(void)
    {
        if (nullptr != this->workspace)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->compositorManager->removeWorkspace(this->workspace);
                this->workspace = nullptr;
            };
            GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::nullWorkspace");
        }
    }

    void WorkspaceBaseComponent::onOtherComponentRemoved(unsigned int index)
    {
        auto gameObjectCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponentByIndex(index));
        if (nullptr != gameObjectCompPtr)
        {
            auto cameraCompPtr = boost::dynamic_pointer_cast<CameraComponent>(gameObjectCompPtr);
            if (nullptr != cameraCompPtr)
            {
                // Camera has been removed, delete also this component
                this->gameObjectPtr->deleteComponent(this->getClassName());
                return;
            }

            // The plugin components own HDR and SSAO. If they are removed, the pipeline must be switched off again,
            // otherwise the workspace keeps rendering HDR / SSAO without anybody controlling it.
            if ("HdrEffectComponent" == gameObjectCompPtr->getClassName())
            {
                this->setUseHdr(false);
            }
            else if ("SSAOComponent" == gameObjectCompPtr->getClassName())
            {
                this->setUseSSAO(false);
            }
        }
    }

    bool WorkspaceBaseComponent::hasActivatedComponentWithClassName(const Ogre::String& className)
    {
        GameObjectComponents* gameObjectComponents = this->gameObjectPtr->getComponents();
        for (auto& entry : *gameObjectComponents)
        {
            const GameObjectCompPtr& gameObjectCompPtr = std::get<COMPONENT>(entry);
            if (nullptr != gameObjectCompPtr && className == gameObjectCompPtr->getClassName() && true == gameObjectCompPtr->isActivated())
            {
                return true;
            }
        }
        return false;
    }

    void WorkspaceBaseComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);

        GameObjectPtr reflectionCameraGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->reflectionCameraGameObjectId->getULong());
        if (nullptr != reflectionCameraGameObjectPtr)
        {
            auto reflectionCameraCompPtr = NOWA::makeStrongPtr(reflectionCameraGameObjectPtr->getComponent<ReflectionCameraComponent>());
            if (nullptr != reflectionCameraCompPtr)
            {
                reflectionCameraCompPtr->workspaceBaseComponent = nullptr;
            }
        }

        if (nullptr != this->cameraComponent)
        {
            AppStateManager::getSingletonPtr()->getWorkspaceModule()->removeWorkspace(this->gameObjectPtr->getSceneManager(), this->cameraComponent->getCamera());
        }

        // Send event, that component has been deleted
        boost::shared_ptr<EventDataDeleteWorkspaceComponent> eventDataDeleteWorkspaceComponent(new EventDataDeleteWorkspaceComponent(this->gameObjectPtr->getId()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataDeleteWorkspaceComponent);

        this->removeWorkspace();
    }

    void WorkspaceBaseComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (WorkspaceBaseComponent::AttrBackgroundColor() == attribute->getName())
        {
            this->setBackgroundColor(attribute->getVector3());
        }
        else if (WorkspaceBaseComponent::AttrViewportRect() == attribute->getName())
        {
            this->setViewportRect(attribute->getVector4());
        }
        else if (WorkspaceBaseComponent::AttrSuperSampling() == attribute->getName())
        {
            this->setSuperSampling(attribute->getReal());
        }
        else if (WorkspaceBaseComponent::AttrUseReflection() == attribute->getName())
        {
            this->setUseReflection(attribute->getBool());
        }
        else if (WorkspaceBaseComponent::AttrReflectionCameraGameObjectId() == attribute->getName())
        {
            this->setReflectionCameraGameObjectId(attribute->getULong());
        }
        else if (WorkspaceBaseComponent::AttrUsePlanarReflection() == attribute->getName())
        {
            this->setUsePlanarReflection(attribute->getBool());
        }
        else if (WorkspaceBaseComponent::AttrUseDistortion() == attribute->getName())
        {
            this->setUseDistortion(attribute->getBool());
        }
        else if (WorkspaceBaseComponent::AttrUseWaterVolume() == attribute->getName())
        {
            this->setUseWaterVolume(attribute->getBool());
        }
        else if (WorkspaceBaseComponent::AttrUseCustomVolume() == attribute->getName())
        {
            this->setUseCustomVolume(attribute->getBool());
        }
        else if (WorkspaceBaseComponent::AttrUseMSAA() == attribute->getName())
        {
            this->setUseMSAA(attribute->getBool());
        }
        else if (WorkspaceBaseComponent::AttrUsePCC() == attribute->getName())
        {
            // Manipulated by PccPerPixelGridPlacementComponent
            // this->setUsePCC(attribute->getBool());
        }
        else if (WorkspaceBaseComponent::AttrShadowGlobalBias() == attribute->getName())
        {
            this->setShadowGlobalBias(attribute->getReal());
        }
        else if (WorkspaceBaseComponent::AttrShadowGlobalNormalOffset() == attribute->getName())
        {
            this->setShadowGlobalNormalOffset(attribute->getReal());
        }
        else if (WorkspaceBaseComponent::AttrShadowPSSMLambda() == attribute->getName())
        {
            this->setShadowPSSMLambda(attribute->getReal());
        }
        else if (WorkspaceBaseComponent::AttrShadowSplitBlend() == attribute->getName())
        {
            this->setShadowSplitBlend(attribute->getReal());
        }
        else if (WorkspaceBaseComponent::AttrShadowSplitFade() == attribute->getName())
        {
            this->setShadowSplitFade(attribute->getReal());
        }
        else if (WorkspaceBaseComponent::AttrShadowSplitPadding() == attribute->getName())
        {
            this->setShadowSplitPadding(attribute->getReal());
        }
        else if (WorkspaceBaseComponent::AttrAutoShadowDistance() == attribute->getName())
        {
            this->setAutoShadowDistance(attribute->getBool());
        }
        else if (WorkspaceBaseComponent::AttrShadowStableSplits() == attribute->getName())
        {
            this->setShadowStableSplits(attribute->getUInt());
        }
    }

    void WorkspaceBaseComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BackgroundColor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->backgroundColor->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ViewportRect"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->viewportRect->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SuperSampling"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->superSampling->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseReflection"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useReflection->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ReflectionCameraGameObjectId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->reflectionCameraGameObjectId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UsePlanarReflection"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->usePlanarReflection->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseDistortion"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useDistortion->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseWaterVolume"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useWaterVolume->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseCustomVolume"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useCustomVolume->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseMSAA"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useMSAA->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UsePCC"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->usePCC->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseTerra"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useTerra)));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseOcean"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useOcean)));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShadowGlobalBias"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shadowGlobalBias->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShadowGlobalNormalOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shadowGlobalNormalOffset->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShadowPSSMLambda"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shadowPSSMLambda->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShadowSplitBlend"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shadowSplitBlend->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShadowSplitFade"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shadowSplitFade->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShadowSplitPadding"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shadowSplitPadding->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AutoShadowDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->autoShadowDistance->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShadowStableSplits"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shadowStableSplits->getUInt())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String WorkspaceBaseComponent::getClassName(void) const
    {
        return "WorkspaceBaseComponent";
    }

    Ogre::String WorkspaceBaseComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void WorkspaceBaseComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // Also in the editor, so the shadows look there like in the game. Registered once, it runs every render frame by itself.
        if (true == this->autoShadowDistance->getBool() && false == this->autoShadowClosureRegistered)
        {
            this->autoShadowClosureRegistered = true;
            auto autoShadowClosure = [this](Ogre::Real renderDt)
            {
                this->updateAutoShadowDistance();
            };
            NOWA::GraphicsModule::getInstance()->updateTrackedClosure(this->gameObjectPtr->getName() + this->getClassName() + "::autoShadowDistance" + Ogre::StringConverter::toString(this->index), autoShadowClosure, false);
        }

        // The ocean underwater effect is only allowed after connect() (canUseOcean). But connect() returns early while the camera of this
        // workspace is not active yet: the GameCamera of PrehistoricLax is activated by the Lua connect AFTER this connect, so canUseOcean
        // stayed false for the whole simulation and the underwater compositor never switched (Level40). Allow it as soon as the camera
        // is really active. disconnect() sets it back to false.
        if (false == notSimulating && false == this->canUseOcean && true == this->useOcean && nullptr != this->cameraComponent && true == this->cameraComponent->isActivated())
        {
            this->canUseOcean = true;
        }

        if (false == notSimulating)
        {
            auto closureFunction = [this](Ogre::Real renderDt)
            {
                if (nullptr != this->hlmsWind)
                {
                    this->hlmsWind->addTime(renderDt);
                    // Commit interactor snapshot written by logic thread this frame.
                    // Must happen after addTime and before Ogre renders the pass.
                    this->hlmsWind->commitPendingToRender();
                }

                // Water volume depth reconstruction parameters (same formula as SSAO/underwater). Kept in sync every
                // frame like the underwater ones, so a changed near/far clip distance is picked up immediately.
                if (true == this->useWaterVolume->getBool() && false == this->waterVolumeMaterial.isNull())
                {
                    Ogre::Pass* waterVolumePass = this->waterVolumeMaterial->getTechnique(0)->getPass(0);
                    Ogre::GpuProgramParametersSharedPtr waterVolumeParams = waterVolumePass->getFragmentProgramParameters();

                    Ogre::Vector2 waterVolumeProjectionAB = this->cameraComponent->getCamera()->getProjectionParamsAB();
                    waterVolumeProjectionAB.y /= this->cameraComponent->getFarClipDistance();

                    waterVolumeParams->setNamedConstant("projectionParams", waterVolumeProjectionAB);
                    // The real projection matrix as well: FollowCamera2D blends towards orthographic at the level edges (custom matrix), there the
                    // projectionParams formula decoded the depth wrongly and the water lost its fog. See getLinearDepth in WaterVolume_ps.
                    const Ogre::Matrix4& waterVolumeProjection = this->cameraComponent->getCamera()->getProjectionMatrixWithRSDepth();
                    waterVolumeParams->setNamedConstant("depthLinearization", Ogre::Vector4(waterVolumeProjection[2][2], waterVolumeProjection[2][3], waterVolumeProjection[3][2], waterVolumeProjection[3][3]));
                }

                // Switch workspace graph when the camera crosses the water line.
                // We only rebuild when the state toggles to avoid heavy work every frame.
                const bool underwaterNow = this->canUseOcean && this->oceanComponent && this->oceanComponent->isCameraUnderwater();
                if (underwaterNow != this->oceanUnderwaterActive)
                {
                    this->oceanUnderwaterActive = underwaterNow;
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBaseComponent] Ocean underwater effect " + Ogre::String(true == underwaterNow ? "on" : "off") + " for: " + this->gameObjectPtr->getName());
                    this->createWorkspace();
                }

                if (true == underwaterNow)
                {
                    if (this->underwaterMaterial.isNull())
                    {
                        return;
                    }

                    Ogre::Pass* pass = this->underwaterMaterial->getTechnique(0)->getPass(0);
                    Ogre::GpuProgramParametersSharedPtr psParams = pass->getFragmentProgramParameters();

                    // Update projection params from camera
                    Ogre::Vector2 projectionAB = this->cameraComponent->getCamera()->getProjectionParamsAB();
                    projectionAB.y /= this->cameraComponent->getFarClipDistance();

                    psParams->setNamedConstant("projectionParams", projectionAB);
                }
            };
            Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
            NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
        }
    }

    void WorkspaceBaseComponent::reconnectAllNodes(void)
    {
        if (nullptr != this->workspace)
        {
            if (true == AppStateManager::getSingletonPtr()->bShutdown)
            {
                return;
            }

            Ogre::CompositorWorkspaceDef* workspaceDef = this->compositorManager->getWorkspaceDefinition(this->workspaceName);

            workspaceDef->clearAllInterNodeConnections();

            unsigned short channelRT0 = 0;
            unsigned short channelRT1 = 1;
            unsigned short channel = 2;

            unsigned short channelOldLumRt = 0;
            unsigned short channelDistortion = 0;
            unsigned short channelWaterVolume = 0;
            unsigned short channelCustomVolume = 0;
            unsigned short channelGBufferNormals = 0;
            unsigned short channelDepthTexture = 0;

            bool oceanUnderwater = this->canUseOcean && this->oceanComponent && this->oceanComponent->isCameraUnderwater();

            if (true == this->useHdr)
            {
                channelOldLumRt = channel++;
            }

            if (true == this->useDistortion->getBool())
            {
                channelDistortion = channel++;
            }

            // Must match the output channel order of the rendering node: ..., rt_distortion, rt_waterVolume, rt_customVolume, gBufferNormals, depthTexture
            if (true == this->useWaterVolume->getBool())
            {
                channelWaterVolume = channel++;
            }

            if (true == this->useCustomVolume->getBool())
            {
                channelCustomVolume = channel++;
            }

            if (true == this->useSSAO)
            {
                channelGBufferNormals = channel++;
            }

            // Depth texture is always the last channel
            channelDepthTexture = channel++;

            Ogre::IdString msaaNodeName = "NOWAHdrMsaaResolve";
            Ogre::IdString hdrPostProcessingNodeName;
            Ogre::IdString distortionNodeName = this->getDistortionNode();
            Ogre::IdString underwaterNodeName = this->underwaterNodeName;
            Ogre::IdString waterVolumeNodeName = this->waterVolumeNodeName;
            Ogre::IdString customVolumeNodeName = this->customVolumeNodeName;

            if (true == this->useHdr)
            {
                hdrPostProcessingNodeName = "NOWAHdrPostprocessingNode";
            }

            Ogre::IdString finalRenderNodeName = this->getFinalRenderingNodeName();

            const Ogre::CompositorNodeVec& nodes = this->workspace->getNodeSequence();

            Ogre::IdString lastInNode;
            Ogre::CompositorNodeVec::const_iterator it = nodes.begin();
            Ogre::CompositorNodeVec::const_iterator en = nodes.end();

            while (it != en)
            {
                Ogre::CompositorNode* outNode = *it;
                Ogre::IdString outNodeName = outNode->getName();

                if (outNode->getEnabled() && outNodeName != finalRenderNodeName && outNodeName != hdrPostProcessingNodeName && outNodeName != msaaNodeName && outNodeName != distortionNodeName && outNodeName != underwaterNodeName &&
                    outNodeName != waterVolumeNodeName && outNodeName != customVolumeNodeName)
                {
                    Ogre::CompositorNodeVec::const_iterator it2 = it + 1;

                    while (it2 != en && (false == (*it2)->getEnabled() || (*it2)->getName() == finalRenderNodeName || (*it2)->getName() == hdrPostProcessingNodeName || (*it2)->getName() == msaaNodeName || (*it2)->getName() == distortionNodeName ||
                                            (*it2)->getName() == underwaterNodeName || (*it2)->getName() == waterVolumeNodeName || (*it2)->getName() == customVolumeNodeName))
                    {
                        it2++;
                        if (it2 == en)
                        {
                            break;
                        }
                    }

                    if (it2 != en)
                    {
                        lastInNode = (*it2)->getName();
                        workspaceDef->connect(outNodeName, 0, lastInNode, 0);
                        workspaceDef->connect(outNodeName, 1, lastInNode, 1);

                        // Important for generic depth texture usage!
                        // For depth based compositor effects connect depth texture to channel
                        {
                            const Ogre::CompositorNodeDef* inNodeDef = this->compositorManager->getNodeDefinition(lastInNode);
                            if (inNodeDef->getNumInputChannels() >= 3)
                            {
                                workspaceDef->connect(this->renderingNodeName, channelDepthTexture, lastInNode, 2);
                            }
                        }
                    }

                    it = it2 - 1;
                }

                it++;
            }

            if (lastInNode == Ogre::IdString())
            {
                lastInNode = this->renderingNodeName;
            }

            // Distortion connections. With HDR and MSAA the distortion runs after the resolve, see baseCreateWorkspace.
            const bool distortionAfterMsaaResolve = (true == this->useDistortion->getBool() && true == this->useHdr && this->msaaLevel > 1);
            if (true == this->useDistortion->getBool())
            {
                if (false == distortionAfterMsaaResolve)
                {
                    workspaceDef->connect(lastInNode, 0, distortionNodeName, 0);
                }
                workspaceDef->connect(this->renderingNodeName, channelDistortion, distortionNodeName, 1);
            }

            // =====================================================================
            // SSAO and depthTexture connections to finalRenderNode
            // =====================================================================
            if (true == this->useSSAO)
            {
                // SSAO needs both gBufferNormals (channel 2) and depthTexture (channel 3)
                workspaceDef->connect(this->renderingNodeName, channelGBufferNormals, finalRenderNodeName, 2);
                workspaceDef->connect(this->renderingNodeName, channelDepthTexture, finalRenderNodeName, 3);
            }
            else
            {
                // No SSAO, but finalRenderNode still expects depthTexture on channel 2
                workspaceDef->connect(this->renderingNodeName, channelDepthTexture, finalRenderNodeName, 2);
            }

            // =====================================================================
            // Main pipeline connections
            // =====================================================================
            // The late chain (ocean underwater -> water volume -> final) is identical for all three variants below,
            // only its source node differs - see connectPostSceneEffects().
            if (false == this->useHdr)
            {
                const Ogre::IdString& sceneOutputNode = (true == this->useDistortion->getBool()) ? distortionNodeName : lastInNode;

                this->connectPostSceneEffects(workspaceDef, sceneOutputNode, channelDepthTexture, channelWaterVolume, channelCustomVolume, oceanUnderwater);
            }
            else
            {
                if (1 == this->msaaLevel)
                {
                    workspaceDef->connect(this->renderingNodeName, channelOldLumRt, hdrPostProcessingNodeName, 1);

                    if (true == this->useDistortion->getBool())
                    {
                        workspaceDef->connect(distortionNodeName, 0, hdrPostProcessingNodeName, 0);
                    }
                    else
                    {
                        workspaceDef->connect(lastInNode, 0, hdrPostProcessingNodeName, 0);
                    }

                    // workspaceDef->connect(this->renderingNodeName, channelRT1, hdrPostProcessingNodeName, 2);

                    this->connectPostSceneEffects(workspaceDef, hdrPostProcessingNodeName, channelDepthTexture, channelWaterVolume, channelCustomVolume, oceanUnderwater);
                }
                else
                {
                    // Resolve first, then distortion on the resolved texture, see baseCreateWorkspace.
                    workspaceDef->connect(lastInNode, 0, msaaNodeName, 0);
                    workspaceDef->connect(this->renderingNodeName, channelOldLumRt, msaaNodeName, 1);

                    if (true == this->useDistortion->getBool())
                    {
                        workspaceDef->connect(msaaNodeName, 0, distortionNodeName, 0);
                        workspaceDef->connect(distortionNodeName, 0, hdrPostProcessingNodeName, 0);
                    }
                    else
                    {
                        workspaceDef->connect(msaaNodeName, 0, hdrPostProcessingNodeName, 0);
                    }

                    workspaceDef->connect(this->renderingNodeName, channelOldLumRt, hdrPostProcessingNodeName, 1);
                    // workspaceDef->connect(this->renderingNodeName, channelRT1, hdrPostProcessingNodeName, 2);

                    this->connectPostSceneEffects(workspaceDef, hdrPostProcessingNodeName, channelDepthTexture, channelWaterVolume, channelCustomVolume, oceanUnderwater);
                }
            }

            // Only declare the external route if it is not declared already.
            //
            // clearAllInterNodeConnections() above wipes mChannelRoutes but deliberately KEEPS the
            // external routes, so on a workspace built via baseCreateWorkspace() the route is normally
            // still there. Declaring it a second time makes Ogre warn "are both trying to connect its
            // output to input channel #0 of node ... Only the latter will work" and stacks a duplicate
            // entry on every reconnect.
            //
            // Whether the route exists cannot be read back from Ogre: connectExternal() writes into
            // mExternalChannelRoutes, for which there is no getter, while _getChannelRoutes() returns
            // the INTER-NODE routes. The previous version searched that inter-node list for an entry
            // with an empty outNode - something connect() never produces - so the check was always
            // false and the duplicate was created every single time. The state is therefore tracked in
            // externalChannelConnected, which is set in baseCreateWorkspace() and cleared wherever the
            // definition is wiped (createWorkspace, removeWorkspace, disconnect, enableEffect).
            if (false == this->externalChannelConnected)
            {
                workspaceDef->connectExternal(0, finalRenderNodeName, 0);
                this->externalChannelConnected = true;
            }

            this->workspace->reconnectAllNodes();
        }
    }

    void WorkspaceBaseComponent::enableEffect(const Ogre::String& effectName, bool activated)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, effectName, activated]()
        {
            if (nullptr == this->workspace)
            {
                return;
            }

            Ogre::CompositorWorkspaceDef* workspaceDef = this->workspace->getCompositorManager()->getWorkspaceDefinitionNoThrow(this->workspaceName);

            if (nullptr == workspaceDef)
            {
                return;
            }

            workspaceDef->clearAll();
            workspaceDef->clearOutputConnections();
            this->externalChannelConnected = false;

            auto compositorEffectComponents = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectComponents<CompositorEffectBaseComponent>();

            for (auto comp : compositorEffectComponents)
            {
                const bool enabled = (comp->effectName == effectName) ? activated : comp->isActivated();

                comp->enableEffect(comp->effectName, enabled);
            }

            this->reconnectAllNodes();
        };

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::enableEffect");
    }

    void WorkspaceBaseComponent::baseCreateWorkspace(Ogre::CompositorWorkspaceDef* workspaceDef)
    {
        if (true == this->useMSAA->getBool())
        {
            this->msaaLevel = this->getMSAA();
        }
        else
        {
            this->msaaLevel = 1;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBaseComponent][MSAA] baseCreateWorkspace wiring graph for msaaLevel=" + Ogre::StringConverter::toString(this->msaaLevel));

        bool oceanUnderwater = this->canUseOcean && this->oceanComponent && this->oceanComponent->isCameraUnderwater();

        if (true == oceanUnderwater)
        {
            this->createUnderwaterNode();
        }

        // Independent from the ocean: exists whenever water volumes are used, no rebuild when the player enters or
        // leaves a volume - the per-pixel mask in rt_waterVolume decides where the effect is visible.
        this->createWaterVolumeNode();

        // Same for custom volumes: always there while used, the mask in rt_customVolume decides where the effect is visible.
        this->createCustomVolumeNode();

        // Calculate output channel indices based on enabled features
        unsigned short channelRT0 = 0;
        unsigned short channelRT1 = 1;
        unsigned short channel = 2;

        unsigned short channelOldLumRt = 0;
        unsigned short channelDistortion = 0;
        unsigned short channelWaterVolume = 0;
        unsigned short channelCustomVolume = 0;
        unsigned short channelGBufferNormals = 0;
        unsigned short channelDepthTexture = 0;

        if (true == this->useHdr)
        {
            channelOldLumRt = channel++;
        }

        if (true == this->useDistortion->getBool())
        {
            channelDistortion = channel++;
        }

        // Must match the output channel order of the rendering node: ..., rt_distortion, rt_waterVolume, rt_customVolume, gBufferNormals, depthTexture
        if (true == this->useWaterVolume->getBool())
        {
            channelWaterVolume = channel++;
        }

        if (true == this->useCustomVolume->getBool())
        {
            channelCustomVolume = channel++;
        }

        if (true == this->useSSAO)
        {
            channelGBufferNormals = channel++;
        }

        // Depth texture is always the last channel
        channelDepthTexture = channel++;

        // Distortion connections
        // Attention: With HDR and MSAA rt0 is multisampled with MsaaExplicitResolve. The distortion quad samples rt0 as a regular
        // texture, and HDR/Resolve_4xFP32_HDR_Box in NOWAHdrMsaaResolve expects a multisampled input. Distortion before the resolve
        // therefore fed the resolve a single sampled texture and the HDR chain broke. So in that case distortion runs AFTER the resolve,
        // its scene input is connected in the HDR MSAA branch below.
        const bool distortionAfterMsaaResolve = (true == this->useDistortion->getBool() && true == this->useHdr && this->msaaLevel > 1);
        if (true == this->useDistortion->getBool())
        {
            if (false == distortionAfterMsaaResolve)
            {
                workspaceDef->connect(this->renderingNodeName, channelRT0, this->distortionNode, 0);
            }
            workspaceDef->connect(this->renderingNodeName, channelDistortion, this->distortionNode, 1);
        }

        // =========================================================================
        // SSAO and depthTexture connections to finalRenderNode
        // =========================================================================
        if (true == this->useSSAO)
        {
            // SSAO needs both gBufferNormals (channel 2) and depthTexture (channel 3)
            workspaceDef->connect(this->renderingNodeName, channelGBufferNormals, this->finalRenderingNodeName, 2);
            workspaceDef->connect(this->renderingNodeName, channelDepthTexture, this->finalRenderingNodeName, 3);
        }
        else
        {
            // No SSAO, but finalRenderNode still expects depthTexture on channel 2
            // (because createFinalRenderNode always adds it as input)
            workspaceDef->connect(this->renderingNodeName, channelDepthTexture, this->finalRenderingNodeName, 2);
        }

        // Without Hdr
        if (false == this->useHdr)
        {
            const Ogre::String& sceneOutputNode = (true == this->useDistortion->getBool()) ? this->distortionNode : this->renderingNodeName;

            this->connectPostSceneEffects(workspaceDef, sceneOutputNode, channelDepthTexture, channelWaterVolume, channelCustomVolume, oceanUnderwater);

            workspaceDef->connectExternal(0, this->finalRenderingNodeName, 0);
        }
        else
        {
            if (1 == this->msaaLevel)
            {
                if (true == this->useDistortion->getBool())
                {
                    workspaceDef->connect(this->distortionNode, 0, "NOWAHdrPostprocessingNode", 0);
                }
                else
                {
                    workspaceDef->connect(this->renderingNodeName, channelRT0, "NOWAHdrPostprocessingNode", 0);
                }

                workspaceDef->connect(this->renderingNodeName, channelOldLumRt, "NOWAHdrPostprocessingNode", 1);
                // workspaceDef->connect(this->renderingNodeName, channelRT1, "NOWAHdrPostprocessingNode", 2);

                this->connectPostSceneEffects(workspaceDef, "NOWAHdrPostprocessingNode", channelDepthTexture, channelWaterVolume, channelCustomVolume, oceanUnderwater);

                workspaceDef->connectExternal(0, this->finalRenderingNodeName, 0);
            }
            else
            {
                // Resolve first, then distortion on the resolved texture, see distortionAfterMsaaResolve above.
                workspaceDef->connect(this->renderingNodeName, channelRT0, "NOWAHdrMsaaResolve", 0);
                workspaceDef->connect(this->renderingNodeName, channelOldLumRt, "NOWAHdrMsaaResolve", 1);

                if (true == this->useDistortion->getBool())
                {
                    workspaceDef->connect("NOWAHdrMsaaResolve", 0, this->distortionNode, 0);
                    workspaceDef->connect(this->distortionNode, 0, "NOWAHdrPostprocessingNode", 0);
                }
                else
                {
                    workspaceDef->connect("NOWAHdrMsaaResolve", 0, "NOWAHdrPostprocessingNode", 0);
                }

                workspaceDef->connect(this->renderingNodeName, channelOldLumRt, "NOWAHdrPostprocessingNode", 1);
                // workspaceDef->connect(this->renderingNodeName, channelRT1, "NOWAHdrPostprocessingNode", 2);

                this->connectPostSceneEffects(workspaceDef, "NOWAHdrPostprocessingNode", channelDepthTexture, channelWaterVolume, channelCustomVolume, oceanUnderwater);

                workspaceDef->connectExternal(0, this->finalRenderingNodeName, 0);
            }
        }

        this->externalChannelConnected = true;
    }

    void WorkspaceBaseComponent::createFinalRenderNode(void)
    {
        if (true == this->compositorManager->hasNodeDefinition(this->finalRenderingNodeName))
        {
            this->compositorManager->removeNodeDefinition(this->finalRenderingNodeName);
        }

        if (false == this->compositorManager->hasNodeDefinition(this->finalRenderingNodeName))
        {
            Ogre::CompositorNodeDef* finalNodeDef = compositorManager->addNodeDefinition(this->finalRenderingNodeName);

            unsigned short numLocalTextures = 0;

            // SSAO Texture definitions:
            if (true == this->useSSAO)
            {
                numLocalTextures = 4; // depthTextureCopy, ssaoTexture, blurH, blurV
            }

            if (numLocalTextures > 0)
            {
                finalNodeDef->setNumLocalTextureDefinitions(numLocalTextures);
            }

            if (true == this->useSSAO)
            {
                auto* depthCopyDef = finalNodeDef->addTextureDefinition("depthTextureCopy");
                depthCopyDef->width = 0;
                depthCopyDef->height = 0;
                depthCopyDef->widthFactor = 0.5f;
                depthCopyDef->heightFactor = 0.5f;
                depthCopyDef->format = Ogre::PFG_D32_FLOAT;
                depthCopyDef->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH;
                depthCopyDef->textureFlags = Ogre::TextureFlags::RenderToTexture;

                auto* ssaoDef = finalNodeDef->addTextureDefinition("ssaoTexture");
                ssaoDef->width = 0;
                ssaoDef->height = 0;
                ssaoDef->widthFactor = 0.5f;
                ssaoDef->heightFactor = 0.5f;
                ssaoDef->format = Ogre::PFG_R32_FLOAT;
                ssaoDef->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH;
                ssaoDef->textureFlags = Ogre::TextureFlags::RenderToTexture;

                auto* blurHDef = finalNodeDef->addTextureDefinition("blurTextureHorizontal");
                blurHDef->width = 0;
                blurHDef->height = 0;
                blurHDef->widthFactor = 1.0f;
                blurHDef->heightFactor = 1.0f;
                blurHDef->format = Ogre::PFG_R32_FLOAT;
                blurHDef->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH;
                blurHDef->textureFlags = Ogre::TextureFlags::RenderToTexture;

                auto* blurVDef = finalNodeDef->addTextureDefinition("blurTextureVertical");
                blurVDef->width = 0;
                blurVDef->height = 0;
                blurVDef->widthFactor = 1.0f;
                blurVDef->heightFactor = 1.0f;
                blurVDef->format = Ogre::PFG_R32_FLOAT;
                blurVDef->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH;
                blurVDef->textureFlags = Ogre::TextureFlags::RenderToTexture;
            }

            // Input textures
            unsigned int textureIndex = 0;

            finalNodeDef->addTextureSourceName("rt_output", textureIndex++, Ogre::TextureDefinitionBase::TEXTURE_INPUT);
            finalNodeDef->addTextureSourceName("rtN", textureIndex++, Ogre::TextureDefinitionBase::TEXTURE_INPUT);

            if (true == this->useSSAO)
            {
                finalNodeDef->addTextureSourceName("gBufferNormals", textureIndex++, Ogre::TextureDefinitionBase::TEXTURE_INPUT);
            }

            finalNodeDef->addTextureSourceName("depthTexture", textureIndex++, Ogre::TextureDefinitionBase::TEXTURE_INPUT);

            if (true == this->useSSAO)
            {
                Ogre::RenderTargetViewDef* rtv;
                Ogre::RenderTargetViewEntry attachment;

                rtv = finalNodeDef->addRenderTextureView("depthTextureCopy");
                // NO colourAttachments — this is a depth target!
                rtv->depthAttachment.textureName = "depthTextureCopy";
                rtv->depthBufferId = Ogre::DepthBuffer::NO_POOL_EXPLICIT_RTV;

                rtv = finalNodeDef->addRenderTextureView("ssaoTexture");
                attachment.textureName = "ssaoTexture";
                rtv->colourAttachments.push_back(attachment);
                rtv->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH;

                rtv = finalNodeDef->addRenderTextureView("blurTextureHorizontal");
                attachment.textureName = "blurTextureHorizontal";
                rtv->colourAttachments.push_back(attachment);
                rtv->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH;

                rtv = finalNodeDef->addRenderTextureView("blurTextureVertical");
                attachment.textureName = "blurTextureVertical";
                rtv->colourAttachments.push_back(attachment);
                rtv->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH;
            }

            // Target passes
            unsigned short numTargetPass = 1;

            if (true == this->useSSAO)
            {
                numTargetPass += 4;
            }

            finalNodeDef->setNumTargetPass(numTargetPass);

            if (true == this->useSSAO)
            {
                // 1. Depth downsampling
                {
                    Ogre::CompositorTargetDef* targetDef = finalNodeDef->addTargetPass("depthTextureCopy");

                    Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(targetDef->addPass(Ogre::PASS_QUAD));

                    passQuad->setAllLoadActions(Ogre::LoadAction::DontCare);
                    passQuad->mMaterialName = (this->msaaLevel > 1) ? "Ogre/Depth/DownscaleMax_Subsample0" : "Ogre/Depth/DownscaleMax";
                    passQuad->addQuadTextureSource(0, "depthTexture");
                    passQuad->mProfilingId = "NOWA_Final_SSAO_DepthDownscale_Pass_Quad";
                }

                // 2. SSAO generation
                {
                    Ogre::CompositorTargetDef* targetDef = finalNodeDef->addTargetPass("ssaoTexture");

                    Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(targetDef->addPass(Ogre::PASS_QUAD));

                    passQuad->setAllLoadActions(Ogre::LoadAction::Clear);
                    passQuad->mClearColour[0] = Ogre::ColourValue::White;
                    passQuad->mMaterialName = "SSAO/HS";
                    passQuad->addQuadTextureSource(0, "depthTextureCopy");
                    passQuad->addQuadTextureSource(1, "gBufferNormals");
                    passQuad->mFrustumCorners = Ogre::CompositorPassQuadDef::VIEW_SPACE_CORNERS;
                    passQuad->mProfilingId = "NOWA_Final_SSAO_Generation_Pass_Quad";
                }

                // 3. Horizontal blur
                {
                    Ogre::CompositorTargetDef* targetDef = finalNodeDef->addTargetPass("blurTextureHorizontal");

                    Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(targetDef->addPass(Ogre::PASS_QUAD));

                    passQuad->setAllLoadActions(Ogre::LoadAction::DontCare);
                    passQuad->mMaterialName = "SSAO/BlurH";
                    passQuad->addQuadTextureSource(0, "ssaoTexture");
                    passQuad->addQuadTextureSource(1, "depthTextureCopy");
                    passQuad->mProfilingId = "NOWA_Final_SSAO_BlurH_Pass_Quad";
                }

                // 4. Vertical blur
                {
                    Ogre::CompositorTargetDef* targetDef = finalNodeDef->addTargetPass("blurTextureVertical");

                    Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(targetDef->addPass(Ogre::PASS_QUAD));

                    passQuad->setAllLoadActions(Ogre::LoadAction::DontCare);
                    passQuad->mMaterialName = "SSAO/BlurV";
                    passQuad->addQuadTextureSource(0, "blurTextureHorizontal");
                    passQuad->addQuadTextureSource(1, "depthTextureCopy");
                    passQuad->mProfilingId = "NOWA_Final_SSAO_BlurV_Pass_Quad";
                }
            }

            // rt_output target
            {
                Ogre::CompositorTargetDef* targetDef = finalNodeDef->addTargetPass("rt_output");

                if (true == this->useSSAO)
                {
                    // Apply SSAO directly
                    Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(targetDef->addPass(Ogre::PASS_QUAD));

                    passQuad->setAllLoadActions(Ogre::LoadAction::DontCare);
                    passQuad->mStoreActionDepth = Ogre::StoreAction::DontCare;
                    passQuad->mStoreActionStencil = Ogre::StoreAction::DontCare;
                    passQuad->mMaterialName = "SSAO/Apply";
                    passQuad->addQuadTextureSource(0, "blurTextureVertical");
                    passQuad->addQuadTextureSource(1, "rtN");
                    passQuad->mProfilingId = "NOWA_Final_SSAO_Apply_Pass_Quad";
                }
                else
                {
                    // Copy rtN to rt_output
                    Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(targetDef->addPass(Ogre::PASS_QUAD));

                    passQuad->setAllLoadActions(Ogre::LoadAction::DontCare);
                    passQuad->mMaterialName = "Ogre/Copy/4xFP32";
                    passQuad->mStoreActionDepth = Ogre::StoreAction::DontCare;
                    passQuad->mStoreActionStencil = Ogre::StoreAction::DontCare;
                    passQuad->addQuadTextureSource(0, "rtN");
                    passQuad->mProfilingId = "NOWA_Final_rtN_Pass_Quad";
                }

                // Objects in RENDER_QUEUE_ALWAYS_PRESENT (e.g. a speech bubble with 'Always Present'): drawn on the finished picture, after all
                // post effects. In the main scene pass the water volume pass distorted, fogged and streaked a speech bubble inside a waterfall,
                // because the bubble writes no depth and the water mask simply covered it. No depth test (the objects there do not depth check),
                // no shadows, no lights needed (unlit).
                {
                    Ogre::CompositorPassSceneDef* passScene = static_cast<Ogre::CompositorPassSceneDef*>(targetDef->addPass(Ogre::PASS_SCENE));

                    passScene->setAllLoadActions(Ogre::LoadAction::Load);
                    passScene->mLoadActionDepth = Ogre::LoadAction::Clear;
                    passScene->mLoadActionStencil = Ogre::LoadAction::Clear;
                    passScene->mStoreActionColour[0] = Ogre::StoreAction::Store;
                    passScene->mStoreActionDepth = Ogre::StoreAction::DontCare;
                    passScene->mStoreActionStencil = Ogre::StoreAction::DontCare;

                    passScene->mCameraName = this->cameraComponent->getCamera()->getName();
                    passScene->mIncludeOverlays = false;
                    passScene->mUpdateLodLists = false;
                    passScene->mGenNormalsGBuf = false;

                    // mLastRQ is exclusive -> exactly this one render queue
                    passScene->mFirstRQ = NOWA::RENDER_QUEUE_ALWAYS_PRESENT;
                    passScene->mLastRQ = static_cast<Ogre::uint8>(NOWA::RENDER_QUEUE_ALWAYS_PRESENT + 1u);

                    passScene->mProfilingId = "NOWA_Final_Always_Present_Pass_Scene";
                    // Not in a picture of createOrthographicScreenshot (no speech bubbles on a map)
                    passScene->mExecutionMask = WINDOW_ONLY_EXECUTION_MASK;
                }

                if (false == this->involvedInSplitScreen)
                {
                    Ogre::CompositorPassDef* passMyGUI = static_cast<Ogre::CompositorPassDef*>(targetDef->addPass(Ogre::PASS_CUSTOM, "MYGUI"));
                    passMyGUI->mProfilingId = "NOWA_Final_Render_MyGUI_Pass_Custom";
                    // Not in a picture of createOrthographicScreenshot (no HUD on a map)
                    passMyGUI->mExecutionMask = WINDOW_ONLY_EXECUTION_MASK;
                }
            }
        }
    }

    void WorkspaceBaseComponent::createDistortionNode(void)
    {
        if (true == this->useDistortion->getBool())
        {
            if (false == this->compositorManager->hasNodeDefinition(this->distortionNode))
            {
                NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
                {
                    Ogre::CompositorNodeDef* compositorNodeDefinition = compositorManager->addNodeDefinition(this->distortionNode);

                    // rt_output is the new in texture, instead of like in the script in 2 rt_output whichs is externally connected
                    Ogre::TextureDefinitionBase::TextureDefinition* distortionTexDef = compositorNodeDefinition->addTextureDefinition("rt_output");
                    distortionTexDef->width = 0.0f;  // target_width
                    distortionTexDef->height = 0.0f; // target_height
                    distortionTexDef->format = Ogre::PFG_RGBA16_FLOAT;
                    distortionTexDef->depthBufferFormat = Ogre::PFG_D32_FLOAT;
                    distortionTexDef->preferDepthTexture = true;
                    // Attention depth_pool?
                    distortionTexDef->depthBufferId = 2;
                    distortionTexDef->textureFlags = Ogre::TextureFlags::RenderToTexture;

                    compositorNodeDefinition->addTextureSourceName("rt0", 0, Ogre::TextureDefinitionBase::TEXTURE_INPUT);
                    compositorNodeDefinition->addTextureSourceName("rt_distortion", 1, Ogre::TextureDefinitionBase::TEXTURE_INPUT);

                    Ogre::RenderTargetViewDef* rtv = compositorNodeDefinition->addRenderTextureView("rt_output");
                    Ogre::RenderTargetViewEntry attachment;
                    attachment.textureName = "rt_output";
                    rtv->colourAttachments.push_back(attachment);

                    unsigned short numTargetPass = 1;
                    compositorNodeDefinition->setNumTargetPass(numTargetPass);

                    {
                        Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("rt_output");

                        // Render Quad
                        {
                            Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(targetDef->addPass(Ogre::PASS_QUAD));
                            passQuad->setAllLoadActions(Ogre::LoadAction::DontCare);
                            passQuad->mMaterialName = "Distortion/Quad";
                            passQuad->addQuadTextureSource(0, "rt0");
                            passQuad->addQuadTextureSource(1, "rt_distortion");

                            passQuad->mProfilingId = "NOWA_Distortion_Renter_Target_Pass_Quad";
                        }
                    }

                    compositorNodeDefinition->mapOutputChannel(0, "rt_output");
                    compositorNodeDefinition->mapOutputChannel(1, "rt0");
                };
                GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::createDistortionNode");
            }
        }
    }

    void WorkspaceBaseComponent::createUnderwaterNode(void)
    {
        // This node is only needed when an OceanComponent is active and the camera is underwater.
        if (false == this->canUseOcean || nullptr == this->oceanComponent)
        {
            return;
        }
        if (false == this->oceanComponent->isCameraUnderwater())
        {
            return;
        }
        if (this->underwaterNodeName.empty())
        {
            return;
        }

        if (true == this->compositorManager->hasNodeDefinition(this->underwaterNodeName))
        {
            this->compositorManager->removeNodeDefinition(this->underwaterNodeName);
        }

        Ogre::CompositorNodeDef* compositorNodeDefinition = compositorManager->addNodeDefinition(this->underwaterNodeName);

        // =========================================================================
        // INPUT CHANNELS - We need 2 inputs: rt0 (color) and depthTexture
        // =========================================================================
        unsigned int textureIndex = 0;
        compositorNodeDefinition->addTextureSourceName("rt0", textureIndex++, Ogre::TextureDefinitionBase::TEXTURE_INPUT);
        compositorNodeDefinition->addTextureSourceName("depthTexture", textureIndex++, Ogre::TextureDefinitionBase::TEXTURE_INPUT);

        // Output texture
        Ogre::TextureDefinitionBase::TextureDefinition* outTexDef = compositorNodeDefinition->addTextureDefinition("rt_output");
        outTexDef->width = 0.0f;  // target_width
        outTexDef->height = 0.0f; // target_height
        outTexDef->format = Ogre::PFG_RGBA16_FLOAT;
        outTexDef->textureFlags = Ogre::TextureFlags::RenderToTexture;

        // Add a RenderTargetViewDef for rt_output
        Ogre::RenderTargetViewDef* rtv = compositorNodeDefinition->addRenderTextureView("rt_output");
        Ogre::RenderTargetViewEntry attachment;
        attachment.textureName = "rt_output";
        rtv->colourAttachments.push_back(attachment);
        rtv->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH; // Post-process doesn't need depth

        compositorNodeDefinition->setNumTargetPass(1u);
        Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("rt_output");

        // Render Quad with underwater post-process
        {
            Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(targetDef->addPass(Ogre::PASS_QUAD));
            passQuad->setAllLoadActions(Ogre::LoadAction::DontCare);
            passQuad->mMaterialName = "Ocean/UnderwaterPost";

            // Texture inputs: rt0 (color) at slot 0, depthTexture at slot 1
            passQuad->addQuadTextureSource(0u, "rt0");
            passQuad->addQuadTextureSource(1u, "depthTexture");

            passQuad->mProfilingId = "NOWA_Underwater_Post_Pass_Quad";
        }

        // Output channel
        compositorNodeDefinition->setNumOutputChannels(1u);
        compositorNodeDefinition->mapOutputChannel(0u, "rt_output");

        // =========================================================================
        // SET projectionParams for depth linearization
        // =========================================================================
        this->underwaterMaterial = std::static_pointer_cast<Ogre::Material>(Ogre::MaterialManager::getSingleton().load("Ocean/UnderwaterPost", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME));

        if (false == this->underwaterMaterial.isNull())
        {
            Ogre::Pass* pass = this->underwaterMaterial->getTechnique(0)->getPass(0);
            Ogre::GpuProgramParametersSharedPtr psParams = pass->getFragmentProgramParameters();

            // Get projection params from camera - SAME AS SSAO!
            Ogre::Vector2 projectionAB = this->cameraComponent->getCamera()->getProjectionParamsAB();
            // The division keeps "linearDepth" in a normalized range
            projectionAB.y /= this->cameraComponent->getFarClipDistance();

            psParams->setNamedConstant("projectionParams", projectionAB);
        }
    }

    void WorkspaceBaseComponent::createWaterVolumeNode(void)
    {
        // RUNS ON RENDER THREAD (called from baseCreateWorkspace(), inside createWorkspace()'s render command).
        if (false == this->useWaterVolume->getBool() || true == this->waterVolumeNodeName.empty())
        {
            return;
        }

        if (true == this->compositorManager->hasNodeDefinition(this->waterVolumeNodeName))
        {
            this->compositorManager->removeNodeDefinition(this->waterVolumeNodeName);
        }

        Ogre::CompositorNodeDef* compositorNodeDefinition = this->compositorManager->addNodeDefinition(this->waterVolumeNodeName);

        // Inputs: 0 = scene colour (output of whatever precedes this node), 1 = rt_waterVolume, 2 = depthTexture
        compositorNodeDefinition->addTextureSourceName("rt_scene", 0, Ogre::TextureDefinitionBase::TEXTURE_INPUT);
        compositorNodeDefinition->addTextureSourceName("rt_waterVolume", 1, Ogre::TextureDefinitionBase::TEXTURE_INPUT);
        compositorNodeDefinition->addTextureSourceName("depthTexture", 2, Ogre::TextureDefinitionBase::TEXTURE_INPUT);

        Ogre::TextureDefinitionBase::TextureDefinition* outTexDef = compositorNodeDefinition->addTextureDefinition("rt_output");
        outTexDef->width = 0.0f;  // target_width
        outTexDef->height = 0.0f; // target_height
        outTexDef->format = Ogre::PFG_RGBA16_FLOAT;
        outTexDef->textureFlags = Ogre::TextureFlags::RenderToTexture;

        Ogre::RenderTargetViewDef* rtv = compositorNodeDefinition->addRenderTextureView("rt_output");
        Ogre::RenderTargetViewEntry attachment;
        attachment.textureName = "rt_output";
        rtv->colourAttachments.push_back(attachment);
        rtv->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH; // Fullscreen quad, no depth needed

        compositorNodeDefinition->setNumTargetPass(1u);
        Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("rt_output");

        {
            Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(targetDef->addPass(Ogre::PASS_QUAD));
            passQuad->setAllLoadActions(Ogre::LoadAction::DontCare);
            passQuad->mMaterialName = "WaterVolume/Quad";

            // Same slot order as the texture_units in WaterVolume.material
            passQuad->addQuadTextureSource(0u, "rt_scene");
            passQuad->addQuadTextureSource(1u, "rt_waterVolume");
            passQuad->addQuadTextureSource(2u, "depthTexture");

            passQuad->mProfilingId = "NOWA_Water_Volume_Pass_Quad";
        }

        compositorNodeDefinition->setNumOutputChannels(1u);
        compositorNodeDefinition->mapOutputChannel(0u, "rt_output");

        // Initial depth reconstruction params - kept up to date every frame in update(), same as the underwater ones.
        this->waterVolumeMaterial = std::static_pointer_cast<Ogre::Material>(Ogre::MaterialManager::getSingleton().load("WaterVolume/Quad", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME));

        if (false == this->waterVolumeMaterial.isNull())
        {
            Ogre::Pass* pass = this->waterVolumeMaterial->getTechnique(0)->getPass(0);
            Ogre::GpuProgramParametersSharedPtr psParams = pass->getFragmentProgramParameters();

            Ogre::Vector2 projectionAB = this->cameraComponent->getCamera()->getProjectionParamsAB();
            projectionAB.y /= this->cameraComponent->getFarClipDistance();

            psParams->setNamedConstant("projectionParams", projectionAB);

            const Ogre::Matrix4& projectionMatrix = this->cameraComponent->getCamera()->getProjectionMatrixWithRSDepth();
            psParams->setNamedConstant("depthLinearization", Ogre::Vector4(projectionMatrix[2][2], projectionMatrix[2][3], projectionMatrix[3][2], projectionMatrix[3][3]));
        }
    }

    void WorkspaceBaseComponent::createCustomVolumeNode(void)
    {
        // RUNS ON RENDER THREAD (called from baseCreateWorkspace(), inside createWorkspace()'s render command).
        if (false == this->useCustomVolume->getBool() || true == this->customVolumeNodeName.empty())
        {
            return;
        }

        if (true == this->compositorManager->hasNodeDefinition(this->customVolumeNodeName))
        {
            this->compositorManager->removeNodeDefinition(this->customVolumeNodeName);
        }

        Ogre::CompositorNodeDef* compositorNodeDefinition = this->compositorManager->addNodeDefinition(this->customVolumeNodeName);

        // Inputs: 0 = scene colour (output of whatever precedes this node), 1 = rt_customVolume. No depth needed: the volume item is
        // rendered with depth check against the scene depth, so geometry in front of it already cuts the mask.
        compositorNodeDefinition->addTextureSourceName("rt_scene", 0, Ogre::TextureDefinitionBase::TEXTURE_INPUT);
        compositorNodeDefinition->addTextureSourceName("rt_customVolume", 1, Ogre::TextureDefinitionBase::TEXTURE_INPUT);

        Ogre::TextureDefinitionBase::TextureDefinition* outTexDef = compositorNodeDefinition->addTextureDefinition("rt_output");
        outTexDef->width = 0.0f;  // target_width
        outTexDef->height = 0.0f; // target_height
        outTexDef->format = Ogre::PFG_RGBA16_FLOAT;
        outTexDef->textureFlags = Ogre::TextureFlags::RenderToTexture;

        Ogre::RenderTargetViewDef* rtv = compositorNodeDefinition->addRenderTextureView("rt_output");
        Ogre::RenderTargetViewEntry attachment;
        attachment.textureName = "rt_output";
        rtv->colourAttachments.push_back(attachment);
        rtv->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH; // Fullscreen quad, no depth needed

        compositorNodeDefinition->setNumTargetPass(1u);
        Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("rt_output");

        {
            Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(targetDef->addPass(Ogre::PASS_QUAD));
            passQuad->setAllLoadActions(Ogre::LoadAction::DontCare);
            passQuad->mMaterialName = "CustomVolume/Quad";

            // Same slot order as the texture_units in CustomVolume.material
            passQuad->addQuadTextureSource(0u, "rt_scene");
            passQuad->addQuadTextureSource(1u, "rt_customVolume");

            passQuad->mProfilingId = "NOWA_Custom_Volume_Pass_Quad";
        }

        compositorNodeDefinition->setNumOutputChannels(1u);
        compositorNodeDefinition->mapOutputChannel(0u, "rt_output");
    }

    void WorkspaceBaseComponent::setupEffectQueueRenderTarget(Ogre::CompositorNodeDef* compositorNodeDefinition, const Ogre::String& textureName)
    {
        Ogre::TextureDefinitionBase::TextureDefinition* texDef = compositorNodeDefinition->addTextureDefinition(textureName);
        texDef->width = 0.0f;  // target_width
        texDef->height = 0.0f; // target_height
        // Must match depthTexture exactly, since depthTexture is attached as this target's depth buffer below.
        // (The old rt_distortion ignored the super sampling factor - harmless only as long as it had its own depth pool.)
        texDef->widthFactor = this->superSampling->getReal();
        texDef->heightFactor = this->superSampling->getReal();
        texDef->format = Ogre::PFG_RGBA16_FLOAT;
        texDef->textureFlags = Ogre::TextureFlags::RenderToTexture;

        if (this->msaaLevel > 1)
        {
            // Sample count must match depthTexture as well. No MsaaExplicitResolve flag on purpose: Ogre then resolves
            // implicitly (StoreOrResolve in addEffectQueuePass()), so the later quad passes sample a regular texture.
            texDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
        }

        Ogre::RenderTargetViewDef* rtv = compositorNodeDefinition->addRenderTextureView(textureName);
        Ogre::RenderTargetViewEntry attachment;
        attachment.textureName = textureName;
        rtv->colourAttachments.push_back(attachment);

        // BUGFIX: previously rt_distortion used its own depth pool (depthBufferId = 2). In Ogre's Distortion sample
        // script rt0 and rt_distortion both use depth_pool 2, i.e. they SHARE one depth buffer - but here rt0 attaches
        // the explicit "depthTexture" instead, so pool 2 became a separate, empty depth buffer and effect objects were
        // never occluded by geometry in front of them. Attaching the very same depthTexture restores the intended
        // behaviour (effect datablocks use depth check on, depth write off).
        rtv->depthAttachment.textureName = "depthTexture";
    }

    void WorkspaceBaseComponent::addEffectQueuePass(Ogre::CompositorNodeDef* compositorNodeDefinition, const Ogre::String& textureName, Ogre::uint8 renderQueue, const Ogre::ColourValue& clearColour, const Ogre::String& profilingId)
    {
        Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass(textureName);

        Ogre::CompositorPassSceneDef* passScene = static_cast<Ogre::CompositorPassSceneDef*>(targetDef->addPass(Ogre::PASS_SCENE));

        passScene->mProfilingId = profilingId;

        // Clear colour only - the depth comes from the main scene passes and must be kept for occlusion.
        passScene->setAllLoadActions(Ogre::LoadAction::Clear);
        passScene->mLoadActionDepth = Ogre::LoadAction::Load;
        passScene->mLoadActionStencil = Ogre::LoadAction::Load;
        passScene->mClearColour[0] = clearColour;

        passScene->mStoreActionColour[0] = Ogre::StoreAction::StoreOrResolve;
        // depthTexture is sampled later (SSAO, underwater, water volume) - keep its contents.
        passScene->mStoreActionDepth = Ogre::StoreAction::Store;
        passScene->mStoreActionStencil = Ogre::StoreAction::DontCare;

        passScene->mCameraName = this->cameraComponent->getCamera()->getName();
        passScene->mUpdateLodLists = false;
        passScene->mIncludeOverlays = false;

        // mLastRQ is exclusive -> renders exactly this one render queue
        passScene->mFirstRQ = renderQueue;
        passScene->mLastRQ = static_cast<Ogre::uint8>(renderQueue + 1u);
    }

    // The Sky and Background workspaces render 2 .. 254 in one pass. RENDER_QUEUE_ALWAYS_PRESENT (251) lies in between and belongs to the final
    // composition node, so the main pass stops below it and this pass renders everything above it (gizmos etc.) with the same settings.
    static void addScenePassAboveAlwaysPresent(Ogre::CompositorTargetDef* targetDef, const Ogre::CompositorPassSceneDef* passScene)
    {
        Ogre::CompositorPassSceneDef* upperPass = static_cast<Ogre::CompositorPassSceneDef*>(targetDef->addPass(Ogre::PASS_SCENE));

        upperPass->mExposedTextures = passScene->mExposedTextures;
        upperPass->mIncludeOverlays = passScene->mIncludeOverlays;
        upperPass->mShadowNode = passScene->mShadowNode;
        // The first pass already rendered the shadow maps this frame
        upperPass->mShadowNodeRecalculation = Ogre::ShadowNodeRecalculation::SHADOW_NODE_REUSE;
        upperPass->mCameraName = passScene->mCameraName;
        upperPass->mGenNormalsGBuf = passScene->mGenNormalsGBuf;
        upperPass->mUpdateLodLists = false;
        upperPass->mIdentifier = passScene->mIdentifier;
        upperPass->mVisibilityMask = passScene->mVisibilityMask;

        upperPass->setAllLoadActions(Ogre::LoadAction::Load);
        for (size_t i = 0; i < OGRE_MAX_MULTIPLE_RENDER_TARGETS; ++i)
        {
            upperPass->mStoreActionColour[i] = passScene->mStoreActionColour[i];
        }
        upperPass->mStoreActionDepth = passScene->mStoreActionDepth;
        upperPass->mStoreActionStencil = passScene->mStoreActionStencil;

        upperPass->mProfilingId = passScene->mProfilingId + "_Above_Always_Present";

        // mLastRQ stays at its default (everything up to the end), like the former single pass
        upperPass->mFirstRQ = static_cast<Ogre::uint8>(NOWA::RENDER_QUEUE_ALWAYS_PRESENT + 1u);
    }

    void WorkspaceBaseComponent::splitScenePassAroundEffectQueues(Ogre::CompositorTargetDef* targetDef, Ogre::CompositorPassSceneDef* passScene)
    {
        // BUGFIX: the merged main scene pass covers the effect render queues as well, so DistortionComponent objects
        // (and now WaterVolumeComponent / CustomVolumeComponent objects) were ALSO drawn visibly into rt0, not only into their effect target.
        // Ogre's own Distortion sample stops the main pass at rq_last 16 for exactly this reason.
        // Only split when an effect is actually used, so the single merged pass (and its performance) stays otherwise.
        if (false == this->useDistortion->getBool() && false == this->useWaterVolume->getBool() && false == this->useCustomVolume->getBool())
        {
            return;
        }

        // mFirstRQ inclusive, mLastRQ exclusive
        if (passScene->mFirstRQ > DISTORTION_RENDER_QUEUE || passScene->mLastRQ <= CUSTOM_VOLUME_RENDER_QUEUE)
        {
            return;
        }

        const Ogre::uint8 originalLastRQ = passScene->mLastRQ;

        // First part: everything before the effect queues
        passScene->mLastRQ = DISTORTION_RENDER_QUEUE;

        // Second part: everything after the effect queues, appended directly after the first part (callers invoke this
        // right after configuring the main pass, before any further passes such as the PCC overlay pass are added).
        Ogre::CompositorPassSceneDef* restPass = static_cast<Ogre::CompositorPassSceneDef*>(targetDef->addPass(Ogre::PASS_SCENE));

        restPass->mExposedTextures = passScene->mExposedTextures;
        restPass->mIncludeOverlays = passScene->mIncludeOverlays;
        restPass->mShadowNode = passScene->mShadowNode;
        // The first part already rendered/recalculated the shadow maps this frame
        restPass->mShadowNodeRecalculation = Ogre::ShadowNodeRecalculation::SHADOW_NODE_REUSE;
        restPass->mCameraName = passScene->mCameraName;
        restPass->mGenNormalsGBuf = passScene->mGenNormalsGBuf;
        // LOD lists are updated per render queue range, so the second range needs its own update as well
        restPass->mUpdateLodLists = passScene->mUpdateLodLists;
        restPass->mIdentifier = passScene->mIdentifier;
        restPass->mVisibilityMask = passScene->mVisibilityMask;

        // Note: deliberately NOT mReuseCullData - culling is done per render queue range, so reusing the first part's
        // cull data would leave every render queue after the effect queues empty.

        restPass->setAllLoadActions(Ogre::LoadAction::Load);
        for (size_t i = 0; i < OGRE_MAX_MULTIPLE_RENDER_TARGETS; ++i)
        {
            restPass->mStoreActionColour[i] = passScene->mStoreActionColour[i];
        }
        restPass->mStoreActionDepth = passScene->mStoreActionDepth;
        restPass->mStoreActionStencil = passScene->mStoreActionStencil;

        restPass->mProfilingId = passScene->mProfilingId + "_After_Effect_Queues";

        restPass->mFirstRQ = static_cast<Ogre::uint8>(CUSTOM_VOLUME_RENDER_QUEUE + 1u);
        restPass->mLastRQ = originalLastRQ;
    }

    void WorkspaceBaseComponent::connectPostSceneEffects(Ogre::CompositorWorkspaceDef* workspaceDef, const Ogre::IdString& sourceNodeName, unsigned short channelDepthTexture, unsigned short channelWaterVolume, unsigned short channelCustomVolume,
        bool oceanUnderwater)
    {
        Ogre::IdString currentNodeName = sourceNodeName;

        // Ocean underwater (3D, camera below the ocean surface) - unchanged behaviour
        if (true == oceanUnderwater)
        {
            workspaceDef->connect(currentNodeName, 0, this->underwaterNodeName, 0);
            workspaceDef->connect(this->renderingNodeName, channelDepthTexture, this->underwaterNodeName, 1);
            currentNodeName = this->underwaterNodeName;
        }

        // Water volumes (regions, like distortion). Guarded by the node definition, because a WorkspaceCustomComponent
        // never runs baseCreateWorkspace() and therefore never creates this node.
        if (true == this->useWaterVolume->getBool() && true == this->compositorManager->hasNodeDefinition(this->waterVolumeNodeName))
        {
            workspaceDef->connect(currentNodeName, 0, this->waterVolumeNodeName, 0);
            workspaceDef->connect(this->renderingNodeName, channelWaterVolume, this->waterVolumeNodeName, 1);
            workspaceDef->connect(this->renderingNodeName, channelDepthTexture, this->waterVolumeNodeName, 2);
            currentNodeName = this->waterVolumeNodeName;
        }

        // Custom volumes, after the water volumes. Guarded by the node definition for the same reason.
        if (true == this->useCustomVolume->getBool() && true == this->compositorManager->hasNodeDefinition(this->customVolumeNodeName))
        {
            workspaceDef->connect(currentNodeName, 0, this->customVolumeNodeName, 0);
            workspaceDef->connect(this->renderingNodeName, channelCustomVolume, this->customVolumeNodeName, 1);
            currentNodeName = this->customVolumeNodeName;
        }

        workspaceDef->connect(currentNodeName, 0, this->finalRenderingNodeName, 1);
    }

    void WorkspaceBaseComponent::addWorkspace(Ogre::CompositorWorkspaceDef* workspaceDef)
    {
        // Threadsafe from the outside
        if (true == this->externalChannels.empty())
        {
            this->externalChannels.resize(1);
            this->externalChannels[0] = Core::getSingletonPtr()->getOgreRenderWindow()->getTexture();
        }

        if (false == this->customExternalChannels.empty() && true == this->involvedInSplitScreen)
        {
            size_t priorCount = 0;
            // Note: Just eat the Core::getSingletonPtr()->getOgreRenderWindow()->getTexture(), because its surely used differently via customExternalChannels, but take all other existing channels, (e.g. cubeMap, terra etc.)
            if (this->externalChannels.size() > 0)
            {
                priorCount = this->externalChannels.size() - 1;
            }
            this->externalChannels.resize(priorCount + this->customExternalChannels.size());
            for (size_t i = 0; i < this->customExternalChannels.size(); i++)
            {
                if (i >= priorCount)
                {
                    this->externalChannels[i] = this->customExternalChannels[i];
                }
            }
        }

        int position = -1;

        if (true == this->involvedInSplitScreen)
        {
            position = 0;
        }
        // PSSM split padding is only read when the shadow node is instantiated, so the definition must be current BEFORE the workspace exists.
        this->updateShadowGlobalBias();

        this->workspace =
            AppStateManager::getSingletonPtr()->getWorkspaceModule()->getCompositorManager()->addWorkspace(this->gameObjectPtr->getSceneManager(), this->externalChannels, this->cameraComponent->getCamera(), this->workspaceName, true, position);
    }

    Ogre::String WorkspaceBaseComponent::getDistortionNode(void) const
    {
        return this->distortionNode;
    }

    Ogre::String WorkspaceBaseComponent::getUnderwaterNode(void) const
    {
        return this->underwaterNodeName;
    }

    void WorkspaceBaseComponent::changeBackgroundColor(const Ogre::ColourValue& backgroundColor)
    {
        // Attention: Does not work, because clearDef->mColourValue = backgroundColor; is no more available
        if (nullptr == this->workspace)
        {
            return;
        }

        Ogre::CompositorManager2::CompositorNodeDefMap nodeDefinitions = this->compositorManager->getNodeDefinitions();
        Ogre::CompositorNodeDef* nodeDef;
        Ogre::CompositorTargetDef* targetDef;
        Ogre::CompositorPassDef* passDef;
        Ogre::CompositorPassClearDef* clearDef;

        bool foundPass = false;
        for (auto it = nodeDefinitions.cbegin(); it != nodeDefinitions.cend(); ++it)
        {
            nodeDef = it->second;
            if (nodeDef)
            {
                if (nodeDef->getNumTargetPasses() > 0)
                {
                    targetDef = nodeDef->getTargetPass(0);
                    Ogre::CompositorPassDefVec passDefs = targetDef->getCompositorPasses();
                    Ogre::CompositorPassDefVec::const_iterator iterPass;
                    Ogre::CompositorPassDefVec::const_iterator iterPassStart = passDefs.begin();
                    Ogre::CompositorPassDefVec::const_iterator iterPassEnd = passDefs.end();
                    for (iterPass = iterPassStart; iterPass != iterPassEnd; ++iterPass)
                    {
                        passDef = *iterPass;
                        if (Ogre::PASS_CLEAR == passDef->getType())
                        {
                            clearDef = static_cast<Ogre::CompositorPassClearDef*>(passDef);
                            // Attention: Is this correct?
                            for (unsigned short i = 0; i < OGRE_MAX_MULTIPLE_RENDER_TARGETS; i++)
                            {
                                passDef->mClearColour[i] = backgroundColor;
                                // clearDef->mColourValue = backgroundColor;
                            }
                            foundPass = true;
                        }
                    }
                }
            }
        }

        if (true == foundPass)
        {
            this->createWorkspace();
        }
    }

    unsigned char WorkspaceBaseComponent::getMSAA(void)
    {
        const Ogre::RenderSystemCapabilities* caps = Core::getSingletonPtr()->getOgreRoot()->getRenderSystem()->getCapabilities();

        // If MSAA is set more than default in ogre.cfg and graphics card has (MultiSampleAntiAliasing) support, use it!
        // Possible values are 1,2,4,8
        // 1 is used when its disabled
        unsigned int multiSample = Core::getSingletonPtr()->getOgreRenderWindow()->getSampleDescription().getColourSamples();
        if (multiSample > 1u && caps->hasCapability(Ogre::RSC_EXPLICIT_FSAA_RESOLVE))
        {
            return multiSample;
        }

        return 1u;
    }

    void WorkspaceBaseComponent::initializeHdr(Ogre::uint8 fsaa)
    {
        if (false == this->useHdr)
        {
            return;
        }

        if (fsaa <= 1)
        {
            return;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, fsaa]()
        {
            Ogre::String preprocessorDefines = "MSAA_INITIALIZED=1,";

            preprocessorDefines += "MSAA_SUBSAMPLE_WEIGHT=";
            preprocessorDefines += Ogre::StringConverter::toString(1.0f / (float)fsaa);
            preprocessorDefines += ",MSAA_NUM_SUBSAMPLES=";
            preprocessorDefines += Ogre::StringConverter::toString(fsaa);

            Ogre::MaterialPtr material = Ogre::MaterialManager::getSingleton().load("HDR/Resolve_4xFP32_HDR_Box", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME).staticCast<Ogre::Material>();

            Ogre::Pass* pass = material->getTechnique(0)->getPass(0);

            Ogre::GpuProgram* shader = 0;
            Ogre::GpuProgramParametersSharedPtr oldParams;

            // Save old manual & auto params
            oldParams = pass->getFragmentProgramParameters();
            // Retrieve the HLSL/GLSL/Metal shader and rebuild it with the right settings.
            shader = pass->getFragmentProgram()->_getBindingDelegate();
            shader->setParameter("preprocessor_defines", preprocessorDefines);
            pass->getFragmentProgram()->reload();
            // Restore manual & auto params to the newly compiled shader
            pass->getFragmentProgramParameters()->copyConstantsFrom(*oldParams);
        };
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::initializeHdr");
    }

    void WorkspaceBaseComponent::initializeSmaa(PresetQuality quality, EdgeDetectionMode edgeDetectionMode)
    {
        const Ogre::RenderSystemCapabilities* caps = Ogre::Root::getSingletonPtr()->getRenderSystem()->getCapabilities();
        Ogre::String materialNames[3] = {"SMAA/EdgeDetection", "SMAA/BlendingWeightCalculation", "SMAA/NeighborhoodBlending"};

        Ogre::String preprocessorDefines = "SMAA_INITIALIZED=1,";

        switch (quality)
        {
        case SMAA_PRESET_LOW:
            preprocessorDefines += "SMAA_PRESET_LOW=1,";
            break;
        case SMAA_PRESET_MEDIUM:
            preprocessorDefines += "SMAA_PRESET_MEDIUM=1,";
            break;
        case SMAA_PRESET_HIGH:
            preprocessorDefines += "SMAA_PRESET_HIGH=1,";
            break;
        case SMAA_PRESET_ULTRA:
            preprocessorDefines += "SMAA_PRESET_ULTRA=1,";
            break;
        }

        // Actually these macros (EdgeDetectionMode) only
        // affect pixel shader SMAA/EdgeDetection_ps
        switch (edgeDetectionMode)
        {
        case EdgeDetectionDepth:
            OGRE_EXCEPT(Ogre::Exception::ERR_NOT_IMPLEMENTED, "EdgeDetectionDepth not implemented.", "SmaaUtils::initialize");
            break;
        case EdgeDetectionLuma:
            preprocessorDefines += "SMAA_EDGE_DETECTION_MODE=1,";
            break;
        case EdgeDetectionColor:
            preprocessorDefines += "SMAA_EDGE_DETECTION_MODE=2,";
            break;
        }

        if (caps->isShaderProfileSupported("ps_4_1"))
        {
            preprocessorDefines += "SMAA_HLSL_4_1=1,";
        }
        else if (caps->isShaderProfileSupported("ps_4_0"))
        {
            preprocessorDefines += "SMAA_HLSL_4=1,";
        }
        else if (caps->isShaderProfileSupported("glsl410") || caps->isShaderProfileSupported("glslvk"))
        {
            preprocessorDefines += "SMAA_GLSL_4=1,";
        }
        else if (caps->isShaderProfileSupported("glsl330"))
        {
            preprocessorDefines += "SMAA_GLSL_3=1,";
        }

        for (size_t i = 0; i < sizeof(materialNames) / sizeof(materialNames[0]); ++i)
        {
            Ogre::MaterialPtr material = Ogre::MaterialManager::getSingleton().load(materialNames[i], Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME).staticCast<Ogre::Material>();

            Ogre::Pass* pass = material->getTechnique(0)->getPass(0);

            Ogre::GpuProgram* shader = 0;
            Ogre::GpuProgramParametersSharedPtr oldParams;

            // Save old manual & auto params
            oldParams = pass->getVertexProgramParameters();
            // Retrieve the HLSL/GLSL/Metal shader and rebuild it with the right settings.
            shader = pass->getVertexProgram()->_getBindingDelegate();
            shader->setParameter("preprocessor_defines", preprocessorDefines);
            pass->getVertexProgram()->reload();
            // Restore manual & auto params to the newly compiled shader
            pass->getVertexProgramParameters()->copyConstantsFrom(*oldParams);

            // Save old manual & auto params
            oldParams = pass->getFragmentProgramParameters();
            // Retrieve the HLSL/GLSL/Metal shader and rebuild it with the right settings.
            shader = pass->getFragmentProgram()->_getBindingDelegate();
            shader->setParameter("preprocessor_defines", preprocessorDefines);
            pass->getFragmentProgram()->reload();
            // Restore manual & auto params to the newly compiled shader
            pass->getFragmentProgramParameters()->copyConstantsFrom(*oldParams);
        }
    }

    void WorkspaceBaseComponent::resetReflectionForAllEntities(void)
    {
        // Threadsafe from the outside
        Ogre::TextureGpuManager* hlmsTextureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();

        auto gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();
        for (auto it = gameObjects->begin(); it != gameObjects->end(); ++it)
        {
            auto gameObjectPtr = it->second;
            if (nullptr != gameObjectPtr)
            {
                if (true == gameObjectPtr->getUseReflection())
                {

                    Ogre::Item* item = gameObjectPtr->getMovableObject<Ogre::Item>();
                    if (nullptr != item)
                    {
                        for (size_t i = 0; i < item->getNumSubItems(); i++)
                        {
                            Ogre::HlmsPbsDatablock* pbsDatablock = dynamic_cast<Ogre::HlmsPbsDatablock*>(item->getSubItem(i)->getDatablock());
                            if (nullptr != pbsDatablock)
                            {
                                // DynamicCubemap
                                auto reflectionTexture = pbsDatablock->getTexture(Ogre::PbsTextureTypes::PBSM_REFLECTION);
                                if (nullptr != reflectionTexture)
                                {
                                    pbsDatablock->setTexture(static_cast<Ogre::uint8>(Ogre::PBSM_REFLECTION), nullptr);
                                    this->setDataBlockPbsReflectionTextureName(gameObjectPtr.get(), "");
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    void WorkspaceBaseComponent::setDataBlockPbsReflectionTextureName(GameObject* gameObject, const Ogre::String& textureName)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, gameObject, textureName]()
        {
            unsigned int i = 0;
            boost::shared_ptr<DatablockPbsComponent> datablockPbsCompPtr = nullptr;
            do
            {
                datablockPbsCompPtr = NOWA::makeStrongPtr(gameObject->getComponentWithOccurrence<DatablockPbsComponent>(i));
                if (nullptr != datablockPbsCompPtr)
                {
                    datablockPbsCompPtr->setReflectionTextureName(textureName);
                    i++;
                }
            } while (nullptr != datablockPbsCompPtr);
        };
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::setDataBlockPbsReflectionTextureName");
    }

    void WorkspaceBaseComponent::setPlanarMaxReflections(unsigned long gameObjectId, bool useAccurateLighting, unsigned int width, unsigned int height, bool withMipmaps, bool useMipmapMethodCompute, const Ogre::Vector3& position,
        const Ogre::Quaternion& orientation, const Ogre::Vector2& mirrorSize)
    {
        if (nullptr != this->planarReflections && false == this->planarReflectionReflectiveWorkspaceName.empty())
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, gameObjectId, useAccurateLighting, width, height, withMipmaps, useMipmapMethodCompute, position, orientation, mirrorSize]()
            {
                if (nullptr == this->planarReflections)
                {
                    return;
                }

                for (size_t i = 0; i < this->planarReflectionActors.size(); i++)
                {
                    if (std::get<0>(this->planarReflectionActors[i]) == gameObjectId)
                    {
                        Ogre::PlanarReflectionActor* actor = std::get<2>(this->planarReflectionActors[i]);
                        actor->setPlane(position, mirrorSize, orientation);
                    }
                }

                // One active actor slot (render texture and reflection workspace) per mirror. Formerly the index of this mirror was used, so a second mirror
                // shrank the slots back to one.
                if (false == this->planarReflectionActors.empty())
                {
                    const Ogre::uint8 maxActiveActors = static_cast<Ogre::uint8>(std::min(this->planarReflectionActors.size(), static_cast<size_t>(127)));
                    if (this->planarReflections->getMaxActiveActors() != maxActiveActors)
                    {
                        this->planarReflections->setMaxActiveActors(maxActiveActors, this->planarReflectionReflectiveWorkspaceName, useAccurateLighting, width, height, withMipmaps, this->getPlanarReflectionPixelFormat(), useMipmapMethodCompute);
                    }
                }

                this->updatePbsPlanarReflections();
            };
            GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::setPlanarMaxReflections");
        }
    }

    void WorkspaceBaseComponent::addPlanarReflectionsActor(unsigned long gameObjectId, bool useAccurateLighting, unsigned int width, unsigned int height, bool withMipmaps, bool useMipmapMethodCompute, const Ogre::Vector3& position,
        const Ogre::Quaternion& orientation, const Ogre::Vector2& mirrorSize)
    {
        if (nullptr != this->planarReflections && false == this->planarReflectionReflectiveWorkspaceName.empty())
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, gameObjectId, useAccurateLighting, width, height, withMipmaps, useMipmapMethodCompute, position, orientation, mirrorSize]()
            {
                if (nullptr == this->planarReflections)
                {
                    return;
                }

                bool foundGameObjectId = false;
                for (size_t i = 0; i < this->planarReflectionActors.size(); i++)
                {
                    if (std::get<0>(this->planarReflectionActors[i]) == gameObjectId)
                    {
                        // Already registered: only the plane
                        foundGameObjectId = true;
                        Ogre::PlanarReflectionActor* actor = std::get<2>(this->planarReflectionActors[i]);
                        actor->setPlane(position, mirrorSize, orientation);
                    }
                }

                if (false == foundGameObjectId)
                {
                    Ogre::PlanarReflectionActor* actor = this->planarReflections->addActor(Ogre::PlanarReflectionActor(position, mirrorSize, orientation));

                    // Make sure it's always activated (i.e. always win against other actors) unless it's not visible by the camera.
                    actor->mActivationPriority = 0;
                    this->planarReflectionActors.emplace_back(gameObjectId, static_cast<unsigned int>(this->planarReflectionActors.size() + 1), actor);
                }

                // One active actor slot (render texture and reflection workspace) per mirror
                const Ogre::uint8 maxActiveActors = static_cast<Ogre::uint8>(std::min(this->planarReflectionActors.size(), static_cast<size_t>(127)));
                if (this->planarReflections->getMaxActiveActors() != maxActiveActors)
                {
                    this->planarReflections->setMaxActiveActors(maxActiveActors, this->planarReflectionReflectiveWorkspaceName, useAccurateLighting, width, height, withMipmaps, this->getPlanarReflectionPixelFormat(), useMipmapMethodCompute);
                }

                this->updatePbsPlanarReflections();
            };
            GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::addPlanarReflectionsActor");
        }
    }

    void WorkspaceBaseComponent::removePlanarReflectionsActor(unsigned long gameObjectId)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, gameObjectId]()
        {
            if (nullptr == this->planarReflections)
            {
                this->planarReflectionActors.clear();
                return;
            }

            for (size_t i = 0; i < this->planarReflectionActors.size();)
            {
                if (std::get<0>(this->planarReflectionActors[i]) == gameObjectId)
                {
                    Ogre::PlanarReflectionActor* actor = std::get<2>(this->planarReflectionActors[i]);
                    this->planarReflections->destroyActor(actor);
                    this->planarReflectionActors.erase(this->planarReflectionActors.begin() + i);
                }
                else
                {
                    i++;
                }
            }

            // No mirror left: HlmsPbs must not use the planar reflections any more (see updatePbsPlanarReflections), the slots are freed.
            // The other parameters are only used when enlarging.
            const Ogre::uint8 maxActiveActors = static_cast<Ogre::uint8>(std::min(this->planarReflectionActors.size(), static_cast<size_t>(127)));
            if (this->planarReflections->getMaxActiveActors() > maxActiveActors)
            {
                this->planarReflections->setMaxActiveActors(maxActiveActors, this->planarReflectionReflectiveWorkspaceName, false, 1u, 1u, false, this->getPlanarReflectionPixelFormat(), false);
            }

            this->updatePbsPlanarReflections();
        };
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::removePlanarReflectionsActor");
    }

    Ogre::PixelFormatGpu WorkspaceBaseComponent::getPlanarReflectionPixelFormat(void) const
    {
        // With HDR the lit scene has values far above 1 (e.g. sun power 30), they are only brought down by the tone mapping of the main
        // workspace. An 8 bit reflection texture clamps them to 1: the mirror was plain white. A float texture keeps the HDR values,
        // the mirror goes through the same tone mapping as the rest of the scene.
        if (true == this->useHdr)
        {
            return Ogre::PFG_RGBA16_FLOAT;
        }
        return Ogre::PFG_RGBA8_UNORM_SRGB;
    }

    void WorkspaceBaseComponent::updatePbsPlanarReflections(void)
    {
        if (nullptr == this->pbs)
        {
            return;
        }

        if (nullptr != this->planarReflections && this->planarReflections->getMaxActiveActors() > 0)
        {
            this->pbs->setPlanarReflections(this->planarReflections);
        }
        else if (nullptr != this->planarReflections && this->pbs->getPlanarReflections() == this->planarReflections)
        {
            this->pbs->setPlanarReflections(nullptr);
        }
    }

    void WorkspaceBaseComponent::connectPlanarReflectionMirrors(void)
    {
        auto gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();
        for (auto it = gameObjects->begin(); it != gameObjects->end(); ++it)
        {
            if (nullptr != it->second)
            {
                auto planarReflectionCompPtr = NOWA::makeStrongPtr(it->second->getComponent<PlanarReflectionComponent>());
                if (nullptr != planarReflectionCompPtr)
                {
                    planarReflectionCompPtr->connectToPlanarReflections();
                }
            }
        }
    }

    void WorkspaceBaseComponent::setBackgroundColor(const Ogre::Vector3& backgroundColor)
    {
        if (false == MathHelper::getInstance()->vector3Equals(backgroundColor, this->oldBackgroundColor))
        {
            this->backgroundColor->setValue(backgroundColor);
            this->oldBackgroundColor = backgroundColor;

            Ogre::ColourValue color(backgroundColor.x, backgroundColor.y, backgroundColor.z);
            this->changeBackgroundColor(color);
        }
    }

    Ogre::Vector3 WorkspaceBaseComponent::getBackgroundColor(void) const
    {
        return this->backgroundColor->getVector3();
    }

    void WorkspaceBaseComponent::setViewportRect(const Ogre::Vector4& viewportRect)
    {
        this->viewportRect->setValue(viewportRect);

        // this->changeViewportRect(0, viewportRect);

        // The HDR luminance measurement must track the active viewport region,
        // otherwise the black areas outside the viewport are averaged into the
        // scene luminance and poison the auto exposure. The HdrEffectComponent
        // (plugin) listens to this event and re-applies all current values,
        // including the luminance measurement window.
        if (true == this->useHdr)
        {
            boost::shared_ptr<EventDataHdrActivated> eventDataHdrActivated(new EventDataHdrActivated(this->gameObjectPtr->getId(), true));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataHdrActivated);
        }
    }

    Ogre::Vector4 WorkspaceBaseComponent::getViewportRect(void) const
    {
        return this->viewportRect->getVector4();
    }

    void WorkspaceBaseComponent::setSuperSampling(Ogre::Real superSampling)
    {
        if (this->superSampling->getReal() == superSampling)
        {
            return;
        }

        if (superSampling <= 0.0f)
        {
            superSampling = 1.0f;
        }

        this->superSampling->setValue(superSampling);

        this->oceanUnderwaterActive = this->canUseOcean && this->oceanComponent && this->oceanComponent->isCameraUnderwater();

        this->createWorkspace();
    }

    Ogre::Real WorkspaceBaseComponent::getSuperSampling(void) const
    {
        return this->superSampling->getReal();
    }

    void WorkspaceBaseComponent::setUseHdr(bool useHdr)
    {
        if (this->useHdr == useHdr)
        {
            return;
        }
        this->useHdr = useHdr;

        // Note: createWorkspace() sends EventDataHdrActivated with the current HDR state, once the new workspace exists.
        // The HdrEffectComponent reacts on that event, so no additional event is sent here.
        this->createWorkspace();
    }

    bool WorkspaceBaseComponent::getUseHdr(void) const
    {
        return this->useHdr;
    }

    void WorkspaceBaseComponent::setUseReflection(bool useReflection)
    {
        if (false == useReflection)
        {
            this->canUseReflection = false;
            this->reflectionCameraGameObjectId->setValue(static_cast<unsigned long>(0));
        }

        if (this->useReflection->getBool() == useReflection)
        {
            return;
        }
        this->useReflection->setValue(useReflection);

        this->reflectionCameraGameObjectId->setVisible(useReflection);

        this->createWorkspace();
    }

    bool WorkspaceBaseComponent::getUseReflection(void) const
    {
        return this->useReflection->getBool();
    }

    void WorkspaceBaseComponent::setUseSSAO(bool useSSAO)
    {
        if (true == useSSAO)
        {
            this->createSSAONoiseTexture();
        }

        if (this->useSSAO == useSSAO)
        {
            return;
        }

        this->useSSAO = useSSAO;

        this->createWorkspace();
    }

    bool WorkspaceBaseComponent::getUseSSAO(void) const
    {
        return this->useSSAO;
    }

    void WorkspaceBaseComponent::setUseDistortion(bool useDistortion)
    {
        if (this->useDistortion->getBool() == useDistortion)
        {
            return;
        }

        this->useDistortion->setValue(useDistortion);

        this->createWorkspace();
    }

    bool WorkspaceBaseComponent::getUseDistortion(void) const
    {
        return this->useDistortion->getBool();
    }

    void WorkspaceBaseComponent::setUseWaterVolume(bool useWaterVolume)
    {
        if (this->useWaterVolume->getBool() == useWaterVolume)
        {
            return;
        }

        this->useWaterVolume->setValue(useWaterVolume);

        this->createWorkspace();
    }

    bool WorkspaceBaseComponent::getUseWaterVolume(void) const
    {
        return this->useWaterVolume->getBool();
    }

    void WorkspaceBaseComponent::setUseCustomVolume(bool useCustomVolume)
    {
        if (this->useCustomVolume->getBool() == useCustomVolume)
        {
            return;
        }

        this->useCustomVolume->setValue(useCustomVolume);

        this->createWorkspace();
    }

    bool WorkspaceBaseComponent::getUseCustomVolume(void) const
    {
        return this->useCustomVolume->getBool();
    }

    void WorkspaceBaseComponent::setUseMSAA(bool useMSAA)
    {
        if (this->useMSAA->getBool() == useMSAA)
        {
            return;
        }

        this->useMSAA->setValue(useMSAA);

        this->createWorkspace();
    }

    bool WorkspaceBaseComponent::getUseMSAA(void) const
    {
        return this->useMSAA->getBool();
    }

    void WorkspaceBaseComponent::setUsePlanarReflection(bool usePlanarReflection)
    {
        if (this->usePlanarReflection->getBool() == usePlanarReflection)
        {
            return;
        }

        this->usePlanarReflection->setValue(usePlanarReflection);

        bool hasAnyMirror = false;

        if (true == usePlanarReflection)
        {
            hasAnyMirror = this->hasAnyMirrorForPlanarReflections();
        }

        if (false == usePlanarReflection || hasAnyMirror)
        {
            this->createWorkspace();
        }
    }

    bool WorkspaceBaseComponent::getUsePlanarReflection(void) const
    {
        return this->usePlanarReflection->getBool();
    }

    void WorkspaceBaseComponent::setUseTerra(bool useTerra)
    {
        if (this->useTerra == useTerra)
        {
            return;
        }
        this->useTerra = useTerra;

        this->createWorkspace();
    }

    bool WorkspaceBaseComponent::getUseTerra(void) const
    {
        return this->useTerra;
    }

    void WorkspaceBaseComponent::setUseOcean(bool useOcean, OceanComponent* oceanComponent)
    {
        if (true == useOcean)
        {
            this->oceanComponent = oceanComponent;
        }
        else
        {
            this->oceanComponent = nullptr;
        }

        if (this->useOcean == useOcean)
        {
            return;
        }
        this->useOcean = useOcean;

        this->createWorkspace();
    }

    Ogre::ParallaxCorrectedCubemapAuto* WorkspaceBaseComponent::getParallaxCorrectedCubemap(void) const
    {
        return this->parallaxCorrectedCubemap;
    }

    void WorkspaceBaseComponent::setParallaxCorrectedCubemap(Ogre::ParallaxCorrectedCubemapAuto* pcc)
    {
        this->parallaxCorrectedCubemap = pcc;
    }

    void WorkspaceBaseComponent::createSSAONoiseTexture(void)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            // We need to create SSAO kernel samples and noise texture
            // Generate kernel samples first
            float kernelSamples[64][4];
            for (size_t i = 0; i < 64u; ++i)
            {
                Ogre::Vector3 sample = Ogre::Vector3(Ogre::Math::RangeRandom(-1.0f, 1.0f), Ogre::Math::RangeRandom(-1.0f, 1.0f), Ogre::Math::RangeRandom(0.0f, 1.0f));

                sample.normalise();

                float scale = (float)i / 64.0f;
                scale = Ogre::Math::lerp(0.3f, 1.0f, scale * scale);
                sample = sample * scale;

                kernelSamples[i][0] = sample.x;
                kernelSamples[i][1] = sample.y;
                kernelSamples[i][2] = sample.z;
                kernelSamples[i][3] = 1.0f;
            }

            // Next generate noise texture
            Ogre::Root* root = Core::getSingletonPtr()->getOgreRoot();
            Ogre::TextureGpuManager* textureManager = root->getRenderSystem()->getTextureGpuManager();

            Ogre::TextureGpu* noiseTexture = nullptr;

            if (false == textureManager->hasTextureResource("noiseTexture", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME))
            {
                noiseTexture = textureManager->createTexture("noiseTexture", Ogre::GpuPageOutStrategy::SaveToSystemRam, 0, Ogre::TextureTypes::Type2D);
                noiseTexture->setResolution(2u, 2u);
                noiseTexture->setPixelFormat(Ogre::PFG_RGBA8_SNORM);
                noiseTexture->_transitionTo(Ogre::GpuResidency::Resident, (Ogre::uint8*)0);
                noiseTexture->_setNextResidencyStatus(Ogre::GpuResidency::Resident);

                Ogre::StagingTexture* stagingTexture = textureManager->getStagingTexture(2u, 2u, 1u, 1u, Ogre::PFG_RGBA8_SNORM);
                stagingTexture->startMapRegion();
                Ogre::TextureBox texBox = stagingTexture->mapRegion(2u, 2u, 1u, 1u, Ogre::PFG_RGBA8_SNORM);

                for (size_t j = 0; j < texBox.height; ++j)
                {
                    for (size_t i = 0; i < texBox.width; ++i)
                    {
                        Ogre::Vector3 noise = Ogre::Vector3(Ogre::Math::RangeRandom(-1.0f, 1.0f), Ogre::Math::RangeRandom(-1.0f, 1.0f), 0.0f);
                        noise.normalise();

                        Ogre::uint8* pixelData = reinterpret_cast<Ogre::uint8*>(texBox.at(i, j, 0));
                        pixelData[0] = Ogre::Bitwise::floatToSnorm8(noise.x);
                        pixelData[1] = Ogre::Bitwise::floatToSnorm8(noise.y);
                        pixelData[2] = Ogre::Bitwise::floatToSnorm8(noise.z);
                        pixelData[3] = Ogre::Bitwise::floatToSnorm8(1.0f);
                    }
                }

                stagingTexture->stopMapRegion();
                stagingTexture->upload(texBox, noiseTexture, 0, 0, 0);
                textureManager->removeStagingTexture(stagingTexture);
                stagingTexture = 0;
            }
            else
            {
                noiseTexture = textureManager->findTextureNoThrow("noiseTexture");
            }

            //---------------------------------------------------------------------------------
            // Get GpuProgramParametersSharedPtr to set uniforms that we need
            Ogre::MaterialPtr material = std::static_pointer_cast<Ogre::Material>(Ogre::MaterialManager::getSingleton().load("SSAO/HS", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME));

            Ogre::Pass* pass = material->getTechnique(0)->getPass(0);
            Ogre::GpuProgramParametersSharedPtr psParams = pass->getFragmentProgramParameters();

            // Lets set uniforms for shader
            // Set texture uniform for noise
            Ogre::TextureUnitState* noiseTextureState = pass->getTextureUnitState("noiseTexture");
            noiseTextureState->setTexture(noiseTexture);

            // Reconstruct position from depth. Position is needed in SSAO
            // We need to set the parameters based on camera to the
            // shader so that the un-projection works as expected
            Ogre::Vector2 projectionAB = this->cameraComponent->getCamera()->getProjectionParamsAB();
            // The division will keep "linearDepth" in the shader in the [0; 1] range.
            projectionAB.y /= this->cameraComponent->getFarClipDistance();
            psParams->setNamedConstant("projectionParams", projectionAB);

            Ogre::Matrix4 proj = this->cameraComponent->getCamera()->getProjectionMatrixWithRSDepth();
            psParams->setNamedConstant("projection", proj);

            // Set other uniforms
            psParams->setNamedConstant("kernelRadius", 3.0f);

            psParams->setNamedConstant("noiseScale", Ogre::Vector2((Core::getSingletonPtr()->getOgreRenderWindow()->getWidth() * 0.5f) / 2.0f, (Core::getSingletonPtr()->getOgreRenderWindow()->getHeight() * 0.5f) / 2.0f));
            psParams->setNamedConstant("invKernelSize", 1.0f / 64.0f);
            psParams->setNamedConstant("sampleDirs", (float*)kernelSamples, 64, 4);

            // Set blur shader uniforms
            Ogre::MaterialPtr materialBlurH = std::static_pointer_cast<Ogre::Material>(Ogre::MaterialManager::getSingleton().load("SSAO/BlurH", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME));

            Ogre::Pass* passBlurH = materialBlurH->getTechnique(0)->getPass(0);
            Ogre::GpuProgramParametersSharedPtr psParamsBlurH = passBlurH->getFragmentProgramParameters();
            psParamsBlurH->setNamedConstant("projectionParams", projectionAB);

            Ogre::MaterialPtr materialBlurV = std::static_pointer_cast<Ogre::Material>(Ogre::MaterialManager::getSingleton().load("SSAO/BlurV", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME));

            Ogre::Pass* passBlurV = materialBlurV->getTechnique(0)->getPass(0);
            Ogre::GpuProgramParametersSharedPtr psParamsBlurV = passBlurV->getFragmentProgramParameters();
            psParamsBlurV->setNamedConstant("projectionParams", projectionAB);

            // Set apply shader uniforms
            Ogre::MaterialPtr materialApply = std::static_pointer_cast<Ogre::Material>(Ogre::MaterialManager::getSingleton().load("SSAO/Apply", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME));

            Ogre::Pass* passApply = materialApply->getTechnique(0)->getPass(0);
            Ogre::GpuProgramParametersSharedPtr psParamsApply = passApply->getFragmentProgramParameters();
            psParamsApply->setNamedConstant("powerScale", 3.0f);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::createSSAONoiseTexture");
    }

    void WorkspaceBaseComponent::createLocalCubemapProbeRendererNode(void)
    {
        if (false == this->compositorManager->hasNodeDefinition("LocalCubemapProbeRendererNode"))
        {
            Ogre::CompositorNodeDef* nodeDef = compositorManager->addNodeDefinition("LocalCubemapProbeRendererNode");

            // ===== INPUT CHANNELS =====
            // Channel 0: cubemap texture (from external)
            // Channel 1: ibl_output (from external)
            nodeDef->addTextureSourceName("cubemap", 0, Ogre::TextureDefinitionBase::TEXTURE_INPUT);
            nodeDef->addTextureSourceName("ibl_output", 1, Ogre::TextureDefinitionBase::TEXTURE_INPUT);

            // ===== LOCAL TEXTURES =====
            nodeDef->setNumLocalTextureDefinitions(1);

            auto* depthTexDef = nodeDef->addTextureDefinition("depthTexture");
            depthTexDef->width = 0; // Will be set by PCC system
            depthTexDef->height = 0;
            depthTexDef->format = Ogre::PFG_D32_FLOAT;
            depthTexDef->textureFlags = Ogre::TextureFlags::RenderToTexture;
            depthTexDef->depthBufferId = Ogre::DepthBuffer::POOL_DEFAULT;

            // ===== RENDER TARGET VIEWS =====
            // RTV 1: cubemap with depth attachment
            Ogre::RenderTargetViewDef* rtvWithDepth = nodeDef->addRenderTextureView("cubemap_customRtv");
            Ogre::RenderTargetViewEntry colourAttachment;
            colourAttachment.textureName = "cubemap";
            rtvWithDepth->colourAttachments.push_back(colourAttachment);
            rtvWithDepth->depthAttachment.textureName = "depthTexture";

            // RTV 2: cubemap without depth (for depth compression pass)
            Ogre::RenderTargetViewDef* rtvNoDepth = nodeDef->addRenderTextureView("cubemap_noDepth");
            colourAttachment.textureName = "cubemap";
            rtvNoDepth->colourAttachments.push_back(colourAttachment);
            rtvNoDepth->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH;

            // ===== TARGET PASSES =====
            // 6 faces × 2 passes each + 1 final IBL pass = 13 passes
            nodeDef->setNumTargetPass(13);

            const Ogre::uint8 cubemapFaces[6] = {Ogre::CubemapSide::PX, Ogre::CubemapSide::NX, Ogre::CubemapSide::PY, Ogre::CubemapSide::NY, Ogre::CubemapSide::PZ, Ogre::CubemapSide::NZ};

            unsigned short passIndex = 0;

            for (int face = 0; face < 6; ++face)
            {
                // ===== PASS 1: Render scene to cubemap face =====
                {
                    Ogre::CompositorTargetDef* targetDef = nodeDef->addTargetPass("cubemap_customRtv", cubemapFaces[face]);

                    Ogre::CompositorPassSceneDef* passScene = static_cast<Ogre::CompositorPassSceneDef*>(targetDef->addPass(Ogre::PASS_SCENE));

                    passScene->setAllLoadActions(Ogre::LoadAction::Clear);
                    passScene->mClearColour[0] = Ogre::ColourValue(0.2f, 0.4f, 0.6f, 1.0f);

                    passScene->mStoreActionColour[0] = Ogre::StoreAction::Store;
                    passScene->mStoreActionDepth = Ogre::StoreAction::Store;
                    passScene->mStoreActionStencil = Ogre::StoreAction::DontCare;

                    // Reorient camera for cubemap face
                    passScene->mCameraCubemapReorient = true;

                    // Filter what gets reflected (visibility mask 0x00000005)
                    // This prevents certain objects from appearing in reflections
                    passScene->mVisibilityMask = 0x00000005;

                    passScene->mIncludeOverlays = false;
                    passScene->mUpdateLodLists = true;

                    // Render queues 0-250 (RQ 250 is where PCC helper geometry lives)
                    passScene->mFirstRQ = 0;
                    passScene->mLastRQ = 250;

                    // Use shadow node with recalculation for accurate shadows
                    passScene->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;
                    passScene->mShadowNodeRecalculation = Ogre::ShadowNodeRecalculation::SHADOW_NODE_RECALCULATE;

                    passScene->mProfilingId = "NOWA_PCC_Cubemap_Face_Pass_Scene";
                }

                // ===== PASS 2: Depth compression =====
                {
                    Ogre::CompositorTargetDef* targetDef = nodeDef->addTargetPass("cubemap_noDepth", cubemapFaces[face]);

                    Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(targetDef->addPass(Ogre::PASS_QUAD));

                    passQuad->mStoreActionDepth = Ogre::StoreAction::DontCare;
                    passQuad->mStoreActionStencil = Ogre::StoreAction::DontCare;

                    // passQuad->mFrustumCorners = Ogre::CompositorPassQuadDef::VIEW_SPACE_CORNERS_FAR;
                    passQuad->mFrustumCorners = Ogre::CompositorPassQuadDef::VIEW_SPACE_CORNERS;
                    passQuad->mMaterialName = "PCC/DepthCompressor";
                    passQuad->addQuadTextureSource(0, "depthTexture");

                    // CRITICAL: Also reorient for cubemap face
                    passQuad->mCameraCubemapReorient = true;

                    passQuad->mProfilingId = "NOWA_PCC_Depth_Compress_Pass_Quad";

                    // On the LAST face (-Z), add IBL specular generation
                    if (face == 5) // -Z is the last face
                    {
                        Ogre::CompositorPassIblSpecularDef* iblPass = static_cast<Ogre::CompositorPassIblSpecularDef*>(targetDef->addPass(Ogre::PASS_IBL_SPECULAR));

                        iblPass->setCubemapInput("cubemap");
                        iblPass->setCubemapOutput("ibl_output");
                        iblPass->mProfilingId = "NOWA_PCC_IBL_Specular_Gen";
                    }
                }
            }
        }
    }

    void WorkspaceBaseComponent::createLocalCubemapsProbeWorkspace(void)
    {
        if (false == this->compositorManager->hasWorkspaceDefinition("LocalCubemapsProbeWorkspace"))
        {
            Ogre::CompositorWorkspaceDef* workspaceDef = this->compositorManager->addWorkspaceDefinition("LocalCubemapsProbeWorkspace");

            // Connect external channels to the probe renderer node
            // Channel 0: cubemap texture
            workspaceDef->connectExternal(0, "LocalCubemapProbeRendererNode", 0);
            // Channel 1: IBL output texture
            workspaceDef->connectExternal(1, "LocalCubemapProbeRendererNode", 1);
        }
    }

    void WorkspaceBaseComponent::destroyPccSystem()
    {
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (nullptr != this->parallaxCorrectedCubemap)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceBaseComponent] Destroying PCC system");

                // Clear from HlmsPbs
                Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();
                Ogre::HlmsPbs* hlmsPbs = static_cast<Ogre::HlmsPbs*>(hlmsManager->getHlms(Ogre::HLMS_PBS));
                hlmsPbs->setParallaxCorrectedCubemap(nullptr);

                // Cast to FrameListener* before unregistering
                Ogre::Root::getSingleton().removeFrameListener(static_cast<Ogre::FrameListener*>(this->parallaxCorrectedCubemap));

                delete this->parallaxCorrectedCubemap;
                this->parallaxCorrectedCubemap = nullptr;

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceBaseComponent] PCC frame listener unregistered and object deleted");
            }

            if (nullptr != this->workspacePccProbes)
            {
                this->compositorManager->removeWorkspace(this->workspacePccProbes);
                this->workspacePccProbes = nullptr;
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::destroyPccSystem");
    }

    bool WorkspaceBaseComponent::getUseOcean(void) const
    {
        return this->useOcean;
    }

    void WorkspaceBaseComponent::setUsePCC(bool usePCC)
    {
        if (this->usePCC->getBool() == usePCC)
        {
            return;
        }

        this->usePCC->setValue(usePCC);

        if (nullptr != this->workspace)
        {
            this->createWorkspace();
        }
    }

    bool WorkspaceBaseComponent::getUsePCC(void) const
    {
        return this->usePCC->getBool();
    }

    void WorkspaceBaseComponent::setReflectionCameraGameObjectId(unsigned long reflectionCameraGameObjectId)
    {
        if (this->reflectionCameraGameObjectId->getULong() == reflectionCameraGameObjectId)
        {
            return;
        }

        this->reflectionCameraGameObjectId->setValue(reflectionCameraGameObjectId);

        if (true == this->useReflection->getBool())
        {
            this->createWorkspace();
        }
    }

    unsigned long WorkspaceBaseComponent::getReflectionCameraGameObjectId(void) const
    {
        return this->reflectionCameraGameObjectId->getULong();
    }

    Ogre::String WorkspaceBaseComponent::getWorkspaceName(void) const
    {
        return this->workspaceName;
    }

    Ogre::String WorkspaceBaseComponent::getRenderingNodeName(void) const
    {
        return this->renderingNodeName;
    }

    Ogre::String WorkspaceBaseComponent::getFinalRenderingNodeName(void) const
    {
        return this->finalRenderingNodeName;
    }

    void WorkspaceBaseComponent::setWorkspace(Ogre::CompositorWorkspace* workspace)
    {
        this->workspace = workspace;
    }

    Ogre::CompositorWorkspace* WorkspaceBaseComponent::getWorkspace(void) const
    {
        return this->workspace;
    }

    bool WorkspaceBaseComponent::setPostprocessNodeEnabled(const Ogre::String& nodeName, bool enabled, const Ogre::String& otherNodeNameToDisable)
    {
        bool nodeFound = false;
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, nodeName, enabled, otherNodeNameToDisable, &nodeFound]()
        {
            if (nullptr == this->workspace)
            {
                return;
            }

            Ogre::CompositorNode* node = this->workspace->findNodeNoThrow(nodeName);
            if (nullptr == node)
            {
                return;
            }
            nodeFound = true;

            bool changed = false;
            if (enabled != node->getEnabled())
            {
                node->setEnabled(enabled);
                changed = true;
            }

            if (false == otherNodeNameToDisable.empty())
            {
                Ogre::CompositorNode* otherNode = this->workspace->findNodeNoThrow(otherNodeNameToDisable);
                if (nullptr != otherNode && true == otherNode->getEnabled())
                {
                    otherNode->setEnabled(false);
                    changed = true;
                }
            }

            // Same as for the effect components: chain the enabled postprocess nodes and wire the depth texture
            if (true == changed)
            {
                this->reconnectAllNodes();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::setPostprocessNodeEnabled");

        return nodeFound;
    }

    bool WorkspaceBaseComponent::createOrthographicScreenshot(const Ogre::String& filePathName, const Ogre::Vector2& worldMin, const Ogre::Vector2& worldMax, Ogre::Real pixelsPerUnit, unsigned int maxSize,
        const std::vector<Ogre::SceneNode*>& hiddenNodes)
    {
        if (nullptr == this->workspace || nullptr == this->cameraComponent || nullptr == this->cameraComponent->getCamera() || true == this->workspaceName.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBaseComponent] createOrthographicScreenshot: No active workspace or camera for: " + this->gameObjectPtr->getName());
            return false;
        }

        const Ogre::Real worldWidth = worldMax.x - worldMin.x;
        const Ogre::Real worldHeight = worldMax.y - worldMin.y;
        if (worldWidth <= 0.0f || worldHeight <= 0.0f || pixelsPerUnit <= 0.0f)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBaseComponent] createOrthographicScreenshot: Empty rectangle or resolution for: " + filePathName);
            return false;
        }

        // Picture size: the resolution is lowered for the longest side, the aspect ratio of the rectangle stays exact.
        Ogre::Real scale = pixelsPerUnit;
        const Ogre::Real longestSide = std::max(worldWidth, worldHeight) * scale;
        if (maxSize > 0u && longestSide > static_cast<Ogre::Real>(maxSize))
        {
            scale *= static_cast<Ogre::Real>(maxSize) / longestSide;
        }
        const Ogre::uint32 width = std::max(1u, static_cast<Ogre::uint32>(worldWidth * scale + 0.5f));
        const Ogre::uint32 height = std::max(1u, static_cast<Ogre::uint32>(worldHeight * scale + 0.5f));

        bool success = false;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, filePathName, worldMin, worldMax, worldWidth, worldHeight, width, height, hiddenNodes, &success]()
        {
            Ogre::Camera* camera = this->cameraComponent->getCamera();
            Ogre::SceneNode* cameraParentNode = camera->getParentSceneNode();

            // ---- Hide the given nodes, remember the exact visibility of each object to restore it ----
            std::vector<std::pair<Ogre::MovableObject*, bool>> hiddenObjects;
            std::function<void(Ogre::Node*)> hideRecursive = [&hiddenObjects, &hideRecursive](Ogre::Node* node)
            {
                Ogre::SceneNode* sceneNode = dynamic_cast<Ogre::SceneNode*>(node);
                if (nullptr != sceneNode)
                {
                    const size_t objectCount = sceneNode->numAttachedObjects();
                    for (size_t i = 0; i < objectCount; ++i)
                    {
                        Ogre::MovableObject* movableObject = sceneNode->getAttachedObject(i);
                        hiddenObjects.emplace_back(movableObject, movableObject->getVisible());
                        movableObject->setVisible(false);
                    }
                }
                const size_t childCount = node->numChildren();
                for (size_t i = 0; i < childCount; ++i)
                {
                    hideRecursive(node->getChild(i));
                }
            };
            for (Ogre::SceneNode* hiddenNode : hiddenNodes)
            {
                if (nullptr != hiddenNode)
                {
                    hideRecursive(hiddenNode);
                }
            }

            // ---- Camera: orthographic, looking along -Z onto the middle of the rectangle, at its current depth ----
            const Ogre::ProjectionType oldProjectionType = camera->getProjectionType();
            const Ogre::Real oldOrthoWidth = camera->getOrthoWindowWidth();
            const Ogre::Real oldOrthoHeight = camera->getOrthoWindowHeight();
            const Ogre::Real oldAspectRatio = camera->getAspectRatio();
            const bool oldAutoAspectRatio = camera->getAutoAspectRatio();
            const Ogre::Radian oldFovy = camera->getFOVy();
            const Ogre::Vector3 oldPosition = camera->getPosition();
            const Ogre::Quaternion oldOrientation = camera->getOrientation();

            Ogre::Vector3 currentWorldPosition = oldPosition;
            if (nullptr != cameraParentNode)
            {
                currentWorldPosition = cameraParentNode->convertLocalToWorldPositionUpdated(oldPosition);
            }

            // The depth of the game camera is kept: everything in front of the level plane that the player sees stays in the picture, and the
            // render distance of the objects (measured from the camera) is the same as in the game.
            const Ogre::Vector3 worldPosition(0.5f * (worldMin.x + worldMax.x), 0.5f * (worldMin.y + worldMax.y), currentWorldPosition.z);
            if (nullptr != cameraParentNode)
            {
                camera->setPosition(cameraParentNode->convertWorldToLocalPositionUpdated(worldPosition));
                camera->setOrientation(cameraParentNode->convertWorldToLocalOrientationUpdated(Ogre::Quaternion::IDENTITY));
            }
            else
            {
                camera->setPosition(worldPosition);
                camera->setOrientation(Ogre::Quaternion::IDENTITY);
            }

            camera->setAutoAspectRatio(false);
            camera->setProjectionType(Ogre::PT_ORTHOGRAPHIC);
            camera->setOrthoWindow(worldWidth, worldHeight);
            camera->setAspectRatio(worldWidth / worldHeight);

            // ---- Own render target, same format as the window ----
            Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
            Ogre::TextureGpu* windowTexture = Core::getSingletonPtr()->getOgreRenderWindow()->getTexture();

            Ogre::TextureGpu* texture =
                textureManager->createTexture("NOWAOrthographicScreenshot_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()), Ogre::GpuPageOutStrategy::Discard, Ogre::TextureFlags::RenderToTexture, Ogre::TextureTypes::Type2D);
            texture->setResolution(width, height);
            texture->setPixelFormat(windowTexture->getPixelFormat());
            texture->scheduleTransitionTo(Ogre::GpuResidency::Resident);

            // ---- Own workspace of the same definition: all external channels as the game workspace (cube maps etc.), only the final target is ours ----
            Ogre::CompositorChannelVec channels = this->workspace->getExternalRenderTargets();
            if (true == channels.empty())
            {
                channels.push_back(texture);
            }
            else
            {
                channels[0] = texture;
            }

            // Execution mask without WINDOW_ONLY_EXECUTION_MASK: no MyGUI, no speech bubbles
            const Ogre::uint8 executionMask = static_cast<Ogre::uint8>(0xFF & ~WINDOW_ONLY_EXECUTION_MASK);
            Ogre::CompositorWorkspace* screenshotWorkspace = this->compositorManager->addWorkspace(this->gameObjectPtr->getSceneManager(), channels, camera, this->workspaceName, false, -1, nullptr, nullptr, Ogre::Vector4::ZERO, 0x00, executionMask);

            if (nullptr != screenshotWorkspace)
            {
                // HDR: the luminance of the new workspace starts at 0 (its own luminance texture) and adapts with lerp(newLum, oldLum, pow(0.25, timeSinceLast)),
                // see DownScale03_SumLumEnd_ps. timeSinceLast is the frame time, the same for all renders here. Formerly 8 renders with ~16 ms each adapted only
                // a small part of the way: the pictures were dark, the smallest almost black. For the screenshot the time is set so high that the luminance
                // adapts completely in one render, afterwards the frame time is the auto constant again (the material is shared with the game workspace).
                Ogre::GpuProgramParametersSharedPtr luminanceParams;
                Ogre::MaterialPtr luminanceMaterial = Ogre::MaterialManager::getSingleton().getByName("HDR/DownScale03_SumLumEnd", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
                if (false == luminanceMaterial.isNull() && luminanceMaterial->getNumTechniques() > 0 && luminanceMaterial->getTechnique(0)->getNumPasses() > 0)
                {
                    Ogre::Pass* luminancePass = luminanceMaterial->getTechnique(0)->getPass(0);
                    if (true == luminancePass->hasFragmentProgram())
                    {
                        luminanceParams = luminancePass->getFragmentProgramParameters();
                        if (false == luminanceParams->hasNamedParameters() || nullptr == luminanceParams->_findNamedConstantDefinition("timeSinceLast", false))
                        {
                            luminanceParams.reset();
                        }
                    }
                }

                if (nullptr != luminanceParams)
                {
                    luminanceParams->clearNamedAutoConstant("timeSinceLast");
                    luminanceParams->setNamedConstant("timeSinceLast", 100.0f);
                }

                // Rendered a few times: the luminance needs the downscaled picture of the render before.
                const int renderCount = 4;
                for (int i = 0; i < renderCount; ++i)
                {
                    screenshotWorkspace->_validateFinalTarget();
                    screenshotWorkspace->_beginUpdate(true);
                    screenshotWorkspace->_update();
                    screenshotWorkspace->_endUpdate(true);
                }

                if (nullptr != luminanceParams)
                {
                    luminanceParams->setNamedAutoConstantReal("timeSinceLast", Ogre::GpuProgramParameters::ACT_FRAME_TIME, 1.0f);
                }

                Ogre::Image2 image;
                image.convertFromTexture(texture, 0u, 0u);

                // The alpha of the render target is not the coverage of the picture: alpha tested foliage, particles and transparent objects write their own
                // alpha. Saved as it is, an image viewer shows the trees white and speckled (the background shines through). A map picture is opaque.
                const Ogre::PixelFormatGpu imageFormat = image.getPixelFormat();
                if (Ogre::PFG_RGBA8_UNORM == imageFormat || Ogre::PFG_RGBA8_UNORM_SRGB == imageFormat || Ogre::PFG_BGRA8_UNORM == imageFormat || Ogre::PFG_BGRA8_UNORM_SRGB == imageFormat)
                {
                    Ogre::TextureBox box = image.getData(0u);
                    for (size_t y = 0; y < box.height; ++y)
                    {
                        Ogre::uint8* row = static_cast<Ogre::uint8*>(box.at(0u, y, 0u));
                        for (size_t x = 0; x < box.width; ++x)
                        {
                            row[x * 4u + 3u] = 255u;
                        }
                    }
                }

                image.save(filePathName, 0u, 1u);
                success = true;

                this->compositorManager->removeWorkspace(screenshotWorkspace);
            }

            textureManager->destroyTexture(texture);

            // ---- Restore the camera and the hidden objects ----
            camera->setProjectionType(oldProjectionType);
            if (Ogre::PT_ORTHOGRAPHIC == oldProjectionType)
            {
                camera->setOrthoWindow(oldOrthoWidth, oldOrthoHeight);
            }
            camera->setFOVy(oldFovy);
            camera->setAspectRatio(oldAspectRatio);
            camera->setAutoAspectRatio(oldAutoAspectRatio);
            camera->setPosition(oldPosition);
            camera->setOrientation(oldOrientation);

            for (auto& entry : hiddenObjects)
            {
                entry.first->setVisible(entry.second);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::createOrthographicScreenshot");

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
            "[WorkspaceBaseComponent] Orthographic screenshot: '" + filePathName + "' " + Ogre::StringConverter::toString(width) + "x" + Ogre::StringConverter::toString(height) + (true == success ? " written." : " failed."));
        return success;
    }

    Ogre::TextureGpu* WorkspaceBaseComponent::getDynamicCubemapTexture(void) const
    {
        return this->cubemapTexture;
    }

    Ogre::PlanarReflections* WorkspaceBaseComponent::getPlanarReflections(void) const
    {
        return this->planarReflections;
    }

    void WorkspaceBaseComponent::setShadowGlobalBias(Ogre::Real shadowGlobalBias)
    {
        this->shadowGlobalBias->setValue(shadowGlobalBias);

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->updateShadowGlobalBias();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::setShadowGlobalBias");
    }

    Ogre::Real WorkspaceBaseComponent::getShadowGlobalBias(void) const
    {
        return this->shadowGlobalBias->getReal();
    }

    void WorkspaceBaseComponent::setShadowGlobalNormalOffset(Ogre::Real shadowGlobalNormalOffset)
    {
        this->shadowGlobalNormalOffset->setValue(shadowGlobalNormalOffset);
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->updateShadowGlobalBias();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::setShadowGlobalNormalOffset");
    }

    Ogre::Real WorkspaceBaseComponent::getShadowGlobalNormalOffset(void) const
    {
        return this->shadowGlobalNormalOffset->getReal();
    }

    void WorkspaceBaseComponent::setShadowPSSMLambda(Ogre::Real shadowPssmLambda)
    {
        if (this->shadowPSSMLambda->getReal() == shadowPssmLambda)
        {
            return;
        }
        this->shadowPSSMLambda->setValue(shadowPssmLambda);

        // Attention: Ogre-Next only recalculates the PSSM split points when the near clip or the shadow far distance changes,
        // so changing the definition alone does nothing at runtime. The shadow node has to be rebuilt.
        this->createWorkspace();
    }

    Ogre::Real WorkspaceBaseComponent::getShadowPSSMLambda(void) const
    {
        return this->shadowPSSMLambda->getReal();
    }

    void WorkspaceBaseComponent::setShadowSplitBlend(Ogre::Real shadowSplitBlend)
    {
        if (this->shadowSplitBlend->getReal() == shadowSplitBlend)
        {
            return;
        }
        this->shadowSplitBlend->setValue(shadowSplitBlend);

        // Attention: Ogre-Next only recalculates the PSSM split points when the near clip or the shadow far distance changes,
        // so changing the definition alone does nothing at runtime. The shadow node has to be rebuilt.
        this->createWorkspace();
    }

    Ogre::Real WorkspaceBaseComponent::getShadowSplitBlend(void) const
    {
        return this->shadowSplitBlend->getReal();
    }

    void WorkspaceBaseComponent::setShadowSplitFade(Ogre::Real shadowSplitFade)
    {
        if (this->shadowSplitFade->getReal() == shadowSplitFade)
        {
            return;
        }
        this->shadowSplitFade->setValue(shadowSplitFade);

        // Attention: Ogre-Next only recalculates the PSSM split points when the near clip or the shadow far distance changes,
        // so changing the definition alone does nothing at runtime. The shadow node has to be rebuilt.
        this->createWorkspace();
    }

    Ogre::Real WorkspaceBaseComponent::getShadowSplitFade(void) const
    {
        return this->shadowSplitFade->getReal();
    }

    void WorkspaceBaseComponent::setShadowSplitPadding(Ogre::Real shadowSplitPadding)
    {
        if (this->shadowSplitPadding->getReal() == shadowSplitPadding)
        {
            return;
        }
        this->shadowSplitPadding->setValue(shadowSplitPadding);

        // Attention: Ogre-Next only recalculates the PSSM split points when the near clip or the shadow far distance changes,
        // so changing the definition alone does nothing at runtime. The shadow node has to be rebuilt.
        this->createWorkspace();
    }

    Ogre::Real WorkspaceBaseComponent::getShadowSplitPadding(void) const
    {
        return this->shadowSplitPadding->getReal();
    }

    void WorkspaceBaseComponent::setShadowStableSplits(unsigned int shadowStableSplits)
    {
        shadowStableSplits = std::min(shadowStableSplits, 3u);
        if (this->shadowStableSplits->getUInt() == shadowStableSplits)
        {
            return;
        }
        this->shadowStableSplits->setValue(shadowStableSplits);

        // The number of stable splits is only read when the shadow node is instantiated, so the shadow node has to be rebuilt.
        this->createWorkspace();
    }

    unsigned int WorkspaceBaseComponent::getShadowStableSplits(void) const
    {
        return this->shadowStableSplits->getUInt();
    }

    void WorkspaceBaseComponent::setAutoShadowDistance(bool autoShadowDistance)
    {
        if (this->autoShadowDistance->getBool() == autoShadowDistance)
        {
            return;
        }
        this->autoShadowDistance->setValue(autoShadowDistance);

        // On: update() registers the closure. Off: the closure goes and the shadow far distance of the scene comes back.
        if (false == autoShadowDistance && true == this->autoShadowClosureRegistered)
        {
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->gameObjectPtr->getName() + this->getClassName() + "::autoShadowDistance" + Ogre::StringConverter::toString(this->index));
            this->autoShadowClosureRegistered = false;

            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                if (this->autoShadowMaxDistance > 0.0f)
                {
                    this->gameObjectPtr->getSceneManager()->setShadowFarDistance(this->autoShadowMaxDistance);
                }
                this->autoShadowMaxDistance = 0.0f;
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBaseComponent::setAutoShadowDistance");
        }
    }

    bool WorkspaceBaseComponent::getAutoShadowDistance(void) const
    {
        return this->autoShadowDistance->getBool();
    }

    void WorkspaceBaseComponent::updateAutoShadowDistance(void)
    {
        if (nullptr == this->cameraComponent || nullptr == this->cameraComponent->getCamera() || nullptr == this->gameObjectPtr)
        {
            return;
        }

        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        if (nullptr == sceneManager)
        {
            return;
        }

        // The shadow far distance of the scene (resp. of the options) is the upper limit: never more than the author wanted.
        if (this->autoShadowMaxDistance <= 0.0f)
        {
            this->autoShadowMaxDistance = sceneManager->getShadowFarDistance();
            if (this->autoShadowMaxDistance <= 0.0f)
            {
                this->autoShadowMaxDistance = 500.0f;
            }
        }

        // Bounds of all game objects of the scene, componentwise min / max. Not known (yet): nothing to do.
        const Ogre::Vector3 minimumBounds = Core::getSingletonPtr()->getCurrentSceneBoundLeftNear();
        const Ogre::Vector3 maximumBounds = Core::getSingletonPtr()->getCurrentSceneBoundRightFar();
        if (false == std::isfinite(minimumBounds.x) || false == std::isfinite(maximumBounds.x) || minimumBounds.x > maximumBounds.x)
        {
            return;
        }

        // The farthest corner of the scene bounds along the view direction is the farthest point that can receive a visible shadow.
        // In the 2.5D levels that is about camera distance + depth of the level, in a 3D scene the far end of the level.
        Ogre::Camera* camera = this->cameraComponent->getCamera();
        const Ogre::Vector3 cameraPosition = camera->getDerivedPosition();
        const Ogre::Vector3 viewDirection = camera->getDerivedDirection();

        Ogre::Real farthestDepth = 0.0f;
        for (int corner = 0; corner < 8; corner++)
        {
            const Ogre::Vector3 cornerPosition((corner & 1) ? maximumBounds.x : minimumBounds.x, (corner & 2) ? maximumBounds.y : minimumBounds.y, (corner & 4) ? maximumBounds.z : minimumBounds.z);
            farthestDepth = std::max(farthestDepth, (cornerPosition - cameraPosition).dotProduct(viewDirection));
        }

        const Ogre::Real minimumDistance = 5.0f;
        const Ogre::Real autoDistance = Ogre::Math::Clamp(farthestDepth * 1.1f, minimumDistance, this->autoShadowMaxDistance);

        // Only on a real change: a new far distance makes Ogre calculate the PSSM split points again.
        if (Ogre::Math::Abs(sceneManager->getShadowFarDistance() - autoDistance) > 0.5f)
        {
            sceneManager->setShadowFarDistance(autoDistance);
        }
    }

    void WorkspaceBaseComponent::setCustomExternalChannels(const Ogre::CompositorChannelVec& customExternalChannels)
    {
        this->customExternalChannels = customExternalChannels;
    }

    void WorkspaceBaseComponent::setInvolvedInSplitScreen(bool involvedInSplitScreen)
    {
        this->involvedInSplitScreen = involvedInSplitScreen;
    }

    bool WorkspaceBaseComponent::getInvolvedInSplitScreen(void) const
    {
        return this->involvedInSplitScreen;
    }

    void WorkspaceBaseComponent::updateShadowGlobalBias(void)
    {
        Ogre::CompositorShadowNodeDef* node = this->compositorManager->getShadowNodeDefinitionNonConst(AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName);
        size_t numShadowDefinitions = node->getNumShadowTextureDefinitions();
        for (size_t i = 0; i < numShadowDefinitions; i++)
        {
            Ogre::ShadowTextureDefinition* texture = node->getShadowTextureDefinitionNonConst(i);
            texture->normalOffsetBias = this->shadowGlobalNormalOffset->getReal();
            texture->constantBiasScale = this->shadowGlobalBias->getReal();
            texture->pssmLambda = this->shadowPSSMLambda->getReal();
            texture->splitBlend = this->shadowSplitBlend->getReal();
            texture->splitFade = this->shadowSplitFade->getReal();
            texture->splitPadding = this->shadowSplitPadding->getReal();
            texture->autoConstantBiasScale = 100.0f;
            texture->autoNormalOffsetBiasScale = 4.0f;
            // Only the PSSM definitions of the directional light: the point/spot maps (technique focused) ignore it.
            texture->numStableSplits = this->shadowStableSplits->getUInt();
            /*
            Edit: Got good results with setting the depth bias on the material between 0.00050 > 0.0010
            Got a good result with normal offset at value: 0.0000040
            Doesnt look too disimilar to what i was playing with my version.
            Shadows also scale well with the object size, my advice check the shadowmap bias on the materials itself.
            */

            /*
            texture->autoConstantBiasScale = 100.0f;
            texture->autoNormalOffsetBiasScale = 4.0f;
            */
        }
    }

    bool WorkspaceBaseComponent::hasAnyMirrorForPlanarReflections(void)
    {
        bool hasAnyMirror = false;

        auto gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();

        for (auto it = gameObjects->begin(); it != gameObjects->end(); ++it)
        {
            auto gameObjectPtr = it->second;
            if (nullptr != gameObjectPtr)
            {

                auto planarReflectionCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponent<PlanarReflectionComponent>());
                if (nullptr != planarReflectionCompPtr)
                {
                    hasAnyMirror = true;
                    break;
                }
            }
        }

        return hasAnyMirror;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////

    WorkspacePbsComponent::WorkspacePbsComponent() : WorkspaceBaseComponent()
    {
    }

    WorkspacePbsComponent::~WorkspacePbsComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspacePbsComponent] Destructor workspace pbs component for game object: " + this->gameObjectPtr->getName());
    }

    bool WorkspacePbsComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = WorkspaceBaseComponent::init(propertyElement);

        return success;
    }

    bool WorkspacePbsComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspacePbsComponent] Init workspace pbs component for game object: " + this->gameObjectPtr->getName());

        bool success = WorkspaceBaseComponent::postInit();

        return success;
    }

    void WorkspacePbsComponent::actualizeValue(Variant* attribute)
    {
        WorkspaceBaseComponent::actualizeValue(attribute);
    }

    void WorkspacePbsComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        WorkspaceBaseComponent::writeXML(propertiesXML, doc);
    }

    Ogre::String WorkspacePbsComponent::getClassName(void) const
    {
        return "WorkspacePbsComponent";
    }

    Ogre::String WorkspacePbsComponent::getParentClassName(void) const
    {
        return "WorkspaceBaseComponent";
    }

    void WorkspacePbsComponent::internalCreateCompositorNode(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspacePbsComponent][MSAA] internalCreateCompositorNode building render targets with msaaLevel=" + Ogre::StringConverter::toString(this->msaaLevel));

        // Threadsafe from the outside
        // https://forums.ogre3d.org/viewtopic.php?t=94748
        if (false == this->compositorManager->hasNodeDefinition(this->renderingNodeName))
        {
            Ogre::CompositorNodeDef* compositorNodeDefinition = compositorManager->addNodeDefinition(this->renderingNodeName);

            unsigned short numTexturesDefinitions = 2;

            if (true == this->useHdr)
            {
                numTexturesDefinitions++;
            }

            if (true == this->useDistortion->getBool())
            {
                numTexturesDefinitions++;
            }

            if (true == this->useWaterVolume->getBool())
            {
                numTexturesDefinitions++; // rt_waterVolume
            }

            if (true == this->useCustomVolume->getBool())
            {
                numTexturesDefinitions++; // rt_customVolume
            }

            if (true == this->useSSAO)
            {
                numTexturesDefinitions++; // gBufferNormals (only for SSAO)
            }

            numTexturesDefinitions++; // depthTexture (for SSAO or generic use)

            compositorNodeDefinition->setNumLocalTextureDefinitions(numTexturesDefinitions);

            Ogre::TextureDefinitionBase::TextureDefinition* texDef = compositorNodeDefinition->addTextureDefinition("rt0");

            texDef->width = 0;  // target_width
            texDef->height = 0; // target_height

            if (this->superSampling->getReal() <= 0.0f)
            {
                this->superSampling->setValue(1.0f);
            }

            texDef->widthFactor = this->superSampling->getReal();
            texDef->heightFactor = this->superSampling->getReal();
            texDef->textureFlags = Ogre::TextureFlags::RenderToTexture | Ogre::TextureFlags::MsaaExplicitResolve;
            texDef->format = Ogre::PFG_RGBA16_FLOAT;

            if (this->msaaLevel > 1)
            {
                texDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
            }

            // rt_distortion / rt_waterVolume / rt_customVolume texture definitions are created together with their render target views
            // further below in setupEffectQueueRenderTarget().

            if (true == this->useSSAO)
            {
                // gBufferNormals - with explicit_resolve
                Ogre::TextureDefinitionBase::TextureDefinition* gBufferNormalsTexDef = compositorNodeDefinition->addTextureDefinition("gBufferNormals");
                gBufferNormalsTexDef->width = 0;
                gBufferNormalsTexDef->height = 0;
                gBufferNormalsTexDef->widthFactor = this->superSampling->getReal();
                gBufferNormalsTexDef->heightFactor = this->superSampling->getReal();
                gBufferNormalsTexDef->format = Ogre::PFG_R10G10B10A2_UNORM;
                gBufferNormalsTexDef->textureFlags = Ogre::TextureFlags::RenderToTexture;
                if (this->msaaLevel > 1)
                {
                    // No explicit resolve: SSAO_HS_ps samples gBufferNormals as Texture2D, so Ogre must resolve it (StoreOrResolve is set in the scene pass).
                    gBufferNormalsTexDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
                }
            }

            // Depth texture for SSAO or generic depth effects
            Ogre::TextureDefinitionBase::TextureDefinition* depthTextureTexDef = compositorNodeDefinition->addTextureDefinition("depthTexture");
            depthTextureTexDef->width = 0;
            depthTextureTexDef->height = 0;
            depthTextureTexDef->widthFactor = this->superSampling->getReal();
            depthTextureTexDef->heightFactor = this->superSampling->getReal();
            depthTextureTexDef->format = Ogre::PFG_D32_FLOAT;
            depthTextureTexDef->textureFlags = Ogre::TextureFlags::RenderToTexture;
            if (this->msaaLevel > 1)
            {
                depthTextureTexDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
            }

            Ogre::RenderTargetViewDef* rtv = compositorNodeDefinition->addRenderTextureView("rt0");
            Ogre::RenderTargetViewEntry attachment;
            attachment.textureName = "rt0";
            rtv->colourAttachments.push_back(attachment);

            if (true == this->useSSAO)
            {
                // MRT: rt0 + gBufferNormals
                Ogre::RenderTargetViewEntry normalsAttachment;
                normalsAttachment.textureName = "gBufferNormals";
                rtv->colourAttachments.push_back(normalsAttachment);
            }

            // Attach depth texture
            rtv->depthAttachment.textureName = "depthTexture";

            texDef = compositorNodeDefinition->addTextureDefinition("rt1");

            texDef->width = 0;  // target_width
            texDef->height = 0; // target_height

            texDef->widthFactor = this->superSampling->getReal();
            texDef->heightFactor = this->superSampling->getReal();
            texDef->format = Ogre::PFG_RGBA16_FLOAT;
            // texDef->msaa = this->msaaLevel;
            texDef->textureFlags = Ogre::TextureFlags::RenderToTexture | Ogre::TextureFlags::MsaaExplicitResolve;

            if (this->msaaLevel > 1)
            {
                texDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
            }

            rtv = compositorNodeDefinition->addRenderTextureView("rt1");
            attachment.textureName = "rt1";
            rtv->colourAttachments.push_back(attachment);
            // Note: When set to POOL_NO_DEPTH, no renderqueues are used, everything is rendered without depth!
            rtv->depthBufferId = Ogre::DepthBuffer::POOL_DEFAULT;

            if (true == this->useHdr)
            {
                texDef = compositorNodeDefinition->addTextureDefinition("oldLumRt");

                texDef->width = 1;  // target_width
                texDef->height = 1; // target_height

                texDef->format = Ogre::PFG_R16_FLOAT;
                // ?? Is this necessary?
                texDef->textureFlags = Ogre::TextureFlags::RenderToTexture; // Here also | Ogre::TextureFlags::MsaaExplicitResolve;??
                // texDef->depthBufferId = Ogre::DepthBuffer::POOL_DEFAULT;

                rtv = compositorNodeDefinition->addRenderTextureView("oldLumRt");
                attachment.textureName = "oldLumRt";
                rtv->colourAttachments.push_back(attachment);
                // Compositor script: depth_pool 0  ?
                rtv->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH;
            }

            // Effect queue render targets - texture definition AND render target view, both sharing depthTexture as
            // depth attachment (bugfix, see setupEffectQueueRenderTarget()).
            if (true == this->useDistortion->getBool())
            {
                this->setupEffectQueueRenderTarget(compositorNodeDefinition, "rt_distortion");
            }

            if (true == this->useWaterVolume->getBool())
            {
                this->setupEffectQueueRenderTarget(compositorNodeDefinition, "rt_waterVolume");
            }

            if (true == this->useCustomVolume->getBool())
            {
                this->setupEffectQueueRenderTarget(compositorNodeDefinition, "rt_customVolume");
            }

            unsigned short numTargetPass = 1;
            if (true == this->useHdr)
            {
                numTargetPass++;
            }
            if (true == this->useDistortion->getBool())
            {
                numTargetPass++;
            }
            if (true == this->useWaterVolume->getBool())
            {
                numTargetPass++;
            }

            if (true == this->useCustomVolume->getBool())
            {
                numTargetPass++;
            }

            compositorNodeDefinition->setNumTargetPass(numTargetPass);

            // rt0 target
            {
                Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("rt0");

                {
                    // Render Scene OPAQUE (RQ 0-2)
                    // Matches Ogre's own Tutorial_TerrainRenderingNode / TutorialSky_PostprocessRenderingNode
                    // pattern (rq_first 0, rq_last 2) -- this is the genuinely necessary split: it is the
                    // FIRST pass that uses shadows, so it must NOT be SHADOW_NODE_REUSE (the shadow atlas
                    // may be Undefined at startup / after invalidation), and it is the only pass that needs
                    // load=Clear, mGenNormalsGBuf, and mUpdateLodLists=true. V1-specific handling removed --
                    // v1::Entity is no longer used by this project, so the old separate "Opaque V1 (RQ
                    // 100-199)" pass that existed only to keep v1 objects out of the transparent pass is
                    // dead weight now; if any v1 zombies remain they will render in the merged pass below.
                    {
                        Ogre::CompositorPassSceneDef* passScene;
                        auto pass = targetDef->addPass(Ogre::PASS_SCENE);
                        passScene = static_cast<Ogre::CompositorPassSceneDef*>(pass);

                        if (true == this->canUseReflection)
                        {
                            // Needed for Vulkan & D3D12
                            passScene->mExposedTextures.emplace_back(Ogre::IdString("rt1"));
                        }

                        Ogre::ColourValue color(this->backgroundColor->getVector3().x, this->backgroundColor->getVector3().y, this->backgroundColor->getVector3().z);
                        passScene->mClearColour[0] = color;
                        passScene->mStoreActionColour[0] = Ogre::StoreAction::StoreOrResolve;

                        if (true == this->useSSAO)
                        {
                            passScene->mClearColour[1] = Ogre::ColourValue(0.5f, 0.5f, 1.0f, 1.0f);
                            passScene->mStoreActionColour[1] = Ogre::StoreAction::StoreOrResolve;
                        }

                        passScene->setAllLoadActions(Ogre::LoadAction::Clear);

                        passScene->mStoreActionDepth = Ogre::StoreAction::Store;
                        passScene->mStoreActionStencil = Ogre::StoreAction::DontCare;

                        if (true == this->usePlanarReflection->getBool())
                        {
                            passScene->mIdentifier = 25001;
                        }

                        // IMPORTANT: First pass that uses shadows must NOT be set to REUSE
                        // otherwise shadow atlas may be read as Undefined at startup / after invalidation.
                        passScene->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;

                        passScene->mProfilingId = "NOWA_Pbs_Render_Scene_Opaque_Pass_Scene";
                        passScene->mCameraName = this->cameraComponent->getCamera()->getName();

                        if (true == this->useSSAO)
                        {
                            passScene->mGenNormalsGBuf = true;
                        }

                        passScene->mIncludeOverlays = false;
                        passScene->mUpdateLodLists = true;

                        // Matches Ogre's own rq_first 0 / rq_last 2 -- this is the actual reserved
                        // "pre-everything-else" range (Ocean and similar early/background geometry live
                        // here), not dead space. Confirmed against Ogre's stock TutorialSky_
                        // PostprocessRenderingNode and Tutorial_TerrainRenderingNode samples.
                        passScene->mFirstRQ = 0;
                        passScene->mLastRQ = 2;
                    }

                    // Render Scene EVERYTHING ELSE (RQ 3-251): opaque meshes, transparent, V2
                    // objects-always-in-foreground -- merged into one pass. The old 3-way split
                    // (Opaque V1, Transparent V2, Transparent V1) existed only to keep v1::Entity
                    // separated from v2 transparency and to vary mGenNormalsGBuf/mUpdateLodLists
                    // per band; since v1::Entity is no longer used and mGenNormalsGBuf/
                    // mUpdateLodLists were already false/false identically across all three of
                    // those passes, splitting them bought nothing but extra pass-boundary
                    // overhead (each PASS_SCENE execution causes every active Hlms type to push
                    // and map a new pass-buffer slot -- confirmed from Ogre-Next's own
                    // HlmsPbs::preparePassBuffer, mPassBuffers[mCurrentPassBuffer++] -- so 4
                    // passes meant up to 4x the per-frame pass-buffer churn compared to 1).
                    {
                        Ogre::CompositorPassSceneDef* passScene;
                        auto pass = targetDef->addPass(Ogre::PASS_SCENE);
                        passScene = static_cast<Ogre::CompositorPassSceneDef*>(pass);

                        passScene->mIncludeOverlays = false;

                        passScene->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;
                        passScene->mShadowNodeRecalculation = Ogre::ShadowNodeRecalculation::SHADOW_NODE_REUSE;

                        passScene->mCameraName = this->cameraComponent->getCamera()->getName();

                        // Covers everything after the reserved 0-2 range, up to (not including)
                        // RENDER_QUEUE_GIZMO = 252, which the PCC overlay pass below handles
                        // separately when active.
                        passScene->mFirstRQ = 3;
                        passScene->mLastRQ = 251;

                        // Do NOT generate normals or update LOD lists here -- this matches what
                        // all three of the original split passes already agreed on (none of
                        // them set these to true), so merging changes nothing behaviourally,
                        // only removes redundant pass boundaries.
                        passScene->mGenNormalsGBuf = false;
                        passScene->mUpdateLodLists = false;

                        passScene->setAllLoadActions(Ogre::LoadAction::Load);
                        passScene->mStoreActionColour[0] = Ogre::StoreAction::StoreOrResolve;
                        passScene->mStoreActionDepth = Ogre::StoreAction::Store;
                        passScene->mStoreActionStencil = Ogre::StoreAction::DontCare;

                        passScene->mProfilingId = "NOWA_Pbs_Render_Scene_Rest_Pass_Scene";

                        if (true == this->usePlanarReflection->getBool())
                        {
                            passScene->mIdentifier = 25001;
                        }

                        // Keeps the effect render queues (distortion, water volume) out of rt0 - only splits when used
                        this->splitScenePassAroundEffectQueues(targetDef, passScene);
                    }

                    // ===== ADD OVERLAY PASS FOR PCC ===== (unchanged, unrelated to this merge)
                    // When PCC is active, we need a separate pass for overlays (RQ 251+)
                    if (true == this->usePCC->getBool())
                    {
                        Ogre::CompositorPassSceneDef* overlayPass = static_cast<Ogre::CompositorPassSceneDef*>(targetDef->addPass(Ogre::PASS_SCENE));

                        overlayPass->setAllLoadActions(Ogre::LoadAction::Load);
                        overlayPass->mStoreActionColour[0] = Ogre::StoreAction::Store;
                        overlayPass->mStoreActionDepth = Ogre::StoreAction::DontCare;
                        overlayPass->mStoreActionStencil = Ogre::StoreAction::DontCare;

                        // RENDER_QUEUE_ALWAYS_PRESENT is drawn in the final composition node, after the post effects
                        overlayPass->mFirstRQ = static_cast<Ogre::uint8>(NOWA::RENDER_QUEUE_ALWAYS_PRESENT + 1u);

                        overlayPass->mIncludeOverlays = false;
                        overlayPass->mUpdateLodLists = false;

                        overlayPass->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;
                        overlayPass->mShadowNodeRecalculation = Ogre::ShadowNodeRecalculation::SHADOW_NODE_REUSE;

                        overlayPass->mProfilingId = "NOWA_Pbs_PCC_Overlays_Pass_Scene";

                        if (true == this->usePlanarReflection->getBool())
                        {
                            overlayPass->mIdentifier = 25001;
                        }
                    }
                }
            }

            if (true == this->useHdr)
            {
                Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("oldLumRt");

                // Clear
                {
                    Ogre::CompositorPassClearDef* passClear;
                    auto pass = targetDef->addPass(Ogre::PASS_CLEAR);
                    passClear = static_cast<Ogre::CompositorPassClearDef*>(pass);

                    passClear->mNumInitialPasses = 1;
                    passClear->mClearColour[0] = Ogre::ColourValue(0.01f, 0.01f, 0.01f, 1.0f);

                    passClear->mProfilingId = "NOWA_Pbs_Hdr_Pass_Clear";
                }
            }

            if (true == this->useDistortion->getBool())
            {
                // R,G = distortion vector (0.5 = none), A = strength
                this->addEffectQueuePass(compositorNodeDefinition, "rt_distortion", DISTORTION_RENDER_QUEUE, Ogre::ColourValue(0.5f, 0.5f, 0.0f, 0.0f), "NOWA_Pbs_Distortion_Pass_Scene");

                this->createDistortionNode();
            }

            if (true == this->useWaterVolume->getBool())
            {
                // R = mask, G/B = front/back depth (normalized), A = intensity - all 0 outside any water volume
                this->addEffectQueuePass(compositorNodeDefinition, "rt_waterVolume", WATER_VOLUME_RENDER_QUEUE, Ogre::ColourValue(0.0f, 0.0f, 0.0f, 0.0f), "NOWA_Pbs_Water_Volume_Pass_Scene");
            }

            if (true == this->useCustomVolume->getBool())
            {
                // R = mask + pulse, G = intensity - all 0 outside any custom volume
                this->addEffectQueuePass(compositorNodeDefinition, "rt_customVolume", CUSTOM_VOLUME_RENDER_QUEUE, Ogre::ColourValue(0.0f, 0.0f, 0.0f, 0.0f), "NOWA_Pbs_Custom_Volume_Pass_Scene");
            }

            // ===== Output channels =====
            unsigned short outputChannelCount = 2; // rt0, rt1

            if (true == this->useHdr)
            {
                outputChannelCount++; // oldLumRt
            }

            if (true == this->useDistortion->getBool())
            {
                outputChannelCount++; // rt_distortion
            }

            if (true == this->useWaterVolume->getBool())
            {
                outputChannelCount++; // rt_waterVolume
            }

            if (true == this->useCustomVolume->getBool())
            {
                outputChannelCount++; // rt_customVolume
            }

            if (true == this->useSSAO)
            {
                outputChannelCount++; // gBufferNormals
            }

            outputChannelCount++; // depthTexture

            compositorNodeDefinition->setNumOutputChannels(outputChannelCount);

            unsigned short outputChannel = 0;

            compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt0"); // 0
            compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt1"); // 1

            if (true == this->useHdr)
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "oldLumRt"); // 2
            }
            if (true == this->useDistortion->getBool())
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt_distortion"); // 3
            }
            if (true == this->useWaterVolume->getBool())
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt_waterVolume");
            }

            if (true == this->useCustomVolume->getBool())
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt_customVolume");
            }

            if (true == this->useSSAO)
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "gBufferNormals");
            }

            compositorNodeDefinition->mapOutputChannel(outputChannel++, "depthTexture");
        }

        this->createFinalRenderNode();

        this->setBackgroundColor(this->backgroundColor->getVector3());
        // For VR: disable this line and use NOWAPbsRenderingNodeVR
        // this->changeViewportRect(0, this->viewportRect->getVector4());

        if (true == this->externalChannels.empty())
        {
            this->externalChannels.resize(1);
            this->externalChannels[0] = Core::getSingletonPtr()->getOgreRenderWindow()->getTexture();
        }

        if (true == this->usePlanarReflection->getBool())
        {
            if (false == this->compositorManager->hasNodeDefinition(this->planarReflectionReflectiveRenderingNode))
            {
                Ogre::CompositorNodeDef* compositorNodeDefinition = compositorManager->addNodeDefinition(this->planarReflectionReflectiveRenderingNode);

                compositorNodeDefinition->addTextureSourceName("rt_renderwindow", 0, Ogre::TextureDefinitionBase::TEXTURE_INPUT);

                unsigned short numTargetPass = 1;
                compositorNodeDefinition->setNumTargetPass(numTargetPass);

                {
                    Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("rt_renderwindow");

                    {
                        // Render Scene
                        {
                            Ogre::CompositorPassSceneDef* passScene;
                            auto pass = targetDef->addPass(Ogre::PASS_SCENE);
                            passScene = static_cast<Ogre::CompositorPassSceneDef*>(pass);

                            passScene->mProfilingId = "NOWA_Pbs_PlanarReflections_Pass_Scene";

                            Ogre::ColourValue color(this->backgroundColor->getVector3().x, this->backgroundColor->getVector3().y, this->backgroundColor->getVector3().z);
                            // passScene->setAllClearColours(color);
                            passScene->setAllLoadActions(Ogre::LoadAction::Clear);
                            passScene->mClearColour[0] = color;

                            passScene->setAllStoreActions(Ogre::StoreAction::StoreOrResolve);
                            passScene->mStoreActionColour[0] = Ogre::StoreAction::StoreOrResolve; // Ogre::StoreAction::StoreAndMultisampleResolve; causes a crash, why?
                            passScene->mStoreActionDepth = Ogre::StoreAction::DontCare;
                            passScene->mStoreActionStencil = Ogre::StoreAction::DontCare;

                            passScene->mIncludeOverlays = false;

                            // passScene->mVisibilityMask = 0xfffffffe;

                            // https://forums.ogre3d.org/viewtopic.php?t=93636
                            // https://forums.ogre3d.org/viewtopic.php?t=94748
                            passScene->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;
                        }

                        // Generate Mipmaps
                        {
                            Ogre::CompositorPassMipmapDef* passMipmap;
                            passMipmap = static_cast<Ogre::CompositorPassMipmapDef*>(targetDef->addPass(Ogre::PASS_MIPMAP));

                            passMipmap->mMipmapGenerationMethod = Ogre::CompositorPassMipmapDef::ComputeHQ;

                            passMipmap->mProfilingId = "NOWA_Pbs_PlanarReflections_Pass_Mipmap";
                        }
                    }
                }
            }
        }
    }

    bool WorkspacePbsComponent::internalCreateWorkspace(Ogre::CompositorWorkspaceDef* workspaceDef)
    {
        // Call base workspace creation, which does already main node connections
        WorkspaceBaseComponent::baseCreateWorkspace(workspaceDef);

        this->addWorkspace(workspaceDef);

        this->setBackgroundColor(this->backgroundColor->getVector3());
        // For VR: disable this line and use NOWAPbsRenderingNodeVR
        // this->changeViewportRect(0, this->viewportRect->getVector4());

        if (this->msaaLevel == 1)
        {
            this->initializeSmaa(SMAA_PRESET_LOW, EdgeDetectionLuma);
        }
        else if (this->msaaLevel == 2)
        {
            this->initializeSmaa(SMAA_PRESET_MEDIUM, EdgeDetectionLuma);
        }
        else if (this->msaaLevel == 4)
        {
            this->initializeSmaa(SMAA_PRESET_HIGH, EdgeDetectionColor);
        }
        else
        {
            this->initializeSmaa(SMAA_PRESET_ULTRA, EdgeDetectionColor);
        }

        if (true == this->useHdr)
        {
            this->initializeHdr(this->msaaLevel);
        }

        return nullptr != this->workspace;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////

    WorkspaceSkyComponent::WorkspaceSkyComponent() : WorkspaceBaseComponent(), skyBoxName(new Variant(WorkspaceSkyComponent::AttrSkyBoxName(), this->attributes))
    {
        Ogre::StringVectorPtr skyNames = Ogre::ResourceGroupManager::getSingleton().findResourceNames("Skies", "*.dds");
        std::vector<Ogre::String> compatibleSkyNames(skyNames.getPointer()->size() + 1);
        unsigned int i = 0;
        for (auto it = skyNames.getPointer()->cbegin(); it != skyNames.getPointer()->cend(); it++)
        {
            compatibleSkyNames[i++] = *it;
        }
        this->skyBoxName->setValue(compatibleSkyNames);
    }

    WorkspaceSkyComponent::~WorkspaceSkyComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceSkyComponent] Destructor workspace sky component for game object: " + this->gameObjectPtr->getName());
    }

    bool WorkspaceSkyComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = WorkspaceBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SkyBoxName")
        {
            this->skyBoxName->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    bool WorkspaceSkyComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceSkyComponent] Init workspace sky component for game object: " + this->gameObjectPtr->getName());

        bool success = WorkspaceBaseComponent::postInit();

        return success;
    }

    void WorkspaceSkyComponent::actualizeValue(Variant* attribute)
    {
        WorkspaceBaseComponent::actualizeValue(attribute);

        if (WorkspaceSkyComponent::AttrSkyBoxName() == attribute->getName())
        {
            this->setSkyBoxName(attribute->getListSelectedValue());
        }
    }

    void WorkspaceSkyComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        WorkspaceBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SkyBoxName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->skyBoxName->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String WorkspaceSkyComponent::getClassName(void) const
    {
        return "WorkspaceSkyComponent";
    }

    Ogre::String WorkspaceSkyComponent::getParentClassName(void) const
    {
        return "WorkspaceBaseComponent";
    }

    void WorkspaceSkyComponent::internalCreateCompositorNode(void)
    {
        if (!this->compositorManager->hasNodeDefinition(this->renderingNodeName))
        {
            Ogre::CompositorNodeDef* compositorNodeDefinition = this->compositorManager->addNodeDefinition(this->renderingNodeName);

            unsigned short numTexturesDefinitions = 2;

            if (true == this->useHdr)
            {
                numTexturesDefinitions++;
            }

            if (true == this->useDistortion->getBool())
            {
                numTexturesDefinitions++;
            }

            if (true == this->useWaterVolume->getBool())
            {
                numTexturesDefinitions++; // rt_waterVolume
            }

            if (true == this->useCustomVolume->getBool())
            {
                numTexturesDefinitions++; // rt_customVolume
            }

            if (true == this->useSSAO)
            {
                numTexturesDefinitions++; // gBufferNormals (only for SSAO)
            }

            numTexturesDefinitions++; // depthTexture (for SSAO or generic use)

            compositorNodeDefinition->setNumLocalTextureDefinitions(numTexturesDefinitions);

            Ogre::TextureDefinitionBase::TextureDefinition* texDef = compositorNodeDefinition->addTextureDefinition("rt0");

            texDef->width = 0;
            texDef->height = 0;

            if (this->superSampling->getReal() <= 0.0f)
            {
                this->superSampling->setValue(1.0f);
            }

            texDef->widthFactor = this->superSampling->getReal();
            texDef->heightFactor = this->superSampling->getReal();
            texDef->textureFlags = Ogre::TextureFlags::RenderToTexture | Ogre::TextureFlags::MsaaExplicitResolve;
            texDef->format = Ogre::PFG_RGBA16_FLOAT;

            if (this->msaaLevel > 1)
            {
                texDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
            }

            // rt_distortion / rt_waterVolume / rt_customVolume texture definitions are created together with their render target views
            // further below in setupEffectQueueRenderTarget().

            if (true == this->useSSAO)
            {
                // gBufferNormals - with explicit_resolve
                Ogre::TextureDefinitionBase::TextureDefinition* gBufferNormalsTexDef = compositorNodeDefinition->addTextureDefinition("gBufferNormals");
                gBufferNormalsTexDef->width = 0;
                gBufferNormalsTexDef->height = 0;
                gBufferNormalsTexDef->widthFactor = this->superSampling->getReal();
                gBufferNormalsTexDef->heightFactor = this->superSampling->getReal();
                gBufferNormalsTexDef->format = Ogre::PFG_R10G10B10A2_UNORM;
                gBufferNormalsTexDef->textureFlags = Ogre::TextureFlags::RenderToTexture;
                if (this->msaaLevel > 1)
                {
                    gBufferNormalsTexDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
                    gBufferNormalsTexDef->textureFlags |= Ogre::TextureFlags::MsaaExplicitResolve;
                }
            }

            // Depth texture for SSAO or generic depth effects
            Ogre::TextureDefinitionBase::TextureDefinition* depthTextureTexDef = compositorNodeDefinition->addTextureDefinition("depthTexture");
            depthTextureTexDef->width = 0;
            depthTextureTexDef->height = 0;
            depthTextureTexDef->widthFactor = this->superSampling->getReal();
            depthTextureTexDef->heightFactor = this->superSampling->getReal();
            depthTextureTexDef->format = Ogre::PFG_D32_FLOAT;
            depthTextureTexDef->textureFlags = Ogre::TextureFlags::RenderToTexture;
            if (this->msaaLevel > 1)
            {
                depthTextureTexDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
            }

            Ogre::RenderTargetViewDef* rtv = compositorNodeDefinition->addRenderTextureView("rt0");
            Ogre::RenderTargetViewEntry attachment;
            attachment.textureName = "rt0";
            rtv->colourAttachments.push_back(attachment);

            if (true == this->useSSAO)
            {
                // MRT: rt0 + gBufferNormals
                Ogre::RenderTargetViewEntry normalsAttachment;
                normalsAttachment.textureName = "gBufferNormals";
                rtv->colourAttachments.push_back(normalsAttachment);
            }

            // Attach depth texture
            rtv->depthAttachment.textureName = "depthTexture";

            texDef = compositorNodeDefinition->addTextureDefinition("rt1");
            texDef->width = 0;
            texDef->height = 0;
            texDef->widthFactor = this->superSampling->getReal();
            texDef->heightFactor = this->superSampling->getReal();
            texDef->format = Ogre::PFG_RGBA16_FLOAT;
            texDef->textureFlags = Ogre::TextureFlags::RenderToTexture | Ogre::TextureFlags::MsaaExplicitResolve;

            if (this->msaaLevel > 1)
            {
                texDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
            }

            rtv = compositorNodeDefinition->addRenderTextureView("rt1");
            attachment.textureName = "rt1";
            rtv->colourAttachments.push_back(attachment);
            rtv->depthBufferId = Ogre::DepthBuffer::POOL_DEFAULT;

            if (true == this->useHdr)
            {
                texDef = compositorNodeDefinition->addTextureDefinition("oldLumRt");
                texDef->width = 1;
                texDef->height = 1;
                texDef->format = Ogre::PFG_R16_FLOAT;
                texDef->textureFlags = Ogre::TextureFlags::RenderToTexture;

                rtv = compositorNodeDefinition->addRenderTextureView("oldLumRt");
                attachment.textureName = "oldLumRt";
                rtv->colourAttachments.push_back(attachment);
                rtv->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH;
            }

            // Effect queue render targets - texture definition AND render target view, both sharing depthTexture as
            // depth attachment (bugfix, see setupEffectQueueRenderTarget()).
            if (true == this->useDistortion->getBool())
            {
                this->setupEffectQueueRenderTarget(compositorNodeDefinition, "rt_distortion");
            }

            if (true == this->useWaterVolume->getBool())
            {
                this->setupEffectQueueRenderTarget(compositorNodeDefinition, "rt_waterVolume");
            }

            if (true == this->useCustomVolume->getBool())
            {
                this->setupEffectQueueRenderTarget(compositorNodeDefinition, "rt_customVolume");
            }

            unsigned short numTargetPass = 1;
            if (true == this->useHdr)
            {
                numTargetPass++;
            }
            if (true == this->useDistortion->getBool())
            {
                numTargetPass++;
            }
            if (true == this->useWaterVolume->getBool())
            {
                numTargetPass++;
            }

            if (true == this->useCustomVolume->getBool())
            {
                numTargetPass++;
            }

            compositorNodeDefinition->setNumTargetPass(numTargetPass);

            // rt0 target
            {
                Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("rt0");

                // Render Scene (RQ 0-1, before sky) -- clear folded directly into this pass's
                // load action instead of a separate PASS_CLEAR, mirroring WorkspacePbsComponent's
                // first pass (which proved this works correctly there). The old separate
                // PASS_CLEAR existed purely to set mClearColour once and store it, immediately
                // followed by this pass loading what was just cleared -- one fewer pass boundary
                // for identical behaviour.
                {
                    Ogre::CompositorPassSceneDef* passScene;
                    auto pass = targetDef->addPass(Ogre::PASS_SCENE);
                    passScene = static_cast<Ogre::CompositorPassSceneDef*>(pass);

                    if (true == this->canUseReflection)
                    {
                        passScene->mExposedTextures.emplace_back(Ogre::IdString("rt1"));
                    }

                    passScene->mClearColour[0] = Ogre::ColourValue(0.2f, 0.4f, 0.6f) * 60.0f;

                    if (true == this->useSSAO)
                    {
                        // Clear the normals buffer to a neutral value
                        passScene->mClearColour[1] = Ogre::ColourValue(0.5f, 0.5f, 1.0f, 1.0f);
                        passScene->mStoreActionColour[1] = Ogre::StoreAction::StoreOrResolve;
                        passScene->mGenNormalsGBuf = true;
                    }

                    passScene->setAllLoadActions(Ogre::LoadAction::Clear);

                    passScene->mStoreActionColour[0] = Ogre::StoreAction::StoreOrResolve;
                    passScene->mStoreActionDepth = Ogre::StoreAction::Store;
                    passScene->mStoreActionStencil = Ogre::StoreAction::Store;

                    if (true == this->usePlanarReflection->getBool())
                    {
                        passScene->mIdentifier = 25001;
                    }

                    passScene->mProfilingId = "NOWA_Sky_Render_Scene_Before_Sky_Pass_Scene";
                    passScene->mCameraName = this->cameraComponent->getCamera()->getName();

                    passScene->mIncludeOverlays = false;
                    passScene->mUpdateLodLists = true;

                    passScene->mFirstRQ = 0;
                    passScene->mLastRQ = 1;
                }

                // Quad pass (Sky) -- must remain its own pass: it sits strictly between the
                // "before sky" RQ range and the "after sky" RQ range, which a single merged
                // PASS_SCENE cannot express (a PASS_SCENE has one contiguous RQ range; the
                // sky quad needs to execute at a specific point IN BETWEEN two RQ bands, not
                // restricted to a queue range itself).
                {
                    Ogre::CompositorPassQuadDef* passQuad;
                    auto pass = targetDef->addPass(Ogre::PASS_QUAD);
                    passQuad = static_cast<Ogre::CompositorPassQuadDef*>(pass);

                    passQuad->mMaterialName = "NOWASkyPostprocess";
                    passQuad->mFrustumCorners = Ogre::CompositorPassQuadDef::CAMERA_DIRECTION;

                    passQuad->setAllLoadActions(Ogre::LoadAction::Load);
                    passQuad->mStoreActionColour[0] = Ogre::StoreAction::Store;

                    if (true == this->useSSAO)
                    {
                        // Don't modify the normals buffer - sky is at infinity
                        passQuad->mStoreActionColour[1] = Ogre::StoreAction::Store;
                    }

                    passQuad->mStoreActionDepth = Ogre::StoreAction::Store;

                    passQuad->mProfilingId = "NOWA_Sky_Pass_Quad";
                }

                // Render Scene: everything after the sky, RQ 2 up to and including
                // RENDER_QUEUE_MAX (255), in ONE pass instead of two. The old separate
                // "gizmo/overlay (RQ 252-255)" pass had IDENTICAL load/store settings to this
                // pass (setAllLoadActions(Load), StoreOrResolve colour, Store depth, DontCare
                // stencil, SHADOW_NODE_REUSE) -- the only differences were mGenNormalsGBuf/
                // mUpdateLodLists, both already false for that range here too. No actual
                // behavioural difference justified a separate pass boundary; merging removes
                // one more pass-buffer map/unmap cycle per frame per active Hlms type
                // (see HlmsPbs::preparePassBuffer / mPassBuffers[mCurrentPassBuffer++]).
                // IMPORTANT: This is the FIRST pass that uses shadows => must NOT be SHADOW_NODE_REUSE.
                {
                    Ogre::CompositorPassSceneDef* passScene;
                    auto pass = targetDef->addPass(Ogre::PASS_SCENE);
                    passScene = static_cast<Ogre::CompositorPassSceneDef*>(pass);

                    if (true == this->canUseReflection)
                    {
                        passScene->mExposedTextures.emplace_back(Ogre::IdString("rt1"));
                    }

                    passScene->mIncludeOverlays = false;

                    passScene->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;

                    // FIX: do NOT reuse here, atlas may be Undefined at startup / after invalidation
                    // If your Ogre has SHADOW_NODE_RECALCULATE, you can set it explicitly.
                    // passScene->mShadowNodeRecalculation = Ogre::ShadowNodeRecalculation::SHADOW_NODE_RECALCULATE;

                    passScene->mCameraName = this->cameraComponent->getCamera()->getName();

                    passScene->mFirstRQ = 2;
                    // Was split at 251/252 -- merged, see comment above. Stops below RENDER_QUEUE_ALWAYS_PRESENT, which is drawn in the final
                    // composition node after the post effects (see createFinalRenderNode). The queues above follow in addScenePassAboveAlwaysPresent.
                    passScene->mLastRQ = NOWA::RENDER_QUEUE_ALWAYS_PRESENT;

                    passScene->setAllLoadActions(Ogre::LoadAction::Load);
                    passScene->mStoreActionColour[0] = Ogre::StoreAction::StoreOrResolve;
                    passScene->mStoreActionDepth = Ogre::StoreAction::Store;
                    passScene->mStoreActionStencil = Ogre::StoreAction::DontCare;

                    if (true == this->useSSAO)
                    {
                        passScene->mGenNormalsGBuf = true;
                        passScene->mStoreActionColour[1] = Ogre::StoreAction::StoreOrResolve;
                    }

                    // Computed once for the full RQ range, correctly, instead of once-true-then-false
                    // across multiple narrower passes.
                    passScene->mUpdateLodLists = true;

                    passScene->mProfilingId = "NOWA_Sky_After_Sky_Pass_Scene";

                    if (true == this->usePlanarReflection->getBool())
                    {
                        passScene->mIdentifier = 25001;
                    }

                    // Keeps the effect render queues (distortion, water volume) out of rt0 - only splits when used
                    this->splitScenePassAroundEffectQueues(targetDef, passScene);

                    // Everything above RENDER_QUEUE_ALWAYS_PRESENT (gizmos etc.), as before in this one pass
                    addScenePassAboveAlwaysPresent(targetDef, passScene);
                }

                // ===== ADD OVERLAY PASS FOR PCC ===== (unchanged, unrelated to this merge)
                if (true == this->usePCC->getBool())
                {
                    Ogre::CompositorPassSceneDef* overlayPass = static_cast<Ogre::CompositorPassSceneDef*>(targetDef->addPass(Ogre::PASS_SCENE));

                    overlayPass->setAllLoadActions(Ogre::LoadAction::Load);
                    overlayPass->mStoreActionColour[0] = Ogre::StoreAction::Store;
                    overlayPass->mStoreActionDepth = Ogre::StoreAction::DontCare;
                    overlayPass->mStoreActionStencil = Ogre::StoreAction::DontCare;

                    // RENDER_QUEUE_ALWAYS_PRESENT is drawn in the final composition node, after the post effects
                    overlayPass->mFirstRQ = static_cast<Ogre::uint8>(NOWA::RENDER_QUEUE_ALWAYS_PRESENT + 1u);

                    overlayPass->mIncludeOverlays = false;
                    overlayPass->mUpdateLodLists = false;

                    overlayPass->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;
                    overlayPass->mShadowNodeRecalculation = Ogre::ShadowNodeRecalculation::SHADOW_NODE_REUSE;

                    overlayPass->mProfilingId = "NOWA_Pbs_PCC_Overlays_Pass_Scene";

                    if (true == this->usePlanarReflection->getBool())
                    {
                        overlayPass->mIdentifier = 25001;
                    }
                }
            }

            if (true == this->useHdr)
            {
                Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("oldLumRt");

                Ogre::CompositorPassClearDef* passClear;
                auto pass = targetDef->addPass(Ogre::PASS_CLEAR);
                passClear = static_cast<Ogre::CompositorPassClearDef*>(pass);

                passClear->mNumInitialPasses = 1;
                passClear->mClearColour[0] = Ogre::ColourValue(0.01f, 0.01f, 0.01f, 1.0f);

                passClear->mProfilingId = "NOWA_Sky_Hdr_Pass_Clear";
            }

            if (true == this->useDistortion->getBool())
            {
                // R,G = distortion vector (0.5 = none), A = strength
                this->addEffectQueuePass(compositorNodeDefinition, "rt_distortion", DISTORTION_RENDER_QUEUE, Ogre::ColourValue(0.5f, 0.5f, 0.0f, 0.0f), "NOWA_Sky_Distortion_Pass_Scene");

                this->createDistortionNode();
            }

            if (true == this->useWaterVolume->getBool())
            {
                // R = mask, G/B = front/back depth (normalized), A = intensity - all 0 outside any water volume
                this->addEffectQueuePass(compositorNodeDefinition, "rt_waterVolume", WATER_VOLUME_RENDER_QUEUE, Ogre::ColourValue(0.0f, 0.0f, 0.0f, 0.0f), "NOWA_Sky_Water_Volume_Pass_Scene");
            }

            if (true == this->useCustomVolume->getBool())
            {
                // R = mask + pulse, G = intensity - all 0 outside any custom volume
                this->addEffectQueuePass(compositorNodeDefinition, "rt_customVolume", CUSTOM_VOLUME_RENDER_QUEUE, Ogre::ColourValue(0.0f, 0.0f, 0.0f, 0.0f), "NOWA_Sky_Custom_Volume_Pass_Scene");
            }

            // ===== Output channels =====
            unsigned short outputChannelCount = 2; // rt0, rt1

            if (true == this->useHdr)
            {
                outputChannelCount++;
            }

            if (true == this->useDistortion->getBool())
            {
                outputChannelCount++; // rt_distortion
            }

            if (true == this->useWaterVolume->getBool())
            {
                outputChannelCount++; // rt_waterVolume
            }

            if (true == this->useCustomVolume->getBool())
            {
                outputChannelCount++; // rt_customVolume
            }

            if (true == this->useSSAO)
            {
                outputChannelCount++; // gBufferNormals
            }

            outputChannelCount++; // depthTexture

            compositorNodeDefinition->setNumOutputChannels(outputChannelCount);

            unsigned short outputChannel = 0;

            compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt0");
            compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt1");

            if (true == this->useHdr)
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "oldLumRt");
            }
            if (true == this->useDistortion->getBool())
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt_distortion");
            }
            if (true == this->useWaterVolume->getBool())
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt_waterVolume");
            }

            if (true == this->useCustomVolume->getBool())
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt_customVolume");
            }

            if (true == this->useSSAO)
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "gBufferNormals");
            }

            compositorNodeDefinition->mapOutputChannel(outputChannel++, "depthTexture");
        }

        this->createFinalRenderNode();

        if (true == this->externalChannels.empty())
        {
            this->externalChannels.resize(1);
            this->externalChannels[0] = Core::getSingletonPtr()->getOgreRenderWindow()->getTexture();
        }

        if (true == this->usePlanarReflection->getBool())
        {
            if (false == this->compositorManager->hasNodeDefinition(this->planarReflectionReflectiveRenderingNode))
            {
                Ogre::CompositorNodeDef* compositorNodeDefinition = compositorManager->addNodeDefinition(this->planarReflectionReflectiveRenderingNode);

                compositorNodeDefinition->addTextureSourceName("rt_renderwindow", 0, Ogre::TextureDefinitionBase::TEXTURE_INPUT);

                unsigned short numTargetPass = 1;
                compositorNodeDefinition->setNumTargetPass(numTargetPass);

                {
                    Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("rt_renderwindow");

                    {
                        // Render Scene
                        {
                            Ogre::CompositorPassSceneDef* passScene;
                            auto pass = targetDef->addPass(Ogre::PASS_SCENE);
                            passScene = static_cast<Ogre::CompositorPassSceneDef*>(pass);

                            passScene->mProfilingId = "NOWA_Sky_PlanarReflections_Pass_Scene";

                            Ogre::ColourValue color(0.2f, 0.4f, 0.6f);
                            // passScene->setAllClearColours(color);
                            passScene->setAllLoadActions(Ogre::LoadAction::Clear);
                            passScene->mClearColour[0] = color;

                            // passScene->setAllStoreActions(Ogre::StoreAction::StoreOrResolve);
                            passScene->mStoreActionColour[0] = Ogre::StoreAction::StoreOrResolve; // Ogre::StoreAction::StoreAndMultisampleResolve; causes a crash, why?
                            passScene->mStoreActionDepth = Ogre::StoreAction::DontCare;
                            passScene->mStoreActionStencil = Ogre::StoreAction::DontCare;

                            passScene->mFirstRQ = 0;
                            passScene->mLastRQ = 2;

                            passScene->mIncludeOverlays = false;

                            // passScene->mVisibilityMask = 0xfffffffe;

                            // https://forums.ogre3d.org/viewtopic.php?t=93636
                            // https://forums.ogre3d.org/viewtopic.php?t=94748
                            passScene->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;
                        }

                        // Sky quad
                        {
                            auto pass = targetDef->addPass(Ogre::PASS_QUAD);
                            Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(pass);

                            passQuad->mMaterialName = "NOWASkyPostprocess";
                            passQuad->mFrustumCorners = Ogre::CompositorPassQuadDef::CAMERA_DIRECTION;

                            passQuad->mProfilingId = "NOWA_Sky_PlanarReflections_Pass_Quad";
                        }

                        // Render Scene
                        {
                            Ogre::CompositorPassSceneDef* passScene;
                            auto pass = targetDef->addPass(Ogre::PASS_SCENE);
                            passScene = static_cast<Ogre::CompositorPassSceneDef*>(pass);
                            passScene->mIncludeOverlays = false;
                            passScene->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;
                            passScene->mShadowNodeRecalculation = Ogre::ShadowNodeRecalculation::SHADOW_NODE_REUSE;
                            passScene->mFirstRQ = 2;

                            passScene->mProfilingId = "NOWA_Sky_Before_Sky_PlanarReflections_Pass_Scene";
                        }

                        // Generate Mipmaps
                        {
                            Ogre::CompositorPassMipmapDef* passMipmap;
                            passMipmap = static_cast<Ogre::CompositorPassMipmapDef*>(targetDef->addPass(Ogre::PASS_MIPMAP));

                            passMipmap->mMipmapGenerationMethod = Ogre::CompositorPassMipmapDef::ComputeHQ;

                            passMipmap->mProfilingId = "NOWA_Sky_PlanarReflections_Pass_Mipmap";
                        }
                    }
                }
            }
        }
    }

    bool WorkspaceSkyComponent::internalCreateWorkspace(Ogre::CompositorWorkspaceDef* workspaceDef)
    {
        // Call base workspace creation, which does already main node connections
        WorkspaceBaseComponent::baseCreateWorkspace(workspaceDef);

        this->addWorkspace(workspaceDef);

        this->changeSkyBox(this->skyBoxName->getListSelectedValue());

        // Is added in CameraComponent
        // AppStateManager::getSingletonPtr()->getWorkspaceModule()->setPrimaryWorkspace(this->gameObjectPtr->getSceneManager(), this->cameraComponent->getCamera(), this);

        if (this->msaaLevel == 1)
        {
            this->initializeSmaa(SMAA_PRESET_LOW, EdgeDetectionLuma);
        }
        else if (this->msaaLevel == 2)
        {
            this->initializeSmaa(SMAA_PRESET_MEDIUM, EdgeDetectionLuma);
        }
        else if (this->msaaLevel == 4)
        {
            this->initializeSmaa(SMAA_PRESET_HIGH, EdgeDetectionColor);
        }
        else
        {
            this->initializeSmaa(SMAA_PRESET_ULTRA, EdgeDetectionColor);
        }

        if (true == this->useHdr)
        {
            this->initializeHdr(this->msaaLevel);
        }

        return nullptr != this->workspace;
    }

    void WorkspaceSkyComponent::changeSkyBox(const Ogre::String& skyBoxName)
    {
        if (nullptr == this->workspace)
        {
            return;
        }

        Ogre::MaterialPtr materialPtr = Ogre::MaterialManager::getSingletonPtr()->getByName("NOWASkyPostprocess");
        if (false == materialPtr.isNull())
        {
            Ogre::Material* material = materialPtr.getPointer();
            Ogre::TextureUnitState* tex = material->getTechnique(0)->getPass(0)->getTextureUnitState(0);
            tex->setCubicTextureName(skyBoxName, true);
            // tex->setEnvironmentMap(true);
            // tex->setNumMipmaps(1024);
            tex->setGamma(8.0);
            tex->setHardwareGammaEnabled(true);
            material->compile();
        }
    }

    void WorkspaceSkyComponent::setSkyBoxName(const Ogre::String& skyBoxName)
    {
        this->skyBoxName->setListSelectedValue(skyBoxName);
        this->changeSkyBox(skyBoxName);
    }

    Ogre::String WorkspaceSkyComponent::getSkyBoxName(void) const
    {
        return this->skyBoxName->getListSelectedValue();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////

    WorkspaceBackgroundComponent::WorkspaceBackgroundComponent() :
        WorkspaceBaseComponent(),
        hardwareGammaEnabled(new Variant(WorkspaceBackgroundComponent::AttrHardwareGammaEnabled(), true, this->attributes)),
        defaultBackgroundBrightness(new Variant(WorkspaceBackgroundComponent::AttrBackgroundBrightness(), 1.0f, this->attributes)),
        activeLayerCount(0),
        backgroundBrightness(1.0f)
    {
        this->defaultBackgroundBrightness->setConstraints(0.0f, 4.0f);
        this->defaultBackgroundBrightness->setDescription("Brightness of the background layers in this scene. 0 = black, 1 = as the pictures are, up to 4 brighter. "
                                                          "E.g. 0.75 for a level that is slightly darker (lower sun / HDR), so the background fits the light.");

        for (size_t i = 0; i < 9; i++)
        {
            this->layerEnabled[i] = 0.0f;
            this->speedsXValues[i] = 0.0f;
            this->speedsYValues[i] = 0.0f;
        }
    }

    WorkspaceBackgroundComponent::~WorkspaceBackgroundComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceBackgroundComponent] Destructor workspace sky component for game object: " + this->gameObjectPtr->getName());
    }

    bool WorkspaceBackgroundComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = WorkspaceBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "HardwareGammaEnabled")
        {
            this->hardwareGammaEnabled->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional, older scenes do not have it.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BackgroundBrightness")
        {
            this->defaultBackgroundBrightness->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.0f), 0.0f, 4.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        // The workspace is created later (postInit) and writes this value into the background material.
        this->backgroundBrightness = this->defaultBackgroundBrightness->getReal();

        return success;
    }

    bool WorkspaceBackgroundComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceBackgroundComponent] Init workspace background component for game object: " + this->gameObjectPtr->getName());

        bool success = WorkspaceBaseComponent::postInit();

        return success;
    }

    bool WorkspaceBackgroundComponent::disconnect(void)
    {
        WorkspaceBaseComponent::disconnect();

        for (size_t i = 0; i < 9; i++)
        {
            this->layerEnabled[i] = 0.0f;
            this->speedsXValues[i] = 0.0f;
            this->speedsYValues[i] = 0.0f;

            Ogre::String closureId = this->gameObjectPtr->getName() + this->getClassName() + "::setBackgroundScrollSpeedY" + Ogre::StringConverter::toString(i);
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(closureId);
        }

        // A script may have faded the background (e.g. Level39 darkness): back to the brightness of the scene.
        this->setBackgroundBrightness(this->defaultBackgroundBrightness->getReal());
        return true;
    }

    void WorkspaceBackgroundComponent::actualizeValue(Variant* attribute)
    {
        WorkspaceBaseComponent::actualizeValue(attribute);

        if (WorkspaceBackgroundComponent::AttrHardwareGammaEnabled() == attribute->getName())
        {
            this->setHardwareGammaEnabled(attribute->getBool());
        }
        else if (WorkspaceBackgroundComponent::AttrBackgroundBrightness() == attribute->getName())
        {
            this->setDefaultBackgroundBrightness(attribute->getReal());
        }
    }

    void WorkspaceBackgroundComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        WorkspaceBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "HardwareGammaEnabled"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->hardwareGammaEnabled->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BackgroundBrightness"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->defaultBackgroundBrightness->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    void WorkspaceBackgroundComponent::setHardwareGammaEnabled(bool hardwareGammaEnabled)
    {
        this->hardwareGammaEnabled->setValue(hardwareGammaEnabled);

        Ogre::String strMaterialName = "NOWABackgroundScroll";

        if (true == this->materialBackgroundPtr.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBackgroundComponent] Could not set: " + this->workspaceName + " because the material: '" + strMaterialName + "' does not exist!");
            throw Ogre::Exception(Ogre::Exception::ERR_ITEM_NOT_FOUND, "Could not create: " + this->workspaceName + " because the material: '" + strMaterialName + "' does not exist!", "NOWA");
        }

        Ogre::Material* material = this->materialBackgroundPtr.getPointer();
        this->passBackground = material->getTechnique(0)->getPass(0);

        Ogre::HlmsSamplerblock samplerblock;
        samplerblock.mU = Ogre::TextureAddressingMode::TAM_WRAP;
        samplerblock.mV = Ogre::TextureAddressingMode::TAM_WRAP;
        samplerblock.mW = Ogre::TextureAddressingMode::TAM_WRAP;
        samplerblock.mMaxAnisotropy = 0;
        samplerblock.mMagFilter = Ogre::FO_POINT;
        samplerblock.mMinFilter = Ogre::FO_POINT;
        samplerblock.mMipFilter = Ogre::FO_NONE;
        samplerblock.setFiltering(Ogre::TextureFilterOptions::TFO_NONE);

        this->passBackground->setSamplerblock(samplerblock);

        for (size_t i = 0; i < this->activeLayerCount; i++)
        {
            Ogre::TextureUnitState* tex = this->passBackground->getTextureUnitState(i);
            if (true == this->hardwareGammaEnabled->getBool())
            {
                tex->setGamma(8.0);
            }
            tex->setHardwareGammaEnabled(hardwareGammaEnabled);
            tex->setNumMipmaps(0);
        }

        material->compile();
    }

    bool WorkspaceBackgroundComponent::getHardwareGammaEnabled(void) const
    {
        return this->hardwareGammaEnabled->getBool();
    }

    Ogre::String WorkspaceBackgroundComponent::getClassName(void) const
    {
        return "WorkspaceBackgroundComponent";
    }

    Ogre::String WorkspaceBackgroundComponent::getParentClassName(void) const
    {
        return "WorkspaceBaseComponent";
    }

    void WorkspaceBackgroundComponent::internalCreateCompositorNode(void)
    {
        if (!this->compositorManager->hasNodeDefinition(this->renderingNodeName))
        {
            Ogre::CompositorNodeDef* compositorNodeDefinition = this->compositorManager->addNodeDefinition(this->renderingNodeName);

            unsigned short numTexturesDefinitions = 2; // rt0, rt1

            if (true == this->useHdr)
            {
                numTexturesDefinitions++;
            }

            if (true == this->useDistortion->getBool())
            {
                numTexturesDefinitions++;
            }

            if (true == this->useWaterVolume->getBool())
            {
                numTexturesDefinitions++; // rt_waterVolume
            }

            if (true == this->useCustomVolume->getBool())
            {
                numTexturesDefinitions++; // rt_customVolume
            }

            if (true == this->useSSAO)
            {
                numTexturesDefinitions++; // gBufferNormals (only for SSAO)
            }

            numTexturesDefinitions++; // depthTexture (for SSAO or generic use)

            compositorNodeDefinition->setNumLocalTextureDefinitions(numTexturesDefinitions);

            Ogre::TextureDefinitionBase::TextureDefinition* texDef = compositorNodeDefinition->addTextureDefinition("rt0");

            if (this->superSampling->getReal() <= 0.0f)
            {
                this->superSampling->setValue(1.0f);
            }

            texDef->width = 0;
            texDef->height = 0;
            texDef->widthFactor = this->superSampling->getReal();
            texDef->heightFactor = this->superSampling->getReal();
            texDef->textureFlags = Ogre::TextureFlags::RenderToTexture | Ogre::TextureFlags::MsaaExplicitResolve;
            texDef->format = Ogre::PFG_RGBA16_FLOAT;

            if (this->msaaLevel > 1)
            {
                texDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
            }

            // rt_distortion / rt_waterVolume / rt_customVolume texture definitions are created together with their render target views
            // further below in setupEffectQueueRenderTarget().

            if (true == this->useSSAO)
            {
                // gBufferNormals - with explicit_resolve
                Ogre::TextureDefinitionBase::TextureDefinition* gBufferNormalsTexDef = compositorNodeDefinition->addTextureDefinition("gBufferNormals");
                gBufferNormalsTexDef->width = 0;
                gBufferNormalsTexDef->height = 0;
                gBufferNormalsTexDef->widthFactor = this->superSampling->getReal();
                gBufferNormalsTexDef->heightFactor = this->superSampling->getReal();
                gBufferNormalsTexDef->format = Ogre::PFG_R10G10B10A2_UNORM;
                gBufferNormalsTexDef->textureFlags = Ogre::TextureFlags::RenderToTexture;
                if (this->msaaLevel > 1)
                {
                    gBufferNormalsTexDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
                    gBufferNormalsTexDef->textureFlags |= Ogre::TextureFlags::MsaaExplicitResolve;
                }
            }

            Ogre::TextureDefinitionBase::TextureDefinition* depthTextureTexDef = compositorNodeDefinition->addTextureDefinition("depthTexture");
            depthTextureTexDef->width = 0;
            depthTextureTexDef->height = 0;
            depthTextureTexDef->widthFactor = this->superSampling->getReal();
            depthTextureTexDef->heightFactor = this->superSampling->getReal();
            depthTextureTexDef->format = Ogre::PFG_D32_FLOAT;
            depthTextureTexDef->textureFlags = Ogre::TextureFlags::RenderToTexture;
            if (this->msaaLevel > 1)
            {
                depthTextureTexDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
            }

            Ogre::RenderTargetViewDef* rtv = compositorNodeDefinition->addRenderTextureView("rt0");
            Ogre::RenderTargetViewEntry attachment;
            attachment.textureName = "rt0";
            rtv->colourAttachments.push_back(attachment);

            if (true == this->useSSAO)
            {
                // MRT: rt0 + gBufferNormals
                Ogre::RenderTargetViewEntry normalsAttachment;
                normalsAttachment.textureName = "gBufferNormals";
                rtv->colourAttachments.push_back(normalsAttachment);
            }

            // Attach depth texture
            rtv->depthAttachment.textureName = "depthTexture";

            texDef = compositorNodeDefinition->addTextureDefinition("rt1");
            texDef->width = 0;
            texDef->height = 0;
            texDef->widthFactor = this->superSampling->getReal();
            texDef->heightFactor = this->superSampling->getReal();
            texDef->format = Ogre::PFG_RGBA16_FLOAT;
            texDef->textureFlags = Ogre::TextureFlags::RenderToTexture | Ogre::TextureFlags::MsaaExplicitResolve;

            if (this->msaaLevel > 1)
            {
                texDef->fsaa = Ogre::StringConverter::toString(this->msaaLevel);
            }

            rtv = compositorNodeDefinition->addRenderTextureView("rt1");
            attachment.textureName = "rt1";
            rtv->colourAttachments.push_back(attachment);
            rtv->depthBufferId = Ogre::DepthBuffer::POOL_DEFAULT;

            if (true == this->useHdr)
            {
                texDef = compositorNodeDefinition->addTextureDefinition("oldLumRt");
                texDef->width = 1;
                texDef->height = 1;
                texDef->format = Ogre::PFG_R16_FLOAT;
                texDef->textureFlags = Ogre::TextureFlags::RenderToTexture;

                rtv = compositorNodeDefinition->addRenderTextureView("oldLumRt");
                attachment.textureName = "oldLumRt";
                rtv->colourAttachments.push_back(attachment);
                rtv->depthBufferId = Ogre::DepthBuffer::POOL_NO_DEPTH;
            }

            // Effect queue render targets - texture definition AND render target view, both sharing depthTexture as
            // depth attachment (bugfix, see setupEffectQueueRenderTarget()).
            if (true == this->useDistortion->getBool())
            {
                this->setupEffectQueueRenderTarget(compositorNodeDefinition, "rt_distortion");
            }

            if (true == this->useWaterVolume->getBool())
            {
                this->setupEffectQueueRenderTarget(compositorNodeDefinition, "rt_waterVolume");
            }

            if (true == this->useCustomVolume->getBool())
            {
                this->setupEffectQueueRenderTarget(compositorNodeDefinition, "rt_customVolume");
            }

            unsigned short numTargetPass = 1;
            if (true == this->useHdr)
            {
                numTargetPass++;
            }
            if (true == this->useDistortion->getBool())
            {
                numTargetPass++;
            }
            if (true == this->useWaterVolume->getBool())
            {
                numTargetPass++;
            }

            if (true == this->useCustomVolume->getBool())
            {
                numTargetPass++;
            }

            compositorNodeDefinition->setNumTargetPass(numTargetPass);

            // rt0 target
            {
                Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("rt0");

                // Render Scene (RQ 0-1, before background) -- clear folded directly into this
                // pass's load action instead of a separate PASS_CLEAR, same fix already applied
                // to WorkspaceSkyComponent. The old separate PASS_CLEAR existed purely to set
                // mClearColour once and store it, immediately followed by this pass loading
                // what was just cleared -- one fewer pass boundary for identical behaviour.
                {
                    Ogre::CompositorPassSceneDef* passScene;
                    auto pass = targetDef->addPass(Ogre::PASS_SCENE);
                    passScene = static_cast<Ogre::CompositorPassSceneDef*>(pass);

                    if (true == this->canUseReflection)
                    {
                        passScene->mExposedTextures.emplace_back(Ogre::IdString("rt1"));
                    }

                    passScene->mClearColour[0] = Ogre::ColourValue(0.2f, 0.4f, 0.6f) * 60.0f;

                    if (true == this->useSSAO)
                    {
                        // Clear the normals buffer to a neutral value
                        passScene->mClearColour[1] = Ogre::ColourValue(0.5f, 0.5f, 1.0f, 1.0f);
                        passScene->mStoreActionColour[1] = Ogre::StoreAction::StoreOrResolve;
                        passScene->mGenNormalsGBuf = true;
                    }

                    passScene->setAllLoadActions(Ogre::LoadAction::Clear);

                    passScene->mStoreActionColour[0] = Ogre::StoreAction::StoreOrResolve;
                    passScene->mStoreActionDepth = Ogre::StoreAction::Store;
                    passScene->mStoreActionStencil = Ogre::StoreAction::Store;

                    passScene->mFirstRQ = 0;
                    passScene->mLastRQ = 1;

                    if (true == this->usePlanarReflection->getBool())
                    {
                        passScene->mIdentifier = 25001;
                    }

                    passScene->mProfilingId = "NOWA_Background_Before_Background_Pass_Scene";
                    passScene->mCameraName = this->cameraComponent->getCamera()->getName();

                    passScene->mIncludeOverlays = false;
                    passScene->mUpdateLodLists = true;
                }

                // Quad pass Background -- must remain its own pass: it sits strictly between the
                // "before background" RQ range and the "after background" RQ range, the same
                // structural requirement as the sky quad in WorkspaceSkyComponent.
                {
                    Ogre::CompositorPassQuadDef* passQuad = static_cast<Ogre::CompositorPassQuadDef*>(targetDef->addPass(Ogre::PASS_QUAD));
                    passQuad->mMaterialName = "NOWABackgroundScroll";
                    passQuad->mFrustumCorners = Ogre::CompositorPassQuadDef::NO_CORNERS;

                    passQuad->setAllLoadActions(Ogre::LoadAction::Load);
                    passQuad->mStoreActionColour[0] = Ogre::StoreAction::Store;

                    if (true == this->useSSAO)
                    {
                        // Don't modify the normals buffer - background is at infinity
                        passQuad->mStoreActionColour[1] = Ogre::StoreAction::Store;
                    }

                    passQuad->mStoreActionDepth = Ogre::StoreAction::Store;

                    passQuad->mProfilingId = "NOWABackgroundScroll_Pass_Quad";
                }

                // Render Scene: everything after the background, RQ 2 up to and including
                // RENDER_QUEUE_MAX (255), in ONE pass instead of two. The old separate
                // "gizmo/overlay (RQ 252-255)" pass had IDENTICAL load/store settings to this
                // pass (setAllLoadActions(Load), StoreOrResolve colour, Store depth, DontCare
                // stencil, SHADOW_NODE_REUSE) -- the only differences were mGenNormalsGBuf/
                // mUpdateLodLists, both already false for that range here too. No actual
                // behavioural difference justified a separate pass boundary; merging removes
                // one more pass-buffer map/unmap cycle per frame per active Hlms type. Same
                // fix already applied to WorkspaceSkyComponent (confirmed: restored 400fps there).
                // IMPORTANT: This is the FIRST pass that uses shadows => must NOT be SHADOW_NODE_REUSE.
                {
                    Ogre::CompositorPassSceneDef* passScene;
                    auto pass = targetDef->addPass(Ogre::PASS_SCENE);
                    passScene = static_cast<Ogre::CompositorPassSceneDef*>(pass);

                    if (true == this->canUseReflection)
                    {
                        passScene->mExposedTextures.emplace_back(Ogre::IdString("rt1"));
                    }

                    passScene->mIncludeOverlays = false;

                    passScene->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;

                    // FIX: do NOT reuse here, atlas may be Undefined at startup / after invalidation.
                    // If your Ogre has SHADOW_NODE_RECALCULATE, you can set it explicitly.
                    // passScene->mShadowNodeRecalculation = Ogre::ShadowNodeRecalculation::SHADOW_NODE_RECALCULATE;

                    passScene->mCameraName = this->cameraComponent->getCamera()->getName();

                    passScene->mFirstRQ = 2;
                    // Was split at 251/252 -- merged, see comment above. Stops below RENDER_QUEUE_ALWAYS_PRESENT, which is drawn in the final
                    // composition node after the post effects (see createFinalRenderNode). The queues above follow in addScenePassAboveAlwaysPresent.
                    passScene->mLastRQ = NOWA::RENDER_QUEUE_ALWAYS_PRESENT;

                    if (true == this->useSSAO)
                    {
                        passScene->mGenNormalsGBuf = true;
                        passScene->mStoreActionColour[1] = Ogre::StoreAction::StoreOrResolve;
                    }

                    // Computed once for the full RQ range, correctly, instead of once-true-then-false
                    // across multiple narrower passes.
                    passScene->mUpdateLodLists = true;

                    passScene->setAllLoadActions(Ogre::LoadAction::Load);
                    passScene->mStoreActionColour[0] = Ogre::StoreAction::StoreOrResolve;
                    passScene->mStoreActionDepth = Ogre::StoreAction::Store;
                    passScene->mStoreActionStencil = Ogre::StoreAction::DontCare;

                    passScene->mProfilingId = "NOWA_Background_After_Background_Pass_Scene";

                    if (true == this->usePlanarReflection->getBool())
                    {
                        passScene->mIdentifier = 25001;
                    }

                    // Keeps the effect render queues (distortion, water volume) out of rt0 - only splits when used
                    this->splitScenePassAroundEffectQueues(targetDef, passScene);

                    // Everything above RENDER_QUEUE_ALWAYS_PRESENT (gizmos etc.), as before in this one pass
                    addScenePassAboveAlwaysPresent(targetDef, passScene);
                }

                // ===== ADD OVERLAY PASS FOR PCC ===== (unchanged, unrelated to this merge)
                if (true == this->usePCC->getBool())
                {
                    Ogre::CompositorPassSceneDef* overlayPass = static_cast<Ogre::CompositorPassSceneDef*>(targetDef->addPass(Ogre::PASS_SCENE));

                    overlayPass->setAllLoadActions(Ogre::LoadAction::Load);
                    overlayPass->mStoreActionColour[0] = Ogre::StoreAction::Store;
                    overlayPass->mStoreActionDepth = Ogre::StoreAction::DontCare;
                    overlayPass->mStoreActionStencil = Ogre::StoreAction::DontCare;

                    // RENDER_QUEUE_ALWAYS_PRESENT is drawn in the final composition node, after the post effects
                    overlayPass->mFirstRQ = static_cast<Ogre::uint8>(NOWA::RENDER_QUEUE_ALWAYS_PRESENT + 1u);

                    overlayPass->mIncludeOverlays = false;
                    overlayPass->mUpdateLodLists = false;

                    overlayPass->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;
                    overlayPass->mShadowNodeRecalculation = Ogre::ShadowNodeRecalculation::SHADOW_NODE_REUSE;

                    overlayPass->mProfilingId = "NOWA_Pbs_PCC_Overlays_Pass_Scene";

                    if (true == this->usePlanarReflection->getBool())
                    {
                        overlayPass->mIdentifier = 25001;
                    }
                }
            }

            if (true == this->useHdr)
            {
                Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("oldLumRt");

                Ogre::CompositorPassClearDef* passClear;
                auto pass = targetDef->addPass(Ogre::PASS_CLEAR);
                passClear = static_cast<Ogre::CompositorPassClearDef*>(pass);

                passClear->mNumInitialPasses = 1;
                passClear->mClearColour[0] = Ogre::ColourValue(0.01f, 0.01f, 0.01f, 1.0f);

                passClear->mProfilingId = "NOWA_Background_Hdr_Pass_Clear";
            }

            if (true == this->useDistortion->getBool())
            {
                // R,G = distortion vector (0.5 = none), A = strength
                this->addEffectQueuePass(compositorNodeDefinition, "rt_distortion", DISTORTION_RENDER_QUEUE, Ogre::ColourValue(0.5f, 0.5f, 0.0f, 0.0f), "NOWA_Background_Distortion_Pass_Scene");

                this->createDistortionNode();
            }

            if (true == this->useWaterVolume->getBool())
            {
                // R = mask, G/B = front/back depth (normalized), A = intensity - all 0 outside any water volume
                this->addEffectQueuePass(compositorNodeDefinition, "rt_waterVolume", WATER_VOLUME_RENDER_QUEUE, Ogre::ColourValue(0.0f, 0.0f, 0.0f, 0.0f), "NOWA_Background_Water_Volume_Pass_Scene");
            }

            if (true == this->useCustomVolume->getBool())
            {
                // R = mask + pulse, G = intensity - all 0 outside any custom volume
                this->addEffectQueuePass(compositorNodeDefinition, "rt_customVolume", CUSTOM_VOLUME_RENDER_QUEUE, Ogre::ColourValue(0.0f, 0.0f, 0.0f, 0.0f), "NOWA_Background_Custom_Volume_Pass_Scene");
            }

            // ===== Output channels =====
            unsigned short outputChannelCount = 2; // rt0, rt1

            if (true == this->useHdr)
            {
                outputChannelCount++;
            }

            if (true == this->useDistortion->getBool())
            {
                outputChannelCount++; // rt_distortion
            }

            if (true == this->useWaterVolume->getBool())
            {
                outputChannelCount++; // rt_waterVolume
            }

            if (true == this->useCustomVolume->getBool())
            {
                outputChannelCount++; // rt_customVolume
            }

            if (true == this->useSSAO)
            {
                outputChannelCount++; // gBufferNormals
            }

            outputChannelCount++; // depthTexture

            compositorNodeDefinition->setNumOutputChannels(outputChannelCount);

            unsigned short outputChannel = 0;

            compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt0");
            compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt1");

            if (true == this->useHdr)
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "oldLumRt");
            }
            if (true == this->useDistortion->getBool())
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt_distortion");
            }
            if (true == this->useWaterVolume->getBool())
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt_waterVolume");
            }

            if (true == this->useCustomVolume->getBool())
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "rt_customVolume");
            }

            if (true == this->useSSAO)
            {
                compositorNodeDefinition->mapOutputChannel(outputChannel++, "gBufferNormals");
            }

            compositorNodeDefinition->mapOutputChannel(outputChannel++, "depthTexture");

            this->createFinalRenderNode();

            if (true == this->externalChannels.empty())
            {
                this->externalChannels.resize(1);
                this->externalChannels[0] = Core::getSingletonPtr()->getOgreRenderWindow()->getTexture();
            }

            if (true == this->usePlanarReflection->getBool())
            {
                if (false == this->compositorManager->hasNodeDefinition(this->planarReflectionReflectiveRenderingNode))
                {
                    Ogre::CompositorNodeDef* compositorNodeDefinition = compositorManager->addNodeDefinition(this->planarReflectionReflectiveRenderingNode);

                    compositorNodeDefinition->addTextureSourceName("rt_renderwindow", 0, Ogre::TextureDefinitionBase::TEXTURE_INPUT);

                    unsigned short numTargetPass = 1;
                    compositorNodeDefinition->setNumTargetPass(numTargetPass);

                    {
                        Ogre::CompositorTargetDef* targetDef = compositorNodeDefinition->addTargetPass("rt_renderwindow");

                        // Render Scene
                        {
                            Ogre::CompositorPassSceneDef* passScene;
                            auto pass = targetDef->addPass(Ogre::PASS_SCENE);
                            passScene = static_cast<Ogre::CompositorPassSceneDef*>(pass);
                            passScene->mProfilingId = "NOWA_Background_PlanarReflection_Pass_Scene";

                            Ogre::ColourValue color(0.2f, 0.4f, 0.6f);
                            passScene->setAllLoadActions(Ogre::LoadAction::Clear);
                            passScene->mClearColour[0] = color;

                            passScene->mStoreActionColour[0] = Ogre::StoreAction::StoreOrResolve;
                            passScene->mStoreActionDepth = Ogre::StoreAction::DontCare;
                            passScene->mStoreActionStencil = Ogre::StoreAction::DontCare;

                            passScene->mFirstRQ = 0;
                            passScene->mLastRQ = 2;

                            passScene->mIncludeOverlays = false;
                            passScene->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;
                        }

                        // Background quad
                        {
                            Ogre::CompositorPassQuadDef* passQuad;
                            auto pass = targetDef->addPass(Ogre::PASS_QUAD);
                            passQuad = static_cast<Ogre::CompositorPassQuadDef*>(pass);

                            passQuad->mMaterialName = "NOWABackgroundScroll";
                            passQuad->mProfilingId = "NOWA_Background_Background_Pass_Quad";
                        }

                        // Render Scene (after background)
                        {
                            Ogre::CompositorPassSceneDef* passScene;
                            auto pass = targetDef->addPass(Ogre::PASS_SCENE);
                            passScene = static_cast<Ogre::CompositorPassSceneDef*>(pass);

                            passScene->mIncludeOverlays = false;
                            passScene->mShadowNode = AppStateManager::getSingletonPtr()->getWorkspaceModule()->shadowNodeName;
                            passScene->mShadowNodeRecalculation = Ogre::ShadowNodeRecalculation::SHADOW_NODE_REUSE;
                            passScene->mFirstRQ = 2;
                            passScene->mProfilingId = "NOWA_Background_After_Background_Pass_Scene";
                        }

                        // Generate Mipmaps
                        {
                            Ogre::CompositorPassMipmapDef* passMipmap;
                            passMipmap = static_cast<Ogre::CompositorPassMipmapDef*>(targetDef->addPass(Ogre::PASS_MIPMAP));

                            passMipmap->mMipmapGenerationMethod = Ogre::CompositorPassMipmapDef::ComputeHQ;

                            passMipmap->mProfilingId = "NOWA_Background_Pass_Mipmap";
                        }
                    }
                }
            }
        }

        Ogre::String strMaterialName = "NOWABackgroundScroll";
        this->materialBackgroundPtr = Ogre::MaterialManager::getSingletonPtr()->getByName(strMaterialName);

        if (true == this->materialBackgroundPtr.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBackgroundComponent] Could not set: " + this->workspaceName + " because the material: '" + strMaterialName + "' does not exist!");
            throw Ogre::Exception(Ogre::Exception::ERR_ITEM_NOT_FOUND, "Could not create: " + this->workspaceName + " because the material: '" + strMaterialName + "' does not exist!", "NOWA");
        }

        Ogre::Material* material = this->materialBackgroundPtr.getPointer();
        this->passBackground = material->getTechnique(0)->getPass(0);
    }

    bool WorkspaceBackgroundComponent::internalCreateWorkspace(Ogre::CompositorWorkspaceDef* workspaceDef)
    {
        // Call base workspace creation, which does already main node connections
        WorkspaceBaseComponent::baseCreateWorkspace(workspaceDef);

        Ogre::String strMaterialName = "NOWABackgroundScroll";
        this->materialBackgroundPtr = Ogre::MaterialManager::getSingletonPtr()->getByName(strMaterialName);

        if (true == this->materialBackgroundPtr.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBackgroundComponent] Could not set: " + this->workspaceName + " because the material: '" + strMaterialName + "' does not exist!");
            throw Ogre::Exception(Ogre::Exception::ERR_ITEM_NOT_FOUND, "Could not create: " + this->workspaceName + " because the material: '" + strMaterialName + "' does not exist!", "NOWA");
        }

        Ogre::Material* material = this->materialBackgroundPtr.getPointer();
        this->passBackground = material->getTechnique(0)->getPass(0);

        Ogre::HlmsSamplerblock samplerblock;
        samplerblock.mU = Ogre::TextureAddressingMode::TAM_WRAP;
        samplerblock.mV = Ogre::TextureAddressingMode::TAM_WRAP;
        samplerblock.mW = Ogre::TextureAddressingMode::TAM_WRAP;
        samplerblock.mMaxAnisotropy = 1;
        samplerblock.mMagFilter = Ogre::FO_POINT;
        samplerblock.mMinFilter = Ogre::FO_POINT;
        samplerblock.mMipFilter = Ogre::FO_NONE;
        samplerblock.setFiltering(Ogre::TextureFilterOptions::TFO_NONE);

        this->passBackground->setSamplerblock(samplerblock);

        for (size_t i = 0; i < 9; i++)
        {
            Ogre::TextureUnitState* tex = this->passBackground->getTextureUnitState(i);

            if (true == this->hardwareGammaEnabled->getBool())
            {
                tex->setGamma(8.0);
            }
            tex->setHardwareGammaEnabled(this->hardwareGammaEnabled->getBool());
            tex->setNumMipmaps(0);
        }

        // The material is shared by all scenes: a scene that was darkened (setBackgroundBrightness) would leave its brightness in the
        // material for the next one. So every new workspace writes the brightness of its own component (1 for a new scene).
        this->passBackground->getFragmentProgramParameters()->setNamedConstant("brightness", this->backgroundBrightness);

        material->compile();

        this->addWorkspace(workspaceDef);

        if (this->msaaLevel == 1)
        {
            this->initializeSmaa(SMAA_PRESET_LOW, EdgeDetectionLuma);
        }
        else if (this->msaaLevel == 2)
        {
            this->initializeSmaa(SMAA_PRESET_MEDIUM, EdgeDetectionLuma);
        }
        else if (this->msaaLevel == 4)
        {
            this->initializeSmaa(SMAA_PRESET_HIGH, EdgeDetectionColor);
        }
        else
        {
            this->initializeSmaa(SMAA_PRESET_ULTRA, EdgeDetectionColor);
        }

        if (true == this->useHdr)
        {
            this->initializeHdr(this->msaaLevel);
        }

        return nullptr != this->workspace;
    }

    void WorkspaceBackgroundComponent::removeWorkspace(void)
    {
        WorkspaceBaseComponent::removeWorkspace();

        if (false == this->materialBackgroundPtr.isNull())
        {
            this->materialBackgroundPtr.setNull();
        }

        // NOWA::GraphicsModule::getInstance()->removeTrackedPass(this->passBackground);

        this->passBackground = nullptr;
    }

    void WorkspaceBackgroundComponent::changeBackground(unsigned short index, const Ogre::String& backgroundTextureName)
    {
        if (index >= 9)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBackgroundComponent] Invalid layer index: " + Ogre::StringConverter::toString(index));
            return;
        }

        this->layerEnabled[index] = 1.0f;

        Ogre::String strMaterialName = "NOWABackgroundScroll";
        this->materialBackgroundPtr = Ogre::MaterialManager::getSingletonPtr()->getByName(strMaterialName);

        if (this->materialBackgroundPtr.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBackgroundComponent] Could not set: " + this->workspaceName + " because the material: '" + strMaterialName + "' does not exist!");
            throw Ogre::Exception(Ogre::Exception::ERR_ITEM_NOT_FOUND, "Could not create: " + this->workspaceName + " because the material: '" + strMaterialName + "' does not exist!", "NOWA");
        }

        Ogre::Material* material = this->materialBackgroundPtr.getPointer();
        this->passBackground = material->getTechnique(0)->getPass(0);

        // Update layer enabled flags
        this->passBackground->getFragmentProgramParameters()->setNamedConstant("layerEnabled", this->layerEnabled, 9, 1);

        // Change background texture
        Ogre::TextureUnitState* tex = this->passBackground->getTextureUnitState(index);
        tex->setNumMipmaps(0);
        tex->setTextureName(backgroundTextureName);

        // Set proper texture addressing for scrolling
        // tex->setTextureAddressingMode(Ogre::TextureUnitState::TAM_WRAP);

        if (this->hardwareGammaEnabled->getBool())
        {
            tex->setGamma(8.0);
        }
        tex->setHardwareGammaEnabled(this->hardwareGammaEnabled->getBool());

        this->materialBackgroundPtr->compile();
    }

    void WorkspaceBackgroundComponent::resetBackgroundScrollPosition(unsigned short index)
    {
        if (index >= 9)
        {
            return;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, index]()
        {
            this->speedsXValues[index] = 0.0f;
            this->speedsYValues[index] = 0.0f;
            if (nullptr != this->passBackground)
            {
                this->passBackground->getFragmentProgramParameters()->setNamedConstant("speedsX", this->speedsXValues, 9, 1);
                this->passBackground->getFragmentProgramParameters()->setNamedConstant("speedsY", this->speedsYValues, 9, 1);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceBackgroundComponent::resetBackgroundScrollPosition");
    }

    void WorkspaceBackgroundComponent::setBackgroundScrollSpeedX(unsigned short index, Ogre::Real speedX)
    {
        if (index >= 9)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBackgroundComponent] Invalid layer index for X speed: " + Ogre::StringConverter::toString(index));
            return;
        }

        if (nullptr != this->passBackground)
        {
            auto closureFunction = [this, index, speedX](Ogre::Real renderDt)
            {
                if (nullptr == this->passBackground)
                {
                    return;
                }

                // SpeedX is now genuinely a VELOCITY (uv units per second), not an
                // already-integrated position computed on the logic thread. This closure
                // integrates it itself, right here, using the RENDER thread's own renderDt -
                // finally actually used, it was accepted but ignored before. Re-registering this
                // closure every logic tick (see below, unchanged from before) only ever swaps in
                // the latest captured velocity value; between two logic ticks, the render thread
                // keeps calling this SAME closure body every render frame with the stale-but-
                // still-correct velocity and a fresh renderDt each time, so the position advances
                // smoothly at render frame rate instead of jumping once per logic tick (the
                // stutter) - and everything touching passBackground/setNamedConstant still runs
                // exclusively on the render thread, same as always.
                this->speedsXValues[index] += speedX * renderDt;
                this->speedsXValues[index] = fmodf(this->speedsXValues[index] + 2.0f, 2.0f); // Wrap between [0,2)
                this->passBackground->getFragmentProgramParameters()->setNamedConstant("speedsX", this->speedsXValues, 9, 1);
            };

            const Ogre::String closureId = this->gameObjectPtr->getName() + this->getClassName() + "::setBackgroundScrollSpeedX" + Ogre::StringConverter::toString(index);
            NOWA::GraphicsModule::getInstance()->updateTrackedClosure(closureId, closureFunction, false);
        }
    }

    void WorkspaceBackgroundComponent::setBackgroundScrollSpeedY(unsigned short index, Ogre::Real speedY)
    {
        if (index >= 9)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceBackgroundComponent] Invalid layer index for Y speed: " + Ogre::StringConverter::toString(index));
            return;
        }

        if (nullptr != this->passBackground)
        {
            auto closureFunction = [this, index, speedY](Ogre::Real renderDt)
            {
                if (nullptr == this->passBackground)
                {
                    return;
                }

                // See setBackgroundScrollSpeedX above - identical reasoning.
                this->speedsYValues[index] += speedY * renderDt;
                this->speedsYValues[index] = fmodf(this->speedsYValues[index] + 2.0f, 2.0f); // Wrap between [0,2)
                this->passBackground->getFragmentProgramParameters()->setNamedConstant("speedsY", this->speedsYValues, 9, 1);
            };

            const Ogre::String closureId = this->gameObjectPtr->getName() + this->getClassName() + "::setBackgroundScrollSpeedY" + Ogre::StringConverter::toString(index);
            NOWA::GraphicsModule::getInstance()->updateTrackedClosure(closureId, closureFunction, false);
        }
    }

    void WorkspaceBackgroundComponent::setBackgroundBrightness(Ogre::Real backgroundBrightness)
    {
        backgroundBrightness = Ogre::Math::Clamp(backgroundBrightness, 0.0f, 4.0f);
        // A fade calls this every frame: an unchanged value is not sent again.
        if (backgroundBrightness == this->backgroundBrightness)
        {
            return;
        }
        this->backgroundBrightness = backgroundBrightness;

        if (true == this->materialBackgroundPtr.isNull())
        {
            return;
        }

        // The material and not 'this' is captured: the command does not wait, the component may be gone when it runs.
        Ogre::MaterialPtr materialBackgroundPtr = this->materialBackgroundPtr;
        NOWA::GraphicsModule::RenderCommand renderCommand = [materialBackgroundPtr, backgroundBrightness]()
        {
            if (true == materialBackgroundPtr.isNull() || 0 == materialBackgroundPtr->getNumTechniques())
            {
                return;
            }
            Ogre::Pass* pass = materialBackgroundPtr->getTechnique(0)->getPass(0);
            if (nullptr != pass)
            {
                pass->getFragmentProgramParameters()->setNamedConstant("brightness", backgroundBrightness);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "WorkspaceBackgroundComponent::setBackgroundBrightness");
    }

    Ogre::Real WorkspaceBackgroundComponent::getBackgroundBrightness(void) const
    {
        return this->backgroundBrightness;
    }

    void WorkspaceBackgroundComponent::setDefaultBackgroundBrightness(Ogre::Real defaultBackgroundBrightness)
    {
        defaultBackgroundBrightness = Ogre::Math::Clamp(defaultBackgroundBrightness, 0.0f, 4.0f);
        this->defaultBackgroundBrightness->setValue(defaultBackgroundBrightness);
        this->setBackgroundBrightness(defaultBackgroundBrightness);
    }

    Ogre::Real WorkspaceBackgroundComponent::getDefaultBackgroundBrightness(void) const
    {
        return this->defaultBackgroundBrightness->getReal();
    }

    // Lua registration part

    WorkspaceBackgroundComponent* getWorkspaceBackgroundComponent(GameObject* gameObject)
    {
        return makeStrongPtr<WorkspaceBackgroundComponent>(gameObject->getComponent<WorkspaceBackgroundComponent>()).get();
    }

    void WorkspaceBackgroundComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<WorkspaceBackgroundComponent, GameObjectComponent>("WorkspaceBackgroundComponent")
                .def("setBackgroundBrightness", &WorkspaceBackgroundComponent::setBackgroundBrightness)
                .def("getBackgroundBrightness", &WorkspaceBackgroundComponent::getBackgroundBrightness)
                .def("setDefaultBackgroundBrightness", &WorkspaceBackgroundComponent::setDefaultBackgroundBrightness)
                .def("getDefaultBackgroundBrightness", &WorkspaceBackgroundComponent::getDefaultBackgroundBrightness)];

        LuaScriptApi::getInstance()->addClassToCollection("WorkspaceBackgroundComponent", "class inherits GameObjectComponent", WorkspaceBackgroundComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("WorkspaceBackgroundComponent", "void setBackgroundBrightness(float brightness)",
            "Sets the brightness of all background layers (multiplies their colour), e.g. for a level that gets dark. 0 = black, 1 = as the pictures are (default), up to 4. "
            "Can be called every frame for a fade. Not saved, every scene starts with its attribute 'Background Brightness'.");
        LuaScriptApi::getInstance()->addClassToCollection("WorkspaceBackgroundComponent", "float getBackgroundBrightness()", "Gets the brightness of the background layers.");
        LuaScriptApi::getInstance()->addClassToCollection("WorkspaceBackgroundComponent", "void setDefaultBackgroundBrightness(float brightness)",
            "Sets the saved start brightness of the background layers of this scene (attribute 'Background Brightness') and applies it. 0 = black, 1 = as the pictures are.");
        LuaScriptApi::getInstance()->addClassToCollection("WorkspaceBackgroundComponent", "float getDefaultBackgroundBrightness()", "Gets the saved start brightness of the background layers of this scene.");

        gameObjectClass.def("getWorkspaceBackgroundComponent", &getWorkspaceBackgroundComponent);
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "WorkspaceBackgroundComponent getWorkspaceBackgroundComponent()", "Gets the component. This can be used if the game object this component just once.");

        gameObjectControllerClass.def("castWorkspaceBackgroundComponent", &GameObjectController::cast<WorkspaceBackgroundComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "WorkspaceBackgroundComponent castWorkspaceBackgroundComponent(WorkspaceBackgroundComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    void WorkspaceBackgroundComponent::compileBackgroundMaterial(void)
    {
        auto materialBackgroundPtr = this->materialBackgroundPtr;
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, materialBackgroundPtr]()
        {
            materialBackgroundPtr->compile();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "BackgroundScrollComponent::compileBackgroundMaterial");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////

    WorkspaceCustomComponent::WorkspaceCustomComponent() : WorkspaceBaseComponent(), customWorkspaceName(new Variant(WorkspaceCustomComponent::AttrCustomWorkspaceName(), Ogre::String("PbsCustomWorkspace"), this->attributes))
    {
    }

    WorkspaceCustomComponent::~WorkspaceCustomComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceCustomComponent] Destructor workspace custom component for game object: " + this->gameObjectPtr->getName());
    }

    bool WorkspaceCustomComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = WorkspaceBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CustomWorkspaceName")
        {
            this->customWorkspaceName->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    bool WorkspaceCustomComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceCustomComponent] Init workspace custom component for game object: " + this->gameObjectPtr->getName());

        bool success = WorkspaceBaseComponent::postInit();

        return success;
    }

    void WorkspaceCustomComponent::actualizeValue(Variant* attribute)
    {
        WorkspaceBaseComponent::actualizeValue(attribute);

        if (WorkspaceCustomComponent::AttrCustomWorkspaceName() == attribute->getName())
        {
            this->setCustomWorkspaceName(attribute->getString());
        }
    }

    void WorkspaceCustomComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        WorkspaceBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CustomWorkspaceName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->customWorkspaceName->getString())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String WorkspaceCustomComponent::getClassName(void) const
    {
        return "WorkspaceCustomComponent";
    }

    Ogre::String WorkspaceCustomComponent::getParentClassName(void) const
    {
        return "WorkspaceBaseComponent";
    }

    void WorkspaceCustomComponent::internalInitWorkspaceData(void)
    {
    }

    void WorkspaceCustomComponent::internalCreateCompositorNode(void)
    {
        if (false == this->customWorkspaceName->getString().empty())
        {
            this->workspaceName = this->customWorkspaceName->getString();
        }
    }

    bool WorkspaceCustomComponent::internalCreateWorkspace(Ogre::CompositorWorkspaceDef* workspaceDef)
    {
        // Do not call base workspace creation, which does already main node connections, because just a custom script is used
        // WorkspaceBaseComponent::baseCreateWorkspace(workspaceDef);

        if (false == this->customWorkspaceName->getString().empty())
        {
            const Ogre::IdString workspaceNameId(this->customWorkspaceName->getString());

            if (false == AppStateManager::getSingletonPtr()->getWorkspaceModule()->getCompositorManager()->hasWorkspaceDefinition(workspaceNameId))
            {
                Ogre::ColourValue color(this->backgroundColor->getVector3().x, this->backgroundColor->getVector3().y, this->backgroundColor->getVector3().z);
                this->compositorManager->createBasicWorkspaceDef(this->customWorkspaceName->getString(), color, Ogre::IdString());
            }

            // If prior ws component has some channels defined
            if (true == this->externalChannels.empty())
            {
                this->externalChannels.resize(1);
                this->externalChannels[0] = Core::getSingletonPtr()->getOgreRenderWindow()->getTexture();
            }

            this->workspace = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getCompositorManager()->addWorkspace(this->gameObjectPtr->getSceneManager(), externalChannels, this->cameraComponent->getCamera(),
                this->customWorkspaceName->getString(), true);
        }

        return nullptr != this->workspace;
    }

    void WorkspaceCustomComponent::setCustomWorkspaceName(const Ogre::String& customWorkspaceName)
    {
        this->customWorkspaceName->setValue(customWorkspaceName);
        this->createWorkspace();
    }

    Ogre::String WorkspaceCustomComponent::getCustomWorkspaceName(void) const
    {
        return this->customWorkspaceName->getString();
    }

}; // namespace end