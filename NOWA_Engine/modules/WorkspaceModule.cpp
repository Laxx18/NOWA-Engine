#include "NOWAPrecompiled.h"
#include "WorkspaceModule.h"
#include "GraphicsModule.h"
#include "camera/CameraManager.h"
#include "gameObject/WorkspaceComponents.h"
#include "gameobject/CameraComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/ProceduralFoliageVolumeComponentBase.h"
#include "main/AppStateManager.h"
#include "main/Core.h"

#include "Compositor/OgreCompositorWorkspaceListener.h"
#include "OgreHlmsCompute.h"
#include "OgreHlmsComputeJob.h"
#include "OgreLwString.h"
#include "OgrePixelFormatGpu.h"

namespace NOWA
{
    WorkspaceModule::WorkspaceModule(const Ogre::String& appStateName) :
        appStateName(appStateName),
        hlms(nullptr),
        pbs(nullptr),
        unlit(nullptr),
        hlmsManager(nullptr),
        compositorManager(nullptr),
        shadowFilter(Ogre::HlmsPbs::PCF_4x4),
        ambientLightMode(Ogre::HlmsPbs::AmbientAutoNormal),
        splitScreenScenarioActive(false),
        adaptiveCurrentLevel(0),
        adaptiveTargetMs(16.6f),
        adaptiveAvgFrameTimeMs(0.0f),
        adaptiveCooldownMs(0.0f),
        adaptiveOverloadMs(0.0f),
        adaptiveHeadroomMs(0.0f)
    {
        // Get hlms data
        this->hlms = Core::getSingletonPtr()->getOgreRoot()->getHlmsManager()->getHlms(Ogre::HLMS_PBS);
        // assert(dynamic_cast<Ogre::HlmsPbs*>(hlms));
        this->pbs = static_cast<Ogre::HlmsPbs*>(hlms);
        // Attention: Just a Test!
        this->pbs->setDefaultBrdfWithDiffuseFresnel(true);
        // assert(dynamic_cast<Ogre::HlmsUnlit*>(hlms));
        this->unlit = static_cast<Ogre::HlmsUnlit*>(hlms);
        this->hlmsManager = Core::getSingletonPtr()->getOgreRoot()->getHlmsManager();
        this->compositorManager = Core::getSingletonPtr()->getOgreRoot()->getCompositorManager2();
    }

    WorkspaceModule::~WorkspaceModule()
    {
    }

    void WorkspaceModule::destroyContent(Ogre::SceneManager* sceneManager)
    {
        auto it = this->workspaceMap.begin();
        while (it != this->workspaceMap.end())
        {
            Ogre::Camera* camera = it->first;

            // A camera always belongs to exactly one scene manager, so this cleanly separates
            // several scenes loaded one after another inside the same app state.
            bool belongsToSceneManager = (nullptr == sceneManager);
            if (false == belongsToSceneManager && nullptr != camera)
            {
                belongsToSceneManager = (camera->getSceneManager() == sceneManager);
            }

            if (false == belongsToSceneManager)
            {
                ++it;
                continue;
            }

            if (it->second.isDummy)
            {
                auto workspace = it->second.workspace;
                auto compositorManager = this->compositorManager;

                NOWA::GraphicsModule::RenderCommand renderCommand = [workspace, compositorManager]()
                {
                    compositorManager->removeWorkspace(workspace);
                };
                GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::RemoveDummyWorkspace");
            }

            it = this->workspaceMap.erase(it);
        }

        // Only reset split screen and adaptive quality when really everything is gone, otherwise a
        // scene still alive in this app state would silently lose its settings.
        if (true == this->workspaceMap.empty())
        {
            this->splitScreenScenarioActive = false;
            this->adaptiveCurrentLevel = 0;
            this->adaptiveTargetMs = 16.6f;
            this->adaptiveAvgFrameTimeMs = 0.0f;
            this->adaptiveCooldownMs = 0.0f;
            this->adaptiveOverloadMs = 0.0f;
            this->adaptiveHeadroomMs = 0.0f;
        }
    }

    Ogre::Hlms* WorkspaceModule::getHlms(void) const
    {
        return this->hlms;
    }

    Ogre::HlmsPbs* WorkspaceModule::getHlmsPbs(void) const
    {
        return this->pbs;
    }

    Ogre::HlmsUnlit* WorkspaceModule::getHlmsUnlit(void) const
    {
        return this->unlit;
    }

    Ogre::HlmsManager* WorkspaceModule::getHlmsManager(void) const
    {
        return this->hlmsManager;
    }

    Ogre::CompositorManager2* WorkspaceModule::getCompositorManager(void) const
    {
        return this->compositorManager;
    }

    void WorkspaceModule::setShadowQuality(Ogre::HlmsPbs::ShadowFilter shadowFilter, bool recreateWorkspace)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, shadowFilter]()
        {
            this->shadowFilter = shadowFilter;
            if (nullptr == this->pbs)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceModule] Cannot set shadow quality, because there is no valid workspace. Please create first a workspace!");
                return;
            }
            // #ifndef _DEBUG
            //		this->pbs->setShadowSettings(shadowFilter);
            // #else
            //		this->pbs->setShadowSettings(Ogre::HlmsPbs::PCF_2x2);
            // #endif

            this->pbs->setShadowSettings(shadowFilter);

            // Causes with Ogre2.2 ugly memory crash with OgreHlmsPbs and mIrradianceVolume
            //		if (Ogre::HlmsPbs::ExponentialShadowMaps == shadowFilter)
            //		{
            //			/** Sets the 'K' parameter of ESM filter. Defaults to 600.
            //            Small values will give weak shadows, and light bleeding (specially if the
            //            caster is close to the receiver; particularly noticeable at contact points).
            //            It also gives the chance of over darkening to appear (the shadow of a small
            //            caster in front of a large caster looks darker; thus the large caster appers
            //            like if it were made of glass instead of being solid).
            //            Large values give strong, dark shadows; but the higher the value, the more
            //            you push floating point limits.
            //            This value is related to K in MiscUtils::setGaussianLogFilterParams. You don't
            //            have to set them to the same value; but you'll notice that if you change this
            //            value here, you'll likely have to change the log filter's too.
            //        @param K
            //            In range (0; infinite).
            //        */
            //// Attention: Make this configurable?
            //			this->pbs->setEsmK(10000);
            //			this->unlit->setEsmK(10000);
            //			this->unlit->setShadowSettings(true); // use exponential shadow map
            //			// "QUALITY WARNING: It is highly recommended that you call mHlmsManager->setShadowMappingUseBackFaces( false ) when using Exponential Shadow Maps (HlmsUnlit::setShadowSettings)
            //			this->hlmsManager->setShadowMappingUseBackFaces(false);
            //		}
            //		else
            //		{
            //			this->pbs->setEsmK(600);
            //			this->unlit->setEsmK(600);
            //			this->unlit->setShadowSettings(false); // use exponential shadow map
            //			// "QUALITY WARNING: It is highly recommended that you call mHlmsManager->setShadowMappingUseBackFaces( false ) when using Exponential Shadow Maps (HlmsUnlit::setShadowSettings)
            //			this->hlmsManager->setShadowMappingUseBackFaces(true);
            //		}

            // When set to exponential, set use back faces false was recommended in function setShadowSettings
            /*if (3 == shadowFilter)
            {
            // Does crash
                this->hlmsManager->setShadowMappingUseBackFaces(false);
            }*/

            if (Ogre::HlmsPbs::ExponentialShadowMaps == shadowFilter)
            {
                /*
                Note: Exponential shadows and outdoors aren't a good fit.
                However sometimes it works well. Assuming this is the case:
                The exact problem is caused by Terra not casting regular shadows; which works fine with most solutions like PCF, but it doesn't with exponential shadow maps dislike large depth discontinuities (which are caused by having no 'floor' in
                the shadow map) To workaround the problems you're having, you could try drawing a very large plane (or multiples ones if you have lots of mountains) below the terrain, casting shadows but invisible to screen (use visibility masks or
                render queues to have it only cast shadows without being on screen). That should solve the exponential shadow map issues; but I can't guarantee exp. shadow maps will look good on exteriors.
                */

                Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
                Ogre::HlmsCompute* hlmsCompute = hlmsManager->getComputeHlms();

                // hlmsManager->setShadowMappingUseBackFaces(false);

                /*if(hlmsManager->getShadowMappingUseBackFaces())
                {
                    Ogre::LogManager::getSingleton().logMessage("[WorkspaceModule]: QUALITY WARNING: It is highly recommended that you call "
                                "mHlmsManager->setShadowMappingUseBackFaces( false ) when using Exponential "
                                "Shadow Maps (HlmsPbs::setShadowSettings)" );
                }*/

                // For ESM, setup the filter settings (radius and gaussian deviation).
                // It controls how blurry the shadows will look.

                Ogre::uint8 kernelRadius = 8;
                float gaussianDeviationFactor = 0.5f;
                Ogre::uint16 K = 80;
                Ogre::HlmsComputeJob* job = 0;

                // Setup compute shader filter (faster for large kernels; but
                // beware of mobile hardware where compute shaders are slow)
                // For reference large kernels means kernelRadius > 2 (approx)
                job = hlmsCompute->findComputeJob("ESM/GaussianLogFilterH");
                this->setGaussianLogFilterParams(job, kernelRadius, gaussianDeviationFactor, K);
                job = hlmsCompute->findComputeJob("ESM/GaussianLogFilterV");
                this->setGaussianLogFilterParams(job, kernelRadius, gaussianDeviationFactor, K);

                // Setup pixel shader filter (faster for small kernels, also to use as a fallback
                // on GPUs that don't support compute shaders, or where compute shaders are slow).
                this->setGaussianLogFilterParams("ESM/GaussianLogFilterH", kernelRadius, gaussianDeviationFactor, K);
                this->setGaussianLogFilterParams("ESM/GaussianLogFilterV", kernelRadius, gaussianDeviationFactor, K);

                Ogre::RenderSystem* renderSystem = Core::getSingletonPtr()->getOgreRoot()->getRenderSystem();

                const Ogre::RenderSystemCapabilities* capabilities = renderSystem->getCapabilities();
                bool hasCompute = capabilities->hasCapability(Ogre::RSC_COMPUTE_PROGRAM);

                if (!hasCompute)
                {
                    // There's no choice.
                    this->shadowNodeName = "NOWAESMShadowNodePixelShader";
                }
                else
                {
                    this->shadowNodeName = "NOWAESMShadowNodeCompute";
                }
            }
            else
            {
                this->shadowNodeName = "NOWAShadowNode";
            }
        };
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::setShadowQuality");

        if (true == recreateWorkspace)
        {
            auto workspaceComponent = this->getPrimaryWorkspaceComponent();
            if (nullptr != workspaceComponent)
            {
                workspaceComponent->createWorkspace();
            }
        }
    }

    Ogre::HlmsPbs::ShadowFilter WorkspaceModule::getShadowQuality(void) const
    {
        return this->shadowFilter;
    }

    void WorkspaceModule::setAmbientLightMode(Ogre::HlmsPbs::AmbientLightMode ambientLightMode)
    {
        this->ambientLightMode = ambientLightMode;
        if (nullptr == this->pbs)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceModule] cannot set ambient light mode, because there is no valid workspace. Please create first a workspace!");
            return;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, ambientLightMode]()
        {
            this->pbs->setAmbientLightMode(ambientLightMode);
        };
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::setAmbientLightMode");
    }

    Ogre::HlmsPbs::AmbientLightMode WorkspaceModule::getAmbientLightMode(void) const
    {
        return this->ambientLightMode;
    }

    void WorkspaceModule::setGaussianLogFilterParams(Ogre::HlmsComputeJob* job, Ogre::uint8 kernelRadius, Ogre::Real gaussianDeviationFactor, Ogre::uint16 K)
    {
        assert(!(kernelRadius & 0x01) && "kernelRadius must be even!");

        if (job->getProperty("kernel_radius") != kernelRadius)
        {
            job->setProperty("kernel_radius", kernelRadius);
        }
        if (job->getProperty("K") != K)
        {
            job->setProperty("K", K);
        }

        Ogre::ShaderParams& shaderParams = job->getShaderParams("default");

        std::vector<Ogre::Real> weights(kernelRadius + 1u);

        const Ogre::Real fKernelRadius = kernelRadius;
        const Ogre::Real gaussianDeviation = fKernelRadius * gaussianDeviationFactor;

        // It's 2.0f if using the approximate filter (sampling between two pixels to
        // get the bilinear interpolated result and cut the number of samples in half)
        const Ogre::Real stepSize = 1.0f;

        // Calculate the weights
        Ogre::Real fWeightSum = 0;
        for (Ogre::uint32 i = 0; i < kernelRadius + 1u; ++i)
        {
            const Ogre::Real _X = i - fKernelRadius + (1.0f - 1.0f / stepSize);
            Ogre::Real fWeight = 1.0f / sqrt(2.0f * Ogre::Math::PI * gaussianDeviation * gaussianDeviation);
            fWeight *= exp(-(_X * _X) / (2.0f * gaussianDeviation * gaussianDeviation));

            fWeightSum += fWeight;
            weights[i] = fWeight;
        }

        fWeightSum = fWeightSum * 2.0f - weights[kernelRadius];

        // Normalize the weights
        for (Ogre::uint32 i = 0; i < kernelRadius + 1u; ++i)
        {
            weights[i] /= fWeightSum;
        }

        // Remove shader constants from previous calls (needed in case we've reduced the radius size)
        Ogre::ShaderParams::ParamVec::iterator itor = shaderParams.mParams.begin();
        Ogre::ShaderParams::ParamVec::iterator end = shaderParams.mParams.end();

        while (itor != end)
        {
            Ogre::String::size_type pos = itor->name.find("c_weights[");

            if (pos != Ogre::String::npos)
            {
                itor = shaderParams.mParams.erase(itor);
                end = shaderParams.mParams.end();
            }
            else
            {
                ++itor;
            }
        }

        const bool bIsMetal = job->getCreator()->getShaderProfile() == "metal";
        // Set the shader constants, 16 at a time (since that's the limit of what ManualParam can hold)
        char tmp[32];
        Ogre::LwString weightsString(Ogre::LwString::FromEmptyPointer(tmp, sizeof(tmp)));
        const Ogre::uint32 floatsPerParam = sizeof(Ogre::ShaderParams::ManualParam().dataBytes) / sizeof(float);
        for (Ogre::uint32 i = 0; i < kernelRadius + 1u; i += floatsPerParam)
        {
            weightsString.clear();
            if (bIsMetal)
            {
                weightsString.a("c_weights[", i, "]");
            }
            else
            {
                weightsString.a("c_weights[", (i >> 2u), "]");
            }

            Ogre::ShaderParams::Param p;
            p.isAutomatic = false;
            p.isDirty = true;
            p.name = weightsString.c_str();
            shaderParams.mParams.push_back(p);
            Ogre::ShaderParams::Param* param = &shaderParams.mParams.back();

            param->setManualValue(&weights[i], std::min<Ogre::uint32>(floatsPerParam, weights.size() - i));
        }

        shaderParams.setDirty();
    }

    int WorkspaceModule::retrievePreprocessorParameter(const Ogre::String& preprocessDefines, const Ogre::String& paramName)
    {
        size_t startPos = preprocessDefines.find(paramName + '=');
        if (startPos == Ogre::String::npos)
        {
            OGRE_EXCEPT(Ogre::Exception::ERR_INVALID_STATE, "Corrupted material? Expected: " + paramName + " but preprocessor defines are: " + preprocessDefines, "MiscUtils::retrievePreprocessorParameter");
        }

        startPos += paramName.size() + 1u;

        size_t endPos = preprocessDefines.find_first_of(";,", startPos);

        Ogre::String valuePart = preprocessDefines.substr(startPos, endPos - startPos);
        const int retVal = Ogre::StringConverter::parseInt(valuePart);
        return retVal;
    }

    void WorkspaceModule::setGaussianLogFilterParams(const Ogre::String& materialName, Ogre::uint8 kernelRadius, Ogre::Real gaussianDeviationFactor, Ogre::uint16 K)
    {
        assert(!(kernelRadius & 0x01) && "kernelRadius must be even!");

        Ogre::MaterialPtr material;
        Ogre::GpuProgram* psShader = 0;
        Ogre::GpuProgramParametersSharedPtr oldParams;
        Ogre::Pass* pass = 0;

        material = Ogre::MaterialManager::getSingleton().load(materialName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME).staticCast<Ogre::Material>();

        pass = material->getTechnique(0)->getPass(0);
        // Save old manual & auto params
        oldParams = pass->getFragmentProgramParameters();
        // Retrieve the HLSL/GLSL/Metal shader and rebuild it with new kernel radius
        psShader = pass->getFragmentProgram()->_getBindingDelegate();

        Ogre::String preprocessDefines = psShader->getParameter("preprocessor_defines");
        int oldNumWeights = retrievePreprocessorParameter(preprocessDefines, "NUM_WEIGHTS");
        int oldK = retrievePreprocessorParameter(preprocessDefines, "K");
        if (oldNumWeights != (kernelRadius + 1) || oldK != K)
        {
            int horizontalStep = retrievePreprocessorParameter(preprocessDefines, "HORIZONTAL_STEP");
            int verticalStep = retrievePreprocessorParameter(preprocessDefines, "VERTICAL_STEP");

            char tmp[64];
            Ogre::LwString preprocessString(Ogre::LwString::FromEmptyPointer(tmp, sizeof(tmp)));

            preprocessString.a("NUM_WEIGHTS=", kernelRadius + 1u);
            preprocessString.a(",K=", K);
            preprocessString.a(",HORIZONTAL_STEP=", horizontalStep);
            preprocessString.a(",VERTICAL_STEP=", verticalStep);

            psShader->setParameter("preprocessor_defines", preprocessString.c_str());
            pass->getFragmentProgram()->reload();
            // Restore manual & auto params to the newly compiled shader
            pass->getFragmentProgramParameters()->copyConstantsFrom(*oldParams);
        }

        std::vector<Ogre::Real> weights(kernelRadius + 1u);

        const Ogre::Real fKernelRadius = kernelRadius;
        const Ogre::Real gaussianDeviation = fKernelRadius * gaussianDeviationFactor;

        // It's 2.0f if using the approximate filter (sampling between two pixels to
        // get the bilinear interpolated result and cut the number of samples in half)
        const Ogre::Real stepSize = 1.0f;

        // Calculate the weights
        Ogre::Real fWeightSum = 0;
        for (Ogre::uint32 i = 0; i < kernelRadius + 1u; ++i)
        {
            const Ogre::Real _X = i - fKernelRadius + (1.0f - 1.0f / stepSize);
            float fWeight = 1.0f / sqrt(2.0f * Ogre::Math::PI * gaussianDeviation * gaussianDeviation);
            fWeight *= exp(-(_X * _X) / (2.0f * gaussianDeviation * gaussianDeviation));

            fWeightSum += fWeight;
            weights[i] = fWeight;
        }

        fWeightSum = fWeightSum * 2.0f - weights[kernelRadius];

        // Normalize the weights
        for (Ogre::uint32 i = 0; i < kernelRadius + 1u; ++i)
        {
            weights[i] /= fWeightSum;
        }

        Ogre::GpuProgramParametersSharedPtr psParams = pass->getFragmentProgramParameters();
        psParams->setNamedConstant("weights", &weights[0], kernelRadius + 1u, 1);
    }

    void WorkspaceModule::setPrimaryWorkspace(Ogre::SceneManager* sceneManager, Ogre::Camera* camera, WorkspaceBaseComponent* workspaceBaseComponent)
    {
        auto found = this->workspaceMap.find(camera);
        if (found != this->workspaceMap.cend())
        {
            // If there is no external workspace, create a dummy one
            if (nullptr == workspaceBaseComponent)
            {
                NOWA::GraphicsModule::RenderCommand renderCommand = [this, found, sceneManager, camera]()
                {
                    found->second.workspace = this->createDummyWorkspace(sceneManager, camera);
                    found->second.workspaceBaseComponent = nullptr;
                    // Its a dummy workspace
                    found->second.isDummy = true;
                };
                GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::setPrimaryWorkspace");
            }
            else
            {
                // If there is a dummy workspace, it must be first removed
                if (true == found->second.isDummy)
                {
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this, found]()
                    {
                        this->compositorManager->removeWorkspace(found->second.workspace);

                        found->second.workspace = nullptr;
                        if (nullptr != found->second.workspaceBaseComponent)
                        {
                            found->second.workspaceBaseComponent->setWorkspace(nullptr);
                        }
                    };
                    GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::setPrimaryWorkspace::RemoveDummyWorkspace");
                }

                found->second.workspaceBaseComponent = workspaceBaseComponent;
                found->second.workspace = workspaceBaseComponent->getWorkspace();
                // If its the main camera, or an active one, set as primary
                unsigned int countCameras = AppStateManager::getSingletonPtr()->getCameraManager()->getCountCameras();
                if (1 == countCameras && AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera() == camera)
                {
                    found->second.isPrimary = true;
                }
                else if (workspaceBaseComponent->getOwner()->getId() == GameObjectController::MAIN_CAMERA_ID)
                {
                    found->second.isPrimary = true;
                }

                // No dummy workspace
                found->second.isDummy = false;
            }
        }
        else
        {
            // If there is no external workspace, create a dummy one
            if (nullptr == workspaceBaseComponent)
            {
                NOWA::GraphicsModule::RenderCommand renderCommand = [this, sceneManager, camera]()
                {
                    WorkspaceData workspaceData;
                    workspaceData.workspace = this->createDummyWorkspace(sceneManager, camera);
                    workspaceData.isDummy = true;
                    this->workspaceMap.emplace(camera, workspaceData);
                };
                GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::setPrimaryWorkspace::CreateDummyWorkspace");
            }
            else
            {
                // Remove an existing current workspace before another one is added, because only one workspace can be running actively!
                //
                // ATTENTION: Workspaces which are involved in split screen MUST be skipped here. During split
                // screen each split camera owns its own workspace and all of them must run in parallel. Without
                // this check, the workspace of a split camera created earlier would be destroyed as soon as the
                // next split camera registers its own workspace, leaving its split screen texture black.
                //
                // Note: iterating with a NON const iterator here on purpose, because the dummy branch below
                // writes back into the entry. The previous version wrote into 'found', which is end() in this
                // branch (undefined behaviour).
                for (auto it = this->workspaceMap.begin(); it != this->workspaceMap.end(); ++it)
                {
                    if (nullptr != it->second.workspaceBaseComponent && true == it->second.workspaceBaseComponent->getInvolvedInSplitScreen())
                    {
                        continue;
                    }

                    if (false == it->second.isDummy)
                    {
                        it->second.workspaceBaseComponent->removeWorkspace();
                    }
                    else
                    {
                        NOWA::GraphicsModule::RenderCommand renderCommand = [this, it]()
                        {
                            if (nullptr != it->second.workspace)
                            {
                                this->compositorManager->removeWorkspace(it->second.workspace);
                            }
                            it->second.workspace = nullptr;
                            if (nullptr != it->second.workspaceBaseComponent)
                            {
                                it->second.workspaceBaseComponent->setWorkspace(nullptr);
                            }
                        };
                        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::setPrimaryWorkspace::RemoveWorkspace2");
                    }
                }

                WorkspaceData workspaceData;
                workspaceData.workspaceBaseComponent = workspaceBaseComponent;
                workspaceData.workspace = workspaceBaseComponent->getWorkspace();
                workspaceData.isDummy = false;
                // If its the main camera, or an active one, set as primary
                unsigned int countCameras = AppStateManager::getSingletonPtr()->getCameraManager()->getCountCameras();
                if (1 == countCameras && AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera() == camera)
                {
                    workspaceData.isPrimary = true;
                }
                else if (workspaceBaseComponent->getOwner()->getId() == GameObjectController::MAIN_CAMERA_ID)
                {
                    workspaceData.isPrimary = true;
                }

                this->workspaceMap.emplace(camera, workspaceData);
            }
        }
    }

    void WorkspaceModule::setPrimaryWorkspace2(Ogre::SceneManager* sceneManager, Ogre::Camera* camera, Ogre::CompositorWorkspace* workspace)
    {
        if (nullptr == workspace)
        {
            return;
        }

        auto found = this->workspaceMap.find(camera);
        if (found != this->workspaceMap.cend())
        {
            // If there is a dummy workspace, it must be first removed
            if (true == found->second.isDummy)
            {
                NOWA::GraphicsModule::RenderCommand renderCommand = [this, found]()
                {
                    this->compositorManager->removeWorkspace(found->second.workspace);
                    found->second.workspace = nullptr;
                    if (nullptr != found->second.workspaceBaseComponent)
                    {
                        found->second.workspaceBaseComponent->setWorkspace(nullptr);
                    }
                };
                GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::setPrimaryWorkspace2");
            }

            found->second.workspaceBaseComponent = nullptr;
            found->second.workspace = workspace;
            found->second.isDummy = true;
        }
        else
        {
            // Remove an existing current workspace before another one is added, because only one workspace can be running actively!
            //
            // ATTENTION: This function is called with the dummy camera of the final split screen combining
            // workspace, WHILE the split screen workspaces of all split cameras are already registered and
            // must keep running. So workspaces involved in split screen are skipped here, exactly like in
            // setPrimaryWorkspace. Without that check the final combine step would destroy the very split
            // screen workspaces whose textures it is about to combine.
            //
            // Note: the old version wrote into 'found' inside this branch, but 'found' is end() here
            // (undefined behaviour) - it now correctly writes into the iterated entry.
            for (auto it = this->workspaceMap.begin(); it != this->workspaceMap.end(); ++it)
            {
                if (nullptr != it->second.workspaceBaseComponent && true == it->second.workspaceBaseComponent->getInvolvedInSplitScreen())
                {
                    continue;
                }

                if (false == it->second.isDummy)
                {
                    it->second.workspaceBaseComponent->removeWorkspace();
                }
                else
                {
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this, it]()
                    {
                        if (nullptr != it->second.workspace)
                        {
                            this->compositorManager->removeWorkspace(it->second.workspace);
                        }
                        it->second.workspace = nullptr;
                        if (nullptr != it->second.workspaceBaseComponent)
                        {
                            it->second.workspaceBaseComponent->setWorkspace(nullptr);
                        }
                    };
                    GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::setPrimaryWorkspace2::removeWorkspace");
                }
            }

            WorkspaceData workspaceData;
            workspaceData.workspaceBaseComponent = nullptr;
            workspaceData.workspace = workspace;
            workspaceData.isDummy = true;

            this->workspaceMap.emplace(camera, workspaceData);
        }
    }

    void WorkspaceModule::addNthWorkspace(Ogre::SceneManager* sceneManager, Ogre::Camera* camera, WorkspaceBaseComponent* workspaceBaseComponent)
    {
        auto found = this->workspaceMap.find(camera);
        if (found != this->workspaceMap.cend())
        {
            // If there is no external workspace, create a dummy one
            if (nullptr == workspaceBaseComponent)
            {
                NOWA::GraphicsModule::RenderCommand renderCommand = [this, found, sceneManager, camera]()
                {
                    found->second.workspace = this->createDummyWorkspace(sceneManager, camera);
                    found->second.workspaceBaseComponent = nullptr;
                    // Its a dummy workspace
                    found->second.isDummy = true;
                };
                GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::createDummyWorkspace");
            }
            else
            {
                found->second.workspaceBaseComponent = workspaceBaseComponent;
                found->second.workspace = workspaceBaseComponent->getWorkspace();

                // No dummy workspace
                found->second.isDummy = false;
            }
        }
        else
        {
            // If there is no external workspace, create a dummy one
            if (nullptr == workspaceBaseComponent)
            {
                NOWA::GraphicsModule::RenderCommand renderCommand = [this, sceneManager, camera]()
                {
                    WorkspaceData workspaceData;
                    workspaceData.workspace = this->createDummyWorkspace(sceneManager, camera);
                    workspaceData.isDummy = true;

                    this->workspaceMap.emplace(camera, workspaceData);
                };
                GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::createDummyWorkspace2");
            }
            else
            {
                WorkspaceData workspaceData;
                workspaceData.workspaceBaseComponent = workspaceBaseComponent;
                workspaceData.workspace = workspaceBaseComponent->getWorkspace();
                workspaceData.isDummy = false;

                this->workspaceMap.emplace(camera, workspaceData);
            }
        }
    }

    Ogre::CompositorWorkspace* WorkspaceModule::getPrimaryWorkspace(Ogre::Camera* camera)
    {
        auto found = this->workspaceMap.find(camera);
        if (found != this->workspaceMap.cend())
        {
            if (true == found->second.isPrimary)
            {
                return found->second.workspace;
            }
        }
        return nullptr;
    }

    WorkspaceBaseComponent* WorkspaceModule::getPrimaryWorkspaceComponent(void)
    {
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        auto found = this->workspaceMap.find(camera);
        if (found != this->workspaceMap.cend())
        {
            if (true == found->second.isPrimary)
            {
                return found->second.workspaceBaseComponent;
            }
        }

        /*Ogre::String message = "[WorkspaceModule] Error: Could not get primary workspace component, because the camera: '"
            + camera->getName() + "' does not belong to the workspace map. Thus further rendering is not possible!\n"
            "Please make sure when calling 'setPrimaryWorkspace', that the correct camera is set!";
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, message);
        throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, message + "\n", "NOWA");*/
        return nullptr;
    }

    void WorkspaceModule::setAllWorkspacesEnabled(bool enabled)
    {
        std::vector<Ogre::CompositorWorkspace*> workspacesToSwitch;

        for (const auto& it : this->workspaceMap)
        {
            if (nullptr != it.second.workspace)
            {
                workspacesToSwitch.emplace_back(it.second.workspace);
            }
        }

        if (true == workspacesToSwitch.empty())
        {
            return;
        }

        // Attention: this switches EVERY workspace of this app state, which is exactly right for
        // a split screen scenario - all two to four cameras belong to the same state and must be
        // paused and resumed together.
        NOWA::GraphicsModule::RenderCommand renderCommand = [workspacesToSwitch, enabled]()
        {
            for (Ogre::CompositorWorkspace* workspace : workspacesToSwitch)
            {
                workspace->setEnabled(enabled);
            }
        };
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::setAllWorkspacesEnabled");
    }

    void WorkspaceModule::setCameraPrimaryWorkspaceActive(void)
    {
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        auto found = this->workspaceMap.find(camera);
        if (found != this->workspaceMap.cend())
        {
            if (true == found->second.isPrimary)
            {
                AppStateManager::getSingletonPtr()->getCameraManager()->addCamera(camera, true);
            }
            else
            {
                AppStateManager::getSingletonPtr()->getCameraManager()->addCamera(camera, false);
            }
        }
    }

    Ogre::CompositorWorkspace* WorkspaceModule::getWorkspace(Ogre::Camera* camera)
    {
        auto found = this->workspaceMap.find(camera);
        if (found != this->workspaceMap.cend())
        {
            return found->second.workspace;
        }
        return nullptr;
    }

    WorkspaceBaseComponent* WorkspaceModule::getWorkspaceComponent(void)
    {
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        auto found = this->workspaceMap.find(camera);
        if (found != this->workspaceMap.cend())
        {
            return found->second.workspaceBaseComponent;
        }

        /*Ogre::String message = "[WorkspaceModule] Error: Could not get primary workspace component, because the camera: '"
            + camera->getName() + "' does not belong to the workspace map. Thus further rendering is not possible!\n"
            "Please make sure when calling 'setPrimaryWorkspace', that the correct camera is set!";
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, message);
        throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, message + "\n", "NOWA");*/
        return nullptr;
    }

    CameraComponent* WorkspaceModule::getPrimaryCameraComponent(void) const
    {
        auto gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromComponent(CameraComponent::getStaticClassName());

        for (auto it = this->workspaceMap.cbegin(); it != this->workspaceMap.cend(); ++it)
        {
            // Main camera should be the first one
            for (size_t i = 0; i < gameObjects.size(); i++)
            {
                const auto gameObjectPtr = gameObjects[i];
                auto cameraCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponent<CameraComponent>());
                if (nullptr != cameraCompPtr)
                {
                    if (cameraCompPtr->getCamera() == it->first && true == it->second.isPrimary)
                    {
                        return cameraCompPtr.get();
                    }
                }
            }
        }
        return nullptr;
    }

    void WorkspaceModule::removeWorkspace(Ogre::SceneManager* sceneManager, Ogre::Camera* camera)
    {
        auto found = this->workspaceMap.find(camera);
        if (found != this->workspaceMap.cend())
        {
            // If there is a dummy workspace, it must be first removed.
            if (true == found->second.isDummy)
            {
                // cannot be used anymore, still necessary?
                // found->second.workspace->setListener(nullptr);
                // found->second.workspace->removeListener()

                // The camera still needs SOME workspace to render at all, so
                // re-create a dummy in its place, then we are done -- no erase.

                NOWA::GraphicsModule::RenderCommand renderCommand = [this, found, sceneManager, camera]()
                {
                    this->compositorManager->removeWorkspace(found->second.workspace);
                    found->second.workspace = nullptr;

                    found->second.workspace = this->createDummyWorkspace(sceneManager, camera);
                    found->second.workspaceBaseComponent = nullptr;
                    found->second.isDummy = true;
                };
                GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::removeAndRecreateDummyWorkspace");

                return;
            }

            // found->second was a REAL (non-dummy) workspace. createDummyWorkspace()
            // itself already tears down the current entry via its own internal loop
            // (it calls workspaceBaseComponent->removeWorkspace() on every non-dummy
            // entry it finds, including this one, before creating the new dummy) --
            // so we must NOT also explicitly remove it here, and we must NOT erase
            // the map entry afterward: createDummyWorkspace's result is the new,
            // legitimately-needed dummy workspace for this camera, not a throwaway.
            //
            // BUG FIXED: this previously called createDummyWorkspace() (correctly
            // replacing the entry's workspace pointer with a fresh dummy), but then
            // immediately erase()'d the very same map entry -- orphaning that fresh
            // dummy workspace with no reference anywhere and no corresponding
            // compositorManager->removeWorkspace() call ever issued for it. The
            // orphaned dummy (and its compositor nodes) stayed registered in
            // CompositorManager2 indefinitely, which is the most likely explanation
            // for stale/leftover compositor state degrading performance for
            // whatever workspace was created next on this camera.
            if (1u == this->workspaceMap.size())
            {
                NOWA::GraphicsModule::RenderCommand renderCommand = [this, found, sceneManager, camera]()
                {
                    found->second.workspace = this->createDummyWorkspace(sceneManager, camera);
                    found->second.workspaceBaseComponent = nullptr;
                    found->second.isDummy = true;
                };
                GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::removeWorkspace");

                // Entry now correctly holds the camera's replacement dummy workspace --
                // keep it. Do NOT erase.
                return;
            }

            // More than one camera/workspace entry exists and this one is real
            // (non-dummy): the caller's WorkspaceBaseComponent::onRemoveComponent
            // already calls this->removeWorkspace() itself (the component's own
            // teardown, which does the actual compositorManager->removeWorkspace +
            // node-definition cleanup) -- so by the time we get here in this
            // branch, the entry's workspace should already be torn down by that
            // call. Erasing the map entry here is correct ONLY in this branch,
            // since there is no replacement dummy to preserve a reference to.
            this->workspaceMap.erase(camera);
        }
    }

    void WorkspaceModule::removeCamera(Ogre::Camera* camera)
    {
        auto found = this->workspaceMap.find(camera);
        if (found != this->workspaceMap.cend())
        {
            // If its a dummy workspace delete the workspace here
            if (true == found->second.isDummy)
            {
                // cannot be used anymore, still necessary?
                // found->second.workspace->setListener(nullptr);
                // found->second.workspace->removeListener()
                if (nullptr != found->second.workspace)
                {
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this, found]()
                    {
                        this->compositorManager->removeWorkspace(found->second.workspace);
                        found->second.workspace = nullptr;
                    };
                    GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::createDummyWorkspace");
                }
            }

            this->workspaceMap.erase(camera);
        }
    }

    bool WorkspaceModule::hasAnyWorkspace(void) const
    {
        return !this->workspaceMap.empty();
    }

    bool WorkspaceModule::hasMoreThanOneWorkspace(void) const
    {
        return this->workspaceMap.size() > 1;
    }

    Ogre::uint8 WorkspaceModule::getCountCameras(void)
    {
        Ogre::uint8 count = 0;
        auto gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromComponent(CameraComponent::getStaticClassName());

        for (size_t i = 0; i < gameObjects.size(); i++)
        {
            const auto gameObjectPtr = gameObjects[i];
            auto cameraCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponent<CameraComponent>());
            if (nullptr != cameraCompPtr)
            {
                count++;
            }
        }
        return count;
    }

    void WorkspaceModule::setSplitScreenScenarioActive(bool splitScreenScenarioActive)
    {
        this->splitScreenScenarioActive = splitScreenScenarioActive;
    }

    bool WorkspaceModule::getSplitScreenScenarioActive(void) const
    {
        return this->splitScreenScenarioActive;
    }

    void WorkspaceModule::logAllCompositorNodeDefinitions(void)
    {
        Ogre::CompositorManager2::CompositorNodeDefMap nodeDefs = this->compositorManager->getNodeDefinitions();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DIAG-ENUM] ===== Enumerating " + Ogre::StringConverter::toString(static_cast<unsigned int>(nodeDefs.size())) + " registered compositor node definitions =====");

        auto it = nodeDefs.begin();
        auto end = nodeDefs.end();
        while (it != end)
        {
            Ogre::CompositorNodeDef* nodeDef = it->second;
            const Ogre::String& nodeName = nodeDef->getNameStr();

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DIAG-ENUM] Node '" + nodeName + "' numTargetPasses=" + Ogre::StringConverter::toString(static_cast<unsigned int>(nodeDef->getNumTargetPasses())));

            for (size_t i = 0u; i < nodeDef->getNumTargetPasses(); ++i)
            {
                Ogre::CompositorTargetDef* targetDef = nodeDef->getTargetPass(i);
                const auto& passes = targetDef->getCompositorPasses();

                for (size_t j = 0u; j < passes.size(); ++j)
                {
                    Ogre::CompositorPassDef* passDef = passes[j];
                    if (passDef->getType() == Ogre::PASS_SCENE)
                    {
                        Ogre::CompositorPassSceneDef* passScene = static_cast<Ogre::CompositorPassSceneDef*>(passDef);

                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                            "[DIAG-ENUM]   PASS_SCENE target=" + Ogre::StringConverter::toString(static_cast<unsigned int>(i)) + " pass=" + Ogre::StringConverter::toString(static_cast<unsigned int>(j)) + " profilingId=" + passScene->mProfilingId +
                                " firstRQ=" + Ogre::StringConverter::toString(static_cast<unsigned int>(passScene->mFirstRQ)) + " lastRQ=" + Ogre::StringConverter::toString(static_cast<unsigned int>(passScene->mLastRQ)) +
                                " cameraName=" + passScene->mCameraName.getFriendlyText() + " shadowNodeRecalc=" + Ogre::StringConverter::toString(static_cast<int>(passScene->mShadowNodeRecalculation)));
                    }
                    else
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DIAG-ENUM]   PassType=" + Ogre::StringConverter::toString(static_cast<int>(passDef->getType())) +
                                                                                                " target=" + Ogre::StringConverter::toString(static_cast<unsigned int>(i)) + " pass=" + Ogre::StringConverter::toString(static_cast<unsigned int>(j)) +
                                                                                                " profilingId=" + passDef->mProfilingId);
                    }
                }
            }

            ++it;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DIAG-ENUM] ===== End enumeration =====");
    }

    void WorkspaceModule::logLiveNodeGraph(Ogre::CompositorWorkspace* workspace, const Ogre::String& label)
    {
        if (nullptr == workspace)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DIAG-LIVEGRAPH] " + label + ": workspace is nullptr");
            return;
        }

        const Ogre::CompositorNodeVec& nodeSequence = workspace->getNodeSequence();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DIAG-LIVEGRAPH] " + label + ": live node count=" + Ogre::StringConverter::toString(static_cast<unsigned int>(nodeSequence.size())));

        for (size_t i = 0u; i < nodeSequence.size(); ++i)
        {
            Ogre::CompositorNode* node = nodeSequence[i];
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DIAG-LIVEGRAPH]   [" + Ogre::StringConverter::toString(static_cast<unsigned int>(i)) + "] node name='" + node->getName().getFriendlyText() + "'");
        }
    }

    Ogre::CompositorWorkspace* WorkspaceModule::createDummyWorkspace(Ogre::SceneManager* sceneManager, Ogre::Camera* camera)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WorkspaceModule] Creating dummy workspace");

        for (auto it = this->workspaceMap.begin(); it != this->workspaceMap.end(); ++it)
        {
            if (false == it->second.isDummy)
            {
                it->second.workspaceBaseComponent->removeWorkspace();
            }
            else
            {
                if (nullptr != it->second.workspace)
                {
                    this->compositorManager->removeWorkspace(it->second.workspace);
                    it->second.workspace = nullptr;
                }

                // it->second.workspaceBaseComponent->setWorkspace(nullptr);
            }
        }

        // Remove an existing current workspace before another one is added, because only one workspace can be running actively!
        /*if (nullptr != this->currentlyActiveWorkspace)
        {
            this->compositorManager->removeWorkspace(this->currentlyActiveWorkspace);
        }*/

        return this->compositorManager->addWorkspace(sceneManager, Core::getSingletonPtr()->getOgreRenderWindow()->getTexture(), camera, "NOWAPbsWorkspace", true);
    }

    void WorkspaceModule::updateAdaptiveQuality(Ogre::Real renderDt)
    {
        if (true == this->adaptiveLevels.empty())
        {
            return;
        }

        // Ignore frame time entirely during scene loading / transitions - these
        // are expected one-off costs (workspace rebuilds, resource loads, spawn
        // logic), not sustained rendering load. Feeding them into the EMA
        // corrupts the signal the controller is supposed to react to.
        GameProgressModule* gameProgressModule = AppStateManager::getSingletonPtr()->getActiveGameProgressModuleSafe();
        if (nullptr != gameProgressModule && true == gameProgressModule->bSceneLoading.load())
        {
            return;
        }

        const float frameMs = static_cast<float>(renderDt) * 1000.0f;
        if (frameMs <= 0.0f)
        {
            return;
        }

        this->adaptiveCooldownMs -= frameMs;

        // Attention: A single long frame (shader / PSO compile, a burst of closures, a delete) is a hitch, not load. It used to go into
        // the average (clamped to 5x target), and a few of them in a busy moment switched the quality down: the shadow far distance
        // jumped from 500 to 300 and back a few seconds later, which looked like flickering shadows. Such frames are ignored now.
        if (frameMs > this->adaptiveTargetMs * 3.0f)
        {
            return;
        }

        // Time based average (about one second), so it reacts the same at 60 and at 144 Hz. The old fixed alpha of 0.05 per frame
        // was only about 0.14 seconds at 144 Hz.
        constexpr float averageTimeMs = 1000.0f;
        const float alpha = std::min(1.0f, frameMs / averageTimeMs);
        this->adaptiveAvgFrameTimeMs = (this->adaptiveAvgFrameTimeMs <= 0.0f) ? frameMs : (this->adaptiveAvgFrameTimeMs * (1.0f - alpha) + frameMs * alpha);

        const float downThreshold = this->adaptiveTargetMs * 1.15f;
        const float upThreshold = this->adaptiveTargetMs * 0.85f;

        if (this->adaptiveAvgFrameTimeMs > downThreshold)
        {
            this->adaptiveOverloadMs += frameMs;
            this->adaptiveHeadroomMs = 0.0f;
        }
        else if (this->adaptiveAvgFrameTimeMs < upThreshold)
        {
            this->adaptiveHeadroomMs += frameMs;
            this->adaptiveOverloadMs = 0.0f;
        }
        else
        {
            this->adaptiveOverloadMs = 0.0f;
            this->adaptiveHeadroomMs = 0.0f;
        }

        if (this->adaptiveCooldownMs > 0.0f)
        {
            return;
        }

        // Only sustained load lowers the quality (3 seconds without a break), and only clearly sustained headroom raises it again
        // (8 seconds), so it does not switch back and forth around a threshold.
        constexpr float sustainedOverloadMs = 3000.0f;
        constexpr float sustainedHeadroomMs = 8000.0f;

        if (this->adaptiveOverloadMs >= sustainedOverloadMs && this->adaptiveCurrentLevel < static_cast<int>(this->adaptiveLevels.size()) - 1)
        {
            ++this->adaptiveCurrentLevel; // bad frame time -> LOWER the quality (index up)
            this->adaptiveCooldownMs = 5000.0f;
            this->adaptiveOverloadMs = 0.0f;
            this->applyAdaptiveQualityLevel(this->adaptiveCurrentLevel);
        }
        else if (this->adaptiveHeadroomMs >= sustainedHeadroomMs && this->adaptiveCurrentLevel > 0)
        {
            --this->adaptiveCurrentLevel; // good frame time -> RAISE the quality (index down)
            this->adaptiveCooldownMs = 10000.0f;
            this->adaptiveHeadroomMs = 0.0f;
            this->applyAdaptiveQualityLevel(this->adaptiveCurrentLevel);
        }
    }

    void WorkspaceModule::applyAdaptiveQualityLevel(int idx)
    {
        const AdaptiveQualityLevel lvl = this->adaptiveLevels[idx];

        // Called on the render thread (updateAdaptiveQuality) and on the logic thread (configureAdaptiveQuality).
        // enqueueAndWait runs inline on the render thread.
        NOWA::GraphicsModule::RenderCommand shadowCommand = [this, lvl]()
        {
            auto workspaceComponent = this->getWorkspaceComponent();
            if (nullptr != workspaceComponent)
            {
                workspaceComponent->getOwner()->getSceneManager()->setShadowFarDistance(lvl.shadowFarDistance);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(shadowCommand), "WorkspaceModule::applyAdaptiveQualityLevel shadow");

        // Attention: The game objects belong to the logic thread. They used to be iterated here on the render thread while the logic
        // thread created and deleted game objects (e.g. a killed enemy) - a data race on the map. Now on the logic thread, and the
        // distances of all movable objects go to the render thread in ONE command instead of one enqueueAndWait per game object.
        NOWA::AppStateManager::LogicCommand logicCommand = [lvl]()
        {
            struct MovableDistance
            {
                Ogre::MovableObject* movableObject;
                Ogre::Real renderDistance;
                Ogre::Real shadowDistance;
            };
            std::vector<MovableDistance> movableDistances;

            auto gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();
            for (auto it = gameObjects->begin(); it != gameObjects->end(); ++it)
            {
                GameObject* gameObject = it->second.get();
                if (nullptr == gameObject)
                {
                    continue;
                }

                // Foliage volumes: scale their internal culling distance
                auto foliageComponent = NOWA::makeStrongPtr(gameObject->getComponent<ProceduralFoliageVolumeComponentBase>());
                if (nullptr != foliageComponent)
                {
                    foliageComponent->setDistanceMultiplier(lvl.foliageDistanceMultiplier);
                }

                // Per-object render/shadow distance - only objects that opted into a finite distance (0 == "always render"),
                // scaled relative to the object's own baseline.
                Ogre::MovableObject* movableObject = gameObject->getMovableObject();
                if (nullptr == movableObject)
                {
                    continue;
                }

                const unsigned int baseRenderDistance = gameObject->getRenderDistance();
                const unsigned int baseShadowDistance = gameObject->getShadowRenderingDistance();
                if (0u == baseRenderDistance && 0u == baseShadowDistance)
                {
                    continue;
                }

                MovableDistance movableDistance;
                movableDistance.movableObject = movableObject;
                movableDistance.renderDistance = (0u != baseRenderDistance) ? static_cast<Ogre::Real>(static_cast<unsigned int>(baseRenderDistance * lvl.foliageDistanceMultiplier)) : -1.0f;
                movableDistance.shadowDistance = (0u != baseShadowDistance) ? static_cast<Ogre::Real>(static_cast<unsigned int>(baseShadowDistance * lvl.foliageDistanceMultiplier)) : -1.0f;
                movableDistances.emplace_back(movableDistance);
            }

            if (true == movableDistances.empty())
            {
                return;
            }

            // Waits, so no movable object can be destroyed by the logic thread in between.
            NOWA::GraphicsModule::RenderCommand renderCommand = [&movableDistances]()
            {
                for (const MovableDistance& movableDistance : movableDistances)
                {
                    if (movableDistance.renderDistance > 0.0f)
                    {
                        movableDistance.movableObject->setRenderingDistance(movableDistance.renderDistance);
                    }
                    if (movableDistance.shadowDistance > 0.0f)
                    {
                        movableDistance.movableObject->setShadowRenderingDistance(movableDistance.shadowDistance);
                    }
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "WorkspaceModule::applyAdaptiveQualityLevel distances");
        };
        AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
            "[WorkspaceModule] AdaptiveQuality switched to level " + Ogre::StringConverter::toString(idx) + " (avgFrameTimeMs=" + Ogre::StringConverter::toString(this->adaptiveAvgFrameTimeMs) + ")");
    }

    void WorkspaceModule::configureAdaptiveQuality(std::vector<AdaptiveQualityLevel> levels, float targetFrameTimeMs)
    {
        if (true == levels.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceModule] configureAdaptiveQuality called with an empty levels list - adaptive quality will remain disabled.");
            return;
        }

        if (targetFrameTimeMs <= 0.0f)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[WorkspaceModule] configureAdaptiveQuality called with invalid targetFrameTimeMs=" + Ogre::StringConverter::toString(targetFrameTimeMs) + ", clamping to 16.6ms (60fps).");
            targetFrameTimeMs = 16.6f;
        }

        this->adaptiveLevels = std::move(levels);
        this->adaptiveTargetMs = targetFrameTimeMs;

        // Reset controller state so a re-configure (e.g. player changes target
        // fps in settings) starts clean rather than carrying over a stale
        // cooldown/average from the previous configuration.
        this->adaptiveCurrentLevel = 0;
        this->adaptiveAvgFrameTimeMs = 0.0f;
        this->adaptiveCooldownMs = 0.0f;
        this->adaptiveOverloadMs = 0.0f;
        this->adaptiveHeadroomMs = 0.0f;

        // Apply level 0 immediately so state (shadow distance, foliage multiplier)
        // is consistent with the new table right away, rather than waiting for
        // the next frame-time evaluation to happen to trigger a change.
        this->applyAdaptiveQualityLevel(this->adaptiveCurrentLevel);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
            "[WorkspaceModule] AdaptiveQuality configured with " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->adaptiveLevels.size())) + " levels, targetFrameTimeMs=" + Ogre::StringConverter::toString(this->adaptiveTargetMs));
    }

} // namespace end