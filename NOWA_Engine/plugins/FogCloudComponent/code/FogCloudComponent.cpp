#include "NOWAPrecompiled.h"
#include "FogCloudComponent.h"
#include "RenderQueueEnums.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "camera/CameraManager.h"
#include "main/AppStateManager.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

#include "OgreHlmsUnlit.h"
#include "OgreHlmsUnlitDatablock.h"
#include "OgreTextureFilters.h"
#include "OgreTextureGpuManager.h"

#include "OgreAbiUtils.h"

#include <random>

namespace
{
    // Used when the 'Texture' is not found (ParticleFX2 media)
    const Ogre::String FALLBACK_PUFF_TEXTURE = "smoke.png";
    // The candidate list (bodies of the categories with a PhysicsActiveComponent) is refreshed this often, so spawned bodies are found too
    const Ogre::Real CANDIDATE_REFRESH_TIME = 0.5f;
    // How strongly a body pushes the puffs away from it (m/s^2 at the body, times 'Stir Strength')
    const Ogre::Real STIR_PUSH = 8.0f;
    // How much of the velocity of a body drags the puffs along (times 'Stir Strength')
    const Ogre::Real STIR_DRAG = 1.5f;
    // Body velocities above this are ignored (teleports, respawns)
    const Ogre::Real STIR_MAX_BODY_SPEED = 12.0f;
    // A stirred puff is pulled back to its place with this spring and calms down with this damping
    const Ogre::Real STIR_SPRING = 1.2f;
    const Ogre::Real STIR_DAMPING = 1.6f;
    // A puff is never pushed further away than this from its place
    const Ogre::Real STIR_MAX_DISPLACEMENT = 4.0f;
    // How much the size and the opacity of a puff pulse while breathing
    const Ogre::Real BREATH_SIZE = 0.12f;
    const Ogre::Real BREATH_ALPHA = 0.15f;
    // Puffs below this opacity are not drawn (degenerate quad, keeps the vertex count constant)
    const Ogre::Real MIN_VISIBLE_ALPHA = 0.002f;
    // Wind below this (m/s) on an axis does not move the puffs on that axis, they are then clamped into the box instead of wrapped
    const Ogre::Real MIN_WIND = 0.0001f;

    Ogre::Real smoothStep(Ogre::Real value)
    {
        const Ogre::Real t = Ogre::Math::Clamp(value, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    Ogre::Real wrapValue(Ogre::Real value, Ogre::Real size)
    {
        if (size <= 0.0f)
        {
            return 0.0f;
        }
        return value - std::floor(value / size) * size;
    }
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    FogCloudComponent::FogCloudComponent() :
        GameObjectComponent(),
        name("FogCloudComponent"),
        builtPuffCount(0),
        areaCenter(Ogre::Vector3::ZERO),
        windOffset(Ogre::Vector3::ZERO),
        totalTime(0.0f),
        densityFadeTarget(0.0f),
        densityFadeSpeed(0.0f),
        candidateRefreshTimer(0.0f),
        categoryId(0),
        fogNode(nullptr),
        manualObject(nullptr),
        manualObjectBegun(false),
        activated(new Variant(FogCloudComponent::AttrActivated(), true, this->attributes)),
        areaSize(new Variant(FogCloudComponent::AttrAreaSize(), Ogre::Vector3(30.0f, 15.0f, 5.0f), this->attributes)),
        puffCount(new Variant(FogCloudComponent::AttrPuffCount(), 150, this->attributes)),
        puffSizeMin(new Variant(FogCloudComponent::AttrPuffSizeMin(), 2.5f, this->attributes)),
        puffSizeMax(new Variant(FogCloudComponent::AttrPuffSizeMax(), 5.0f, this->attributes)),
        fogColor(new Variant(FogCloudComponent::AttrFogColor(), Ogre::Vector3(1.0f, 1.0f, 1.0f), this->attributes)),
        density(new Variant(FogCloudComponent::AttrDensity(), 0.3f, this->attributes)),
        shading(new Variant(FogCloudComponent::AttrShading(), 0.35f, this->attributes)),
        heightFade(new Variant(FogCloudComponent::AttrHeightFade(), 0.3f, this->attributes)),
        edgeFade(new Variant(FogCloudComponent::AttrEdgeFade(), 2.0f, this->attributes)),
        nearFadeDistance(new Variant(FogCloudComponent::AttrNearFadeDistance(), 3.0f, this->attributes)),
        windVelocity(new Variant(FogCloudComponent::AttrWindVelocity(), Ogre::Vector3(0.3f, 0.0f, 0.0f), this->attributes)),
        turbulence(new Variant(FogCloudComponent::AttrTurbulence(), 0.5f, this->attributes)),
        breathSpeed(new Variant(FogCloudComponent::AttrBreathSpeed(), 0.4f, this->attributes)),
        rotationSpeed(new Variant(FogCloudComponent::AttrRotationSpeed(), 0.08f, this->attributes)),
        categories(new Variant(FogCloudComponent::AttrCategories(), Ogre::String("Player"), this->attributes)),
        stirStrength(new Variant(FogCloudComponent::AttrStirStrength(), 1.0f, this->attributes)),
        stirRadius(new Variant(FogCloudComponent::AttrStirRadius(), 1.5f, this->attributes)),
        seed(new Variant(FogCloudComponent::AttrSeed(), 1, this->attributes)),
        textureName(new Variant(FogCloudComponent::AttrTexture(), Ogre::String("FogCloudPuff.png"), this->attributes))
    {
        this->activated->setDescription("Activates the fog. It is only simulated and visible while the simulation runs.");

        this->areaSize->setDescription("Size of the fog box in meters, centred on the position of this game object. For a 2.5D level: Z from behind the play plane up to just behind "
                                       "the front faces of the blocks, then puffs reaching into a block are hidden exactly along its outline.");

        this->puffCount->setDescription("Number of fog puffs in the box. More = thicker and more even fog, but more overdraw. Changing it rebuilds the fog.");
        this->puffCount->setConstraints(1.0f, static_cast<Ogre::Real>(MAX_PUFFS));

        this->puffSizeMin->setDescription("Smallest diameter of a puff in meters.");
        this->puffSizeMin->setConstraints(0.1f, 50.0f);

        this->puffSizeMax->setDescription("Biggest diameter of a puff in meters.");
        this->puffSizeMax->setConstraints(0.1f, 50.0f);

        this->fogColor->setDescription("Colour of the fog (HDR). In HDR scenes with a bright sun the values must be far above 1 (e.g. 8 - 15), else the fog looks dark grey.");

        this->density->setDescription("Opacity of a single puff (0 - 1). Overlapping puffs make the fog thicker.");
        this->density->setConstraints(0.0f, 1.0f);

        this->shading->setDescription("How much darker the lower part of each puff is (0 = flat, 1 = black at the bottom). Makes the puffs look round and lit from above.");
        this->shading->setConstraints(0.0f, 1.0f);

        this->heightFade->setDescription("How much thinner the fog gets towards the top of the box (0 = same everywhere, 1 = invisible at the top). Fog lies on the ground.");
        this->heightFade->setConstraints(0.0f, 1.0f);

        this->edgeFade->setDescription("Puffs fade out within this distance (meters) of the borders of the box, on the axes with wind, so wrapping around is never visible.");
        this->edgeFade->setConstraints(0.0f, 50.0f);

        this->nearFadeDistance->setDescription("Puffs fade out when they come closer to the camera than this (meters, measured from the edge of the puff).");
        this->nearFadeDistance->setConstraints(0.0f, 100.0f);

        this->windVelocity->setDescription("Drift of the whole fog in m/s. The puffs wrap around inside the box on every axis with wind.");

        this->turbulence->setDescription("How far (meters) every puff slowly wobbles around its place.");
        this->turbulence->setConstraints(0.0f, 10.0f);

        this->breathSpeed->setDescription("Speed of the breathing of the puffs (size and opacity pulse a little). 0 = no breathing.");
        this->breathSpeed->setConstraints(0.0f, 10.0f);

        this->rotationSpeed->setDescription("Maximum turning speed of a puff in radians per second. Every puff turns with its own speed and direction.");
        this->rotationSpeed->setConstraints(0.0f, 5.0f);

        this->categories->setDescription("Game objects of these categories with a PhysicsActiveComponent stir the fog when they walk through it.");

        this->stirStrength->setDescription("How strongly bodies push the puffs away and drag them along. 0 = the fog ignores bodies.");
        this->stirStrength->setConstraints(0.0f, 10.0f);

        this->stirRadius->setDescription("Radius (meters) around a body in which puffs are stirred.");
        this->stirRadius->setConstraints(0.0f, 20.0f);

        this->seed->setDescription("Seed of the random puff distribution. Changing it rebuilds the fog.");

        this->textureName->setDescription("Texture of a puff: white with a soft alpha. Changing it rebuilds the fog.");
    }

    FogCloudComponent::~FogCloudComponent(void)
    {
    }

    void FogCloudComponent::initialise()
    {
    }

    const Ogre::String& FogCloudComponent::getName() const
    {
        return this->name;
    }

    void FogCloudComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<FogCloudComponent>(FogCloudComponent::getStaticClassId(), FogCloudComponent::getStaticClassName());
    }

    void FogCloudComponent::shutdown()
    {
        // Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
    }

    void FogCloudComponent::uninstall()
    {
        // Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
    }

    void FogCloudComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool FogCloudComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrAreaSize())
        {
            this->areaSize->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrPuffCount())
        {
            this->puffCount->setValue(Ogre::Math::Clamp(XMLConverter::getAttribInt(propertyElement, "data", 150), 1, static_cast<int>(MAX_PUFFS)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrPuffSizeMin())
        {
            this->puffSizeMin->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 2.5f), 0.1f, 50.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrPuffSizeMax())
        {
            this->puffSizeMax->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 5.0f), 0.1f, 50.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrFogColor())
        {
            this->fogColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrDensity())
        {
            this->density->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.3f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrShading())
        {
            this->shading->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.35f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrHeightFade())
        {
            this->heightFade->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.3f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrEdgeFade())
        {
            this->edgeFade->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 2.0f), 0.0f, 50.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrNearFadeDistance())
        {
            this->nearFadeDistance->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 3.0f), 0.0f, 100.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrWindVelocity())
        {
            this->windVelocity->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrTurbulence())
        {
            this->turbulence->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.5f), 0.0f, 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrBreathSpeed())
        {
            this->breathSpeed->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.4f), 0.0f, 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrRotationSpeed())
        {
            this->rotationSpeed->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.08f), 0.0f, 5.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrCategories())
        {
            this->categories->setValue(XMLConverter::getAttrib(propertyElement, "data", "Player"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrStirStrength())
        {
            this->stirStrength->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.0f), 0.0f, 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrStirRadius())
        {
            this->stirRadius->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.5f), 0.0f, 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrSeed())
        {
            this->seed->setValue(XMLConverter::getAttribInt(propertyElement, "data", 1));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == FogCloudComponent::AttrTexture())
        {
            this->textureName->setValue(XMLConverter::getAttrib(propertyElement, "data", "FogCloudPuff.png"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr FogCloudComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        FogCloudComponentPtr clonedCompPtr(boost::make_shared<FogCloudComponent>());

        // Plain value copies without side effects - the fog itself is created on connect()
        clonedCompPtr->activated->setValue(this->activated->getBool());
        clonedCompPtr->areaSize->setValue(this->areaSize->getVector3());
        clonedCompPtr->puffCount->setValue(this->puffCount->getInt());
        clonedCompPtr->puffSizeMin->setValue(this->puffSizeMin->getReal());
        clonedCompPtr->puffSizeMax->setValue(this->puffSizeMax->getReal());
        clonedCompPtr->fogColor->setValue(this->fogColor->getVector3());
        clonedCompPtr->density->setValue(this->density->getReal());
        clonedCompPtr->shading->setValue(this->shading->getReal());
        clonedCompPtr->heightFade->setValue(this->heightFade->getReal());
        clonedCompPtr->edgeFade->setValue(this->edgeFade->getReal());
        clonedCompPtr->nearFadeDistance->setValue(this->nearFadeDistance->getReal());
        clonedCompPtr->windVelocity->setValue(this->windVelocity->getVector3());
        clonedCompPtr->turbulence->setValue(this->turbulence->getReal());
        clonedCompPtr->breathSpeed->setValue(this->breathSpeed->getReal());
        clonedCompPtr->rotationSpeed->setValue(this->rotationSpeed->getReal());
        clonedCompPtr->categories->setValue(this->categories->getString());
        clonedCompPtr->stirStrength->setValue(this->stirStrength->getReal());
        clonedCompPtr->stirRadius->setValue(this->stirRadius->getReal());
        clonedCompPtr->seed->setValue(this->seed->getInt());
        clonedCompPtr->textureName->setValue(this->textureName->getString());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool FogCloudComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[FogCloudComponent] Init component for game object: " + this->gameObjectPtr->getName());

        return true;
    }

    bool FogCloudComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->categoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->categories->getString());

        if (true == this->activated->getBool())
        {
            this->createFog();
        }

        return true;
    }

    bool FogCloudComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->destroyFog();

        return true;
    }

    bool FogCloudComponent::onCloned(void)
    {
        return true;
    }

    void FogCloudComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->destroyFog();
    }

    Ogre::String FogCloudComponent::getUpdateClosureId(void) const
    {
        return this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
    }

    // ------------------------------------------------------------------------
    // Creation
    // ------------------------------------------------------------------------

    void FogCloudComponent::seedPuffs(void)
    {
        const int count = Ogre::Math::Clamp(this->puffCount->getInt(), 1, static_cast<int>(MAX_PUFFS));

        std::mt19937 generator(static_cast<unsigned int>(this->seed->getInt()));
        std::uniform_real_distribution<Ogre::Real> unit(0.0f, 1.0f);

        this->puffs.clear();
        this->puffs.resize(static_cast<size_t>(count));

        for (auto& puff : this->puffs)
        {
            puff.home = Ogre::Vector3(unit(generator), unit(generator), unit(generator));
            puff.displacement = Ogre::Vector3::ZERO;
            puff.velocity = Ogre::Vector3::ZERO;
            // More small puffs than big ones: fine detail plus a few big, calm shapes
            const Ogre::Real sizeRandom = unit(generator);
            puff.sizeFactor = sizeRandom * sizeRandom;
            puff.phase = unit(generator) * Ogre::Math::TWO_PI;
            puff.alpha = 0.6f + 0.4f * unit(generator);
            puff.shade = 0.85f + 0.15f * unit(generator);
            puff.rotation = unit(generator) * Ogre::Math::TWO_PI;
            puff.rotationFactor = unit(generator) * 2.0f - 1.0f;
        }

        this->windOffset = Ogre::Vector3::ZERO;
        this->totalTime = 0.0f;
        this->densityFadeSpeed = 0.0f;
        this->candidateIds.clear();
        this->candidateRefreshTimer = 0.0f;
    }

    void FogCloudComponent::createFog(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        this->destroyFog();

        this->seedPuffs();
        this->builtPuffCount = this->puffs.size();
        this->areaCenter = this->gameObjectPtr->getPosition();

        const Ogre::String puffTextureName = this->textureName->getString();

        GraphicsModule::getInstance()->enqueueAndWait(
            [this, puffTextureName]()
            {
                Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

                Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();
                Ogre::HlmsUnlit* hlmsUnlit = static_cast<Ogre::HlmsUnlit*>(hlmsManager->getHlms(Ogre::HLMS_UNLIT));

                this->datablockName = "FogCloud_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(this->index);

                if (nullptr == hlmsUnlit->getDatablock(this->datablockName))
                {
                    // Soft fog: alpha blending, depth check on (hidden behind the scene geometry, also exactly along the outline of a block),
                    // no depth write (the puffs are painted over each other, sorted from back to front), no culling
                    Ogre::HlmsMacroblock macroblock;
                    macroblock.mDepthCheck = true;
                    macroblock.mDepthWrite = false;
                    macroblock.mCullMode = Ogre::CULL_NONE;

                    Ogre::HlmsBlendblock blendblock;
                    blendblock.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);

                    Ogre::HlmsUnlitDatablock* datablock = static_cast<Ogre::HlmsUnlitDatablock*>(hlmsUnlit->createDatablock(this->datablockName, this->datablockName, macroblock, blendblock, Ogre::HlmsParamVec()));

                    Ogre::String usedTextureName = puffTextureName;
                    if (false == Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(usedTextureName))
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[FogCloudComponent] Texture '" + usedTextureName + "' not found, using '" + FALLBACK_PUFF_TEXTURE + "' for: " + this->gameObjectPtr->getName());
                        usedTextureName = FALLBACK_PUFF_TEXTURE;
                    }

                    if (true == Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(usedTextureName))
                    {
                        try
                        {
                            Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
                            // With mipmaps: far away puffs are small on the screen and would flicker without them
                            Ogre::TextureGpu* texture = textureManager->createOrRetrieveTexture(usedTextureName, Ogre::GpuPageOutStrategy::Discard, Ogre::TextureFlags::AutomaticBatching, Ogre::TextureTypes::Type2D,
                                Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, static_cast<Ogre::uint32>(Ogre::TextureFilter::FilterTypes::TypeGenerateDefaultMipmaps));

                            // Clamp: the soft border of the puff must not bleed over to the other side
                            Ogre::HlmsSamplerblock samplerblock;
                            samplerblock.mU = Ogre::TAM_CLAMP;
                            samplerblock.mV = Ogre::TAM_CLAMP;
                            samplerblock.mW = Ogre::TAM_CLAMP;
                            samplerblock.mMinFilter = Ogre::FO_LINEAR;
                            samplerblock.mMagFilter = Ogre::FO_LINEAR;
                            samplerblock.mMipFilter = Ogre::FO_LINEAR;
                            datablock->setTexture(0, texture, &samplerblock);
                        }
                        catch (const Ogre::Exception& exception)
                        {
                            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[FogCloudComponent] Could not load '" + usedTextureName + "': " + exception.getDescription());
                        }
                    }
                    else
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[FogCloudComponent] No puff texture found, the puffs are plain quads for: " + this->gameObjectPtr->getName());
                    }
                }

                // World space geometry: an own node under the root, so a scaled or turned game object does not distort it
                this->fogNode = sceneManager->getRootSceneNode()->createChildSceneNode();
                this->fogNode->setName("FogCloudNodeOf: " + this->gameObjectPtr->getName());

                this->manualObject = sceneManager->createManualObject();
                this->manualObject->setName("FogCloud_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(this->index));
                this->manualObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MANUAL);
                this->manualObject->setQueryFlags(0 << 0);
                this->manualObject->setCastShadows(false);
                this->fogNode->attachObject(this->manualObject);

                this->manualObjectBegun = false;
            },
            "FogCloudComponent::createFog");

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[FogCloudComponent] Created " + Ogre::StringConverter::toString(this->builtPuffCount) + " fog puffs in a box of " +
                                                                            Ogre::StringConverter::toString(this->areaSize->getVector3()) + " at " + Ogre::StringConverter::toString(this->areaCenter) +
                                                                            " for: " + this->gameObjectPtr->getName());
    }

    void FogCloudComponent::destroyFog(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->getUpdateClosureId());

        this->candidateIds.clear();

        if (nullptr == this->manualObject && nullptr == this->fogNode && true == this->datablockName.empty())
        {
            return;
        }

        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

                if (nullptr != this->manualObject)
                {
                    if (nullptr != this->fogNode)
                    {
                        this->fogNode->detachAllObjects();
                    }
                    sceneManager->destroyManualObject(this->manualObject);
                    this->manualObject = nullptr;
                    this->manualObjectBegun = false;
                }
                if (nullptr != this->fogNode)
                {
                    this->fogNode->getParentSceneNode()->removeAndDestroyChild(this->fogNode);
                    this->fogNode = nullptr;
                }
                if (false == this->datablockName.empty())
                {
                    Ogre::HlmsDatablock* datablock = Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(this->datablockName);
                    // The ManualObject is destroyed above, so nothing is linked anymore
                    if (nullptr != datablock && true == datablock->getLinkedRenderables().empty())
                    {
                        datablock->getCreator()->destroyDatablock(this->datablockName);
                    }
                    this->datablockName.clear();
                }
                this->sortOrder.clear();
            },
            "FogCloudComponent::destroyFog");
    }

    // ------------------------------------------------------------------------
    // Simulation (logic thread)
    // ------------------------------------------------------------------------

    void FogCloudComponent::getPuffWorld(const Puff& puff, Ogre::Vector3& outPosition, Ogre::Real& outFade) const
    {
        const Ogre::Vector3 area = this->areaSize->getVector3();
        const Ogre::Vector3 wind = this->windVelocity->getVector3();
        const Ogre::Real wobble = this->turbulence->getReal();
        const Ogre::Real fadeDistance = this->edgeFade->getReal();

        // Slow wobble around the place, every axis with its own speed, every puff with its own phase
        const Ogre::Vector3 wobbleOffset(std::sin(this->totalTime * 0.31f + puff.phase) * wobble, std::sin(this->totalTime * 0.23f + puff.phase * 1.7f) * wobble * 0.6f,
            std::sin(this->totalTime * 0.17f + puff.phase * 2.3f) * wobble * 0.4f);

        Ogre::Vector3 local = puff.home * area + this->windOffset + wobbleOffset;

        outFade = 1.0f;
        for (int axis = 0; axis < 3; ++axis)
        {
            if (area[axis] <= 0.0f)
            {
                local[axis] = 0.0f;
                continue;
            }

            if (std::abs(wind[axis]) > MIN_WIND)
            {
                // Wind on this axis: wrap around and fade out at the borders, so the jump to the other side is invisible
                local[axis] = wrapValue(local[axis], area[axis]);
                // A thin box (e.g. a slab in Z) would be faded everywhere, so the fade distance is at most a quarter of it
                const Ogre::Real axisFade = std::min(fadeDistance, area[axis] * 0.25f);
                if (axisFade > 0.0f)
                {
                    const Ogre::Real borderDistance = std::min(local[axis], area[axis] - local[axis]);
                    outFade *= smoothStep(borderDistance / axisFade);
                }
            }
            else
            {
                // No wind: the puff stays in the box
                local[axis] = Ogre::Math::Clamp(local[axis], 0.0f, area[axis]);
            }
        }

        // Fog lies on the ground: thinner towards the top of the box
        if (area.y > 0.0f)
        {
            outFade *= 1.0f - this->heightFade->getReal() * Ogre::Math::Clamp(local.y / area.y, 0.0f, 1.0f);
        }

        outPosition = this->areaCenter - area * 0.5f + local + puff.displacement;
    }

    void FogCloudComponent::refreshCandidates(void)
    {
        this->candidateIds.clear();

        auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();
        const auto gameObjects = gameObjectController->getGameObjectsFromCategoryId(this->categoryId);

        for (const auto& bodyGameObjectPtr : gameObjects)
        {
            if (nullptr == bodyGameObjectPtr || bodyGameObjectPtr.get() == this->gameObjectPtr.get())
            {
                continue;
            }

            auto physicsActiveCompPtr = NOWA::makeStrongPtr(bodyGameObjectPtr->getComponent<PhysicsActiveComponent>());
            if (nullptr != physicsActiveCompPtr)
            {
                // Only ids are kept, never the shared pointers, so the life cycle of the game objects is not extended
                this->candidateIds.emplace_back(bodyGameObjectPtr->getId());
            }
        }
    }

    void FogCloudComponent::stirByBodies(Ogre::Real dt)
    {
        const Ogre::Real strength = this->stirStrength->getReal();
        const Ogre::Real radius = this->stirRadius->getReal();
        if (strength <= 0.0f || radius <= 0.0f || true == this->candidateIds.empty())
        {
            return;
        }

        const Ogre::Vector3 area = this->areaSize->getVector3();
        const Ogre::Real maxHalfSize = std::max(this->puffSizeMin->getReal(), this->puffSizeMax->getReal()) * 0.5f;
        const Ogre::Real minPuffSize = std::min(this->puffSizeMin->getReal(), this->puffSizeMax->getReal());
        const Ogre::Real maxPuffSize = std::max(this->puffSizeMin->getReal(), this->puffSizeMax->getReal());
        const Ogre::Vector3 boxMin = this->areaCenter - area * 0.5f - Ogre::Vector3(radius + maxHalfSize + STIR_MAX_DISPLACEMENT);
        const Ogre::Vector3 boxMax = this->areaCenter + area * 0.5f + Ogre::Vector3(radius + maxHalfSize + STIR_MAX_DISPLACEMENT);

        auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();

        for (const unsigned long id : this->candidateIds)
        {
            GameObjectPtr bodyGameObjectPtr = gameObjectController->getGameObjectFromId(id);
            if (nullptr == bodyGameObjectPtr)
            {
                continue;
            }

            auto physicsActiveCompPtr = NOWA::makeStrongPtr(bodyGameObjectPtr->getComponent<PhysicsActiveComponent>());
            if (nullptr == physicsActiveCompPtr)
            {
                continue;
            }

            // The middle of the body, the position is usually at its feet
            const Ogre::Vector3 bodyPosition = bodyGameObjectPtr->getPosition() + Ogre::Vector3(0.0f, bodyGameObjectPtr->getSize().y * 0.5f, 0.0f);
            if (bodyPosition.x < boxMin.x || bodyPosition.y < boxMin.y || bodyPosition.z < boxMin.z || bodyPosition.x > boxMax.x || bodyPosition.y > boxMax.y || bodyPosition.z > boxMax.z)
            {
                continue;
            }

            Ogre::Vector3 bodyVelocity = physicsActiveCompPtr->getVelocity();
            if (bodyVelocity.squaredLength() > STIR_MAX_BODY_SPEED * STIR_MAX_BODY_SPEED)
            {
                bodyVelocity = Ogre::Vector3::ZERO;
            }

            for (auto& puff : this->puffs)
            {
                Ogre::Vector3 puffPosition;
                Ogre::Real fade = 1.0f;
                this->getPuffWorld(puff, puffPosition, fade);

                const Ogre::Real halfSize = Ogre::Math::lerp(minPuffSize, maxPuffSize, puff.sizeFactor) * 0.5f;
                const Ogre::Real reach = radius + halfSize * 0.5f;

                Ogre::Vector3 difference = puffPosition - bodyPosition;
                // 2.5D: mainly push sideways and up/down, so the fog parts in front of the camera
                difference.z *= 0.5f;
                const Ogre::Real distanceSquared = difference.squaredLength();
                if (distanceSquared >= reach * reach)
                {
                    continue;
                }

                const Ogre::Real distance = std::sqrt(distanceSquared);
                const Ogre::Vector3 direction = distance > 0.01f ? difference / distance : Ogre::Vector3::UNIT_Y;
                const Ogre::Real falloff = 1.0f - distance / reach;

                puff.velocity += (direction * STIR_PUSH + bodyVelocity * STIR_DRAG) * (strength * falloff * dt);
            }
        }
    }

    void FogCloudComponent::simulate(Ogre::Real dt)
    {
        this->totalTime += dt;

        // Wind: one offset for all puffs, kept inside the box (precision)
        const Ogre::Vector3 area = this->areaSize->getVector3();
        this->windOffset += this->windVelocity->getVector3() * dt;
        for (int axis = 0; axis < 3; ++axis)
        {
            this->windOffset[axis] = wrapValue(this->windOffset[axis], area[axis]);
        }

        // Lua fadeDensity
        if (this->densityFadeSpeed > 0.0f)
        {
            const Ogre::Real current = this->density->getReal();
            const Ogre::Real step = this->densityFadeSpeed * dt;
            if (std::abs(this->densityFadeTarget - current) <= step)
            {
                this->density->setValue(this->densityFadeTarget);
                this->densityFadeSpeed = 0.0f;
            }
            else
            {
                this->density->setValue(current + (this->densityFadeTarget > current ? step : -step));
            }
        }

        // Stirred puffs float back to their place
        const Ogre::Real damping = std::exp(-STIR_DAMPING * dt);
        for (auto& puff : this->puffs)
        {
            if (puff.velocity == Ogre::Vector3::ZERO && puff.displacement == Ogre::Vector3::ZERO)
            {
                continue;
            }

            puff.velocity -= puff.displacement * (STIR_SPRING * dt);
            puff.velocity *= damping;
            puff.displacement += puff.velocity * dt;

            const Ogre::Real displacementLength = puff.displacement.length();
            if (displacementLength > STIR_MAX_DISPLACEMENT)
            {
                puff.displacement *= STIR_MAX_DISPLACEMENT / displacementLength;
            }

            // At rest: exactly zero, so the puff is skipped next time
            if (puff.velocity.squaredLength() < 0.000001f && puff.displacement.squaredLength() < 0.000001f)
            {
                puff.velocity = Ogre::Vector3::ZERO;
                puff.displacement = Ogre::Vector3::ZERO;
            }
        }
    }

    void FogCloudComponent::buildDraws(std::vector<PuffDraw>& draws) const
    {
        const Ogre::Real minPuffSize = std::min(this->puffSizeMin->getReal(), this->puffSizeMax->getReal());
        const Ogre::Real maxPuffSize = std::max(this->puffSizeMin->getReal(), this->puffSizeMax->getReal());
        const Ogre::Real baseDensity = this->density->getReal();
        const Ogre::Real breath = this->breathSpeed->getReal();
        const Ogre::Real turnSpeed = this->rotationSpeed->getReal();

        draws.resize(this->puffs.size());

        for (size_t i = 0; i < this->puffs.size(); ++i)
        {
            const Puff& puff = this->puffs[i];
            PuffDraw& draw = draws[i];

            Ogre::Real fade = 1.0f;
            this->getPuffWorld(puff, draw.position, fade);

            const Ogre::Real breathing = breath > 0.0f ? std::sin(this->totalTime * breath + puff.phase) : 0.0f;

            draw.halfSize = Ogre::Math::lerp(minPuffSize, maxPuffSize, puff.sizeFactor) * 0.5f * (1.0f + BREATH_SIZE * breathing);
            draw.rotation = std::fmod(puff.rotation + this->totalTime * turnSpeed * puff.rotationFactor, Ogre::Math::TWO_PI);
            draw.alpha = Ogre::Math::Clamp(baseDensity * puff.alpha * fade * (1.0f + BREATH_ALPHA * breathing), 0.0f, 1.0f);
            draw.shade = puff.shade;
        }
    }

    // ------------------------------------------------------------------------
    // Rendering (render thread)
    // ------------------------------------------------------------------------

    void FogCloudComponent::uploadInternal(const std::vector<PuffDraw>& draws, const RenderLook& look, Ogre::Camera* camera)
    {
        // RUNS ON RENDER THREAD (tracked closure from update())
        if (nullptr == this->manualObject || nullptr == camera || true == draws.empty() || true == this->datablockName.empty() || draws.size() != this->builtPuffCount)
        {
            return;
        }

        // The camera is read here and not on the logic thread: the quads face the camera of exactly this frame, no lag while it moves
        const Ogre::Vector3 cameraPosition = camera->getDerivedPosition();
        const Ogre::Quaternion cameraOrientation = camera->getDerivedOrientation();
        const Ogre::Vector3 right = cameraOrientation * Ogre::Vector3::UNIT_X;
        const Ogre::Vector3 up = cameraOrientation * Ogre::Vector3::UNIT_Y;
        const Ogre::Vector3 forward = cameraOrientation * Ogre::Vector3::NEGATIVE_UNIT_Z;

        // Back to front, so the puffs blend correctly over each other
        this->sortOrder.resize(draws.size());
        for (size_t i = 0; i < draws.size(); ++i)
        {
            this->sortOrder[i].first = (draws[i].position - cameraPosition).dotProduct(forward);
            this->sortOrder[i].second = static_cast<unsigned int>(i);
        }
        std::sort(this->sortOrder.begin(), this->sortOrder.end(),
            [](const std::pair<Ogre::Real, unsigned int>& a, const std::pair<Ogre::Real, unsigned int>& b)
            {
                return a.first > b.first;
            });

        // begin() exactly once, then beginUpdate(0) with the SAME vertex count every frame: ManualObject::position() does no bounds check on the
        // beginUpdate() path. The count only changes with 'Puff Count', which rebuilds the whole fog.
        if (false == this->manualObjectBegun)
        {
            this->manualObject->begin(this->datablockName, Ogre::OT_TRIANGLE_LIST);
        }
        else
        {
            this->manualObject->beginUpdate(0);
        }

        static const Ogre::Vector2 corners[4] = {Ogre::Vector2(-1.0f, -1.0f), Ogre::Vector2(1.0f, -1.0f), Ogre::Vector2(1.0f, 1.0f), Ogre::Vector2(-1.0f, 1.0f)};
        static const Ogre::Vector2 uvs[4] = {Ogre::Vector2(0.0f, 1.0f), Ogre::Vector2(1.0f, 1.0f), Ogre::Vector2(1.0f, 0.0f), Ogre::Vector2(0.0f, 0.0f)};
        static const int quadOrder[6] = {0, 1, 2, 0, 2, 3};

        const Ogre::Real nearFade = look.nearFadeDistance;
        const Ogre::ColourValue invisible(0.0f, 0.0f, 0.0f, 0.0f);

        Ogre::uint32 index = 0;
        for (const auto& sortEntry : this->sortOrder)
        {
            const PuffDraw& draw = draws[sortEntry.second];

            Ogre::Real alpha = draw.alpha;
            // Behind the camera or touching it: invisible
            if (sortEntry.first <= 0.0f)
            {
                alpha = 0.0f;
            }
            else if (nearFade > 0.0f)
            {
                const Ogre::Real edgeDistance = (draw.position - cameraPosition).length() - draw.halfSize;
                alpha *= smoothStep(edgeDistance / nearFade);
            }

            if (alpha < MIN_VISIBLE_ALPHA)
            {
                // Degenerate quad, keeps the vertex count constant
                for (int i = 0; i < 6; ++i)
                {
                    this->manualObject->position(draw.position);
                    this->manualObject->colour(invisible);
                    this->manualObject->textureCoord(0.0f, 0.0f);
                    this->manualObject->index(index++);
                }
                continue;
            }

            const Ogre::Real cosRotation = std::cos(draw.rotation);
            const Ogre::Real sinRotation = std::sin(draw.rotation);

            Ogre::Vector3 positions[4];
            Ogre::ColourValue colours[4];
            for (int c = 0; c < 4; ++c)
            {
                const Ogre::Real x = corners[c].x * cosRotation - corners[c].y * sinRotation;
                const Ogre::Real y = corners[c].x * sinRotation + corners[c].y * cosRotation;
                positions[c] = draw.position + right * (x * draw.halfSize) + up * (y * draw.halfSize);

                // Lit from above: the lower part of the puff is darker. The corners of a turned quad reach up to sqrt(2).
                const Ogre::Real height = Ogre::Math::Clamp(0.5f + y * 0.3536f, 0.0f, 1.0f);
                const Ogre::Real brightness = draw.shade * (1.0f - look.shading * (1.0f - height));
                colours[c] = Ogre::ColourValue(look.colour.x * brightness, look.colour.y * brightness, look.colour.z * brightness, alpha);
            }

            for (int i = 0; i < 6; ++i)
            {
                const int c = quadOrder[i];
                this->manualObject->position(positions[c]);
                this->manualObject->colour(colours[c]);
                this->manualObject->textureCoord(uvs[c].x, uvs[c].y);
                this->manualObject->index(index++);
            }
        }

        // Same as in the other NOWA ManualObject users (e.g. SpeechBubbleComponent): one extra index, else the geometry is a mess
        this->manualObject->index(0);

        this->manualObject->end();

        this->manualObjectBegun = true;
    }

    void FogCloudComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || false == this->activated->getBool() || nullptr == this->manualObject || true == this->puffs.empty())
        {
            return;
        }

        // The box follows its game object (e.g. moved by Lua)
        this->areaCenter = this->gameObjectPtr->getPosition();

        this->candidateRefreshTimer -= dt;
        if (this->candidateRefreshTimer <= 0.0f)
        {
            this->refreshCandidates();
            this->candidateRefreshTimer = CANDIDATE_REFRESH_TIME;
        }

        this->stirByBodies(dt);
        this->simulate(dt);

        auto draws = std::make_shared<std::vector<PuffDraw>>();
        this->buildDraws(*draws);

        RenderLook look;
        look.colour = this->fogColor->getVector3();
        look.shading = this->shading->getReal();
        look.nearFadeDistance = this->nearFadeDistance->getReal();

        // Only the pointer is fetched here, the camera is read on the render thread
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();

        auto closureFunction = [this, draws, look, camera](Ogre::Real renderDt)
        {
            this->uploadInternal(*draws, look, camera);
        };
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(this->getUpdateClosureId(), closureFunction, false);
    }

    void FogCloudComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (FogCloudComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (FogCloudComponent::AttrAreaSize() == attribute->getName())
        {
            this->setAreaSize(attribute->getVector3());
        }
        else if (FogCloudComponent::AttrPuffCount() == attribute->getName())
        {
            this->setPuffCount(attribute->getInt());
        }
        else if (FogCloudComponent::AttrPuffSizeMin() == attribute->getName())
        {
            this->setPuffSizeMin(attribute->getReal());
        }
        else if (FogCloudComponent::AttrPuffSizeMax() == attribute->getName())
        {
            this->setPuffSizeMax(attribute->getReal());
        }
        else if (FogCloudComponent::AttrFogColor() == attribute->getName())
        {
            this->setFogColor(attribute->getVector3());
        }
        else if (FogCloudComponent::AttrDensity() == attribute->getName())
        {
            this->setDensity(attribute->getReal());
        }
        else if (FogCloudComponent::AttrShading() == attribute->getName())
        {
            this->setShading(attribute->getReal());
        }
        else if (FogCloudComponent::AttrHeightFade() == attribute->getName())
        {
            this->setHeightFade(attribute->getReal());
        }
        else if (FogCloudComponent::AttrEdgeFade() == attribute->getName())
        {
            this->setEdgeFade(attribute->getReal());
        }
        else if (FogCloudComponent::AttrNearFadeDistance() == attribute->getName())
        {
            this->setNearFadeDistance(attribute->getReal());
        }
        else if (FogCloudComponent::AttrWindVelocity() == attribute->getName())
        {
            this->setWindVelocity(attribute->getVector3());
        }
        else if (FogCloudComponent::AttrTurbulence() == attribute->getName())
        {
            this->setTurbulence(attribute->getReal());
        }
        else if (FogCloudComponent::AttrBreathSpeed() == attribute->getName())
        {
            this->setBreathSpeed(attribute->getReal());
        }
        else if (FogCloudComponent::AttrRotationSpeed() == attribute->getName())
        {
            this->setRotationSpeed(attribute->getReal());
        }
        else if (FogCloudComponent::AttrCategories() == attribute->getName())
        {
            this->setCategories(attribute->getString());
        }
        else if (FogCloudComponent::AttrStirStrength() == attribute->getName())
        {
            this->setStirStrength(attribute->getReal());
        }
        else if (FogCloudComponent::AttrStirRadius() == attribute->getName())
        {
            this->setStirRadius(attribute->getReal());
        }
        else if (FogCloudComponent::AttrSeed() == attribute->getName())
        {
            this->setSeed(attribute->getInt());
        }
        else if (FogCloudComponent::AttrTexture() == attribute->getName())
        {
            this->setTextureName(attribute->getString());
        }
    }

    void FogCloudComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrActivated().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrAreaSize().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->areaSize->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrPuffCount().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->puffCount->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrPuffSizeMin().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->puffSizeMin->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrPuffSizeMax().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->puffSizeMax->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrFogColor().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fogColor->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrDensity().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->density->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrShading().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shading->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrHeightFade().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->heightFade->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrEdgeFade().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->edgeFade->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrNearFadeDistance().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->nearFadeDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrWindVelocity().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->windVelocity->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrTurbulence().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->turbulence->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrBreathSpeed().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->breathSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrRotationSpeed().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->rotationSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrCategories().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->categories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrStirStrength().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->stirStrength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrStirRadius().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->stirRadius->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrSeed().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->seed->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(FogCloudComponent::AttrTexture().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textureName->getString())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String FogCloudComponent::getClassName(void) const
    {
        return "FogCloudComponent";
    }

    Ogre::String FogCloudComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    // ------------------------------------------------------------------------
    // Setters / getters
    // ------------------------------------------------------------------------

    void FogCloudComponent::setActivated(bool activated)
    {
        const bool wasActivated = this->activated->getBool();
        this->activated->setValue(activated);

        // Only while connected (simulation running). Before, connect() creates the fog.
        if (false == this->bConnected)
        {
            return;
        }

        if (true == activated && (false == wasActivated || nullptr == this->manualObject))
        {
            this->createFog();
        }
        else if (false == activated)
        {
            this->destroyFog();
        }
    }

    bool FogCloudComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void FogCloudComponent::setAreaSize(const Ogre::Vector3& areaSize)
    {
        // The puffs are placed in 0 .. 1 of the box, so a new size just scales the cloud
        this->areaSize->setValue(Ogre::Vector3(std::max(areaSize.x, 0.0f), std::max(areaSize.y, 0.0f), std::max(areaSize.z, 0.0f)));
    }

    Ogre::Vector3 FogCloudComponent::getAreaSize(void) const
    {
        return this->areaSize->getVector3();
    }

    void FogCloudComponent::setPuffCount(int puffCount)
    {
        const int oldPuffCount = this->puffCount->getInt();
        this->puffCount->setValue(Ogre::Math::Clamp(puffCount, 1, static_cast<int>(MAX_PUFFS)));

        // The vertex count changes: rebuild
        if (true == this->bConnected && true == this->activated->getBool() && oldPuffCount != this->puffCount->getInt())
        {
            this->createFog();
        }
    }

    int FogCloudComponent::getPuffCount(void) const
    {
        return this->puffCount->getInt();
    }

    void FogCloudComponent::setPuffSizeMin(Ogre::Real puffSizeMin)
    {
        this->puffSizeMin->setValue(Ogre::Math::Clamp(puffSizeMin, 0.1f, 50.0f));
    }

    Ogre::Real FogCloudComponent::getPuffSizeMin(void) const
    {
        return this->puffSizeMin->getReal();
    }

    void FogCloudComponent::setPuffSizeMax(Ogre::Real puffSizeMax)
    {
        this->puffSizeMax->setValue(Ogre::Math::Clamp(puffSizeMax, 0.1f, 50.0f));
    }

    Ogre::Real FogCloudComponent::getPuffSizeMax(void) const
    {
        return this->puffSizeMax->getReal();
    }

    void FogCloudComponent::setFogColor(const Ogre::Vector3& fogColor)
    {
        this->fogColor->setValue(Ogre::Vector3(std::max(fogColor.x, 0.0f), std::max(fogColor.y, 0.0f), std::max(fogColor.z, 0.0f)));
    }

    Ogre::Vector3 FogCloudComponent::getFogColor(void) const
    {
        return this->fogColor->getVector3();
    }

    void FogCloudComponent::setDensity(Ogre::Real density)
    {
        this->density->setValue(Ogre::Math::Clamp(density, 0.0f, 1.0f));
        // A set value stops a running fade
        this->densityFadeSpeed = 0.0f;
    }

    Ogre::Real FogCloudComponent::getDensity(void) const
    {
        return this->density->getReal();
    }

    void FogCloudComponent::fadeDensity(Ogre::Real targetDensity, Ogre::Real seconds)
    {
        const Ogre::Real target = Ogre::Math::Clamp(targetDensity, 0.0f, 1.0f);
        if (seconds <= 0.0f)
        {
            this->setDensity(target);
            return;
        }

        this->densityFadeTarget = target;
        this->densityFadeSpeed = std::max(std::abs(target - this->density->getReal()) / seconds, 0.0001f);
    }

    void FogCloudComponent::setShading(Ogre::Real shading)
    {
        this->shading->setValue(Ogre::Math::Clamp(shading, 0.0f, 1.0f));
    }

    Ogre::Real FogCloudComponent::getShading(void) const
    {
        return this->shading->getReal();
    }

    void FogCloudComponent::setHeightFade(Ogre::Real heightFade)
    {
        this->heightFade->setValue(Ogre::Math::Clamp(heightFade, 0.0f, 1.0f));
    }

    Ogre::Real FogCloudComponent::getHeightFade(void) const
    {
        return this->heightFade->getReal();
    }

    void FogCloudComponent::setEdgeFade(Ogre::Real edgeFade)
    {
        this->edgeFade->setValue(Ogre::Math::Clamp(edgeFade, 0.0f, 50.0f));
    }

    Ogre::Real FogCloudComponent::getEdgeFade(void) const
    {
        return this->edgeFade->getReal();
    }

    void FogCloudComponent::setNearFadeDistance(Ogre::Real nearFadeDistance)
    {
        this->nearFadeDistance->setValue(Ogre::Math::Clamp(nearFadeDistance, 0.0f, 100.0f));
    }

    Ogre::Real FogCloudComponent::getNearFadeDistance(void) const
    {
        return this->nearFadeDistance->getReal();
    }

    void FogCloudComponent::setWindVelocity(const Ogre::Vector3& windVelocity)
    {
        this->windVelocity->setValue(windVelocity);
    }

    Ogre::Vector3 FogCloudComponent::getWindVelocity(void) const
    {
        return this->windVelocity->getVector3();
    }

    void FogCloudComponent::setTurbulence(Ogre::Real turbulence)
    {
        this->turbulence->setValue(Ogre::Math::Clamp(turbulence, 0.0f, 10.0f));
    }

    Ogre::Real FogCloudComponent::getTurbulence(void) const
    {
        return this->turbulence->getReal();
    }

    void FogCloudComponent::setBreathSpeed(Ogre::Real breathSpeed)
    {
        this->breathSpeed->setValue(Ogre::Math::Clamp(breathSpeed, 0.0f, 10.0f));
    }

    Ogre::Real FogCloudComponent::getBreathSpeed(void) const
    {
        return this->breathSpeed->getReal();
    }

    void FogCloudComponent::setRotationSpeed(Ogre::Real rotationSpeed)
    {
        this->rotationSpeed->setValue(Ogre::Math::Clamp(rotationSpeed, 0.0f, 5.0f));
    }

    Ogre::Real FogCloudComponent::getRotationSpeed(void) const
    {
        return this->rotationSpeed->getReal();
    }

    void FogCloudComponent::setCategories(const Ogre::String& categories)
    {
        this->categories->setValue(categories);

        if (true == this->bConnected)
        {
            this->categoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(categories);
            this->candidateRefreshTimer = 0.0f;
        }
    }

    Ogre::String FogCloudComponent::getCategories(void) const
    {
        return this->categories->getString();
    }

    void FogCloudComponent::setStirStrength(Ogre::Real stirStrength)
    {
        this->stirStrength->setValue(Ogre::Math::Clamp(stirStrength, 0.0f, 10.0f));
    }

    Ogre::Real FogCloudComponent::getStirStrength(void) const
    {
        return this->stirStrength->getReal();
    }

    void FogCloudComponent::setStirRadius(Ogre::Real stirRadius)
    {
        this->stirRadius->setValue(Ogre::Math::Clamp(stirRadius, 0.0f, 20.0f));
    }

    Ogre::Real FogCloudComponent::getStirRadius(void) const
    {
        return this->stirRadius->getReal();
    }

    void FogCloudComponent::setSeed(int seed)
    {
        const int oldSeed = this->seed->getInt();
        this->seed->setValue(seed);

        if (true == this->bConnected && true == this->activated->getBool() && oldSeed != seed)
        {
            this->createFog();
        }
    }

    int FogCloudComponent::getSeed(void) const
    {
        return this->seed->getInt();
    }

    void FogCloudComponent::setTextureName(const Ogre::String& textureName)
    {
        const Ogre::String oldTextureName = this->textureName->getString();
        this->textureName->setValue(textureName);

        if (true == this->bConnected && true == this->activated->getBool() && oldTextureName != textureName)
        {
            this->createFog();
        }
    }

    Ogre::String FogCloudComponent::getTextureName(void) const
    {
        return this->textureName->getString();
    }

    void FogCloudComponent::stir(const Ogre::Vector3& position, Ogre::Real radius, Ogre::Real strength)
    {
        if (radius <= 0.0f || true == this->puffs.empty())
        {
            return;
        }

        for (auto& puff : this->puffs)
        {
            Ogre::Vector3 puffPosition;
            Ogre::Real fade = 1.0f;
            this->getPuffWorld(puff, puffPosition, fade);

            const Ogre::Vector3 difference = puffPosition - position;
            const Ogre::Real distance = difference.length();
            if (distance >= radius)
            {
                continue;
            }

            const Ogre::Vector3 direction = distance > 0.01f ? difference / distance : Ogre::Vector3::UNIT_Y;
            puff.velocity += direction * (strength * (1.0f - distance / radius));
        }
    }

    // Lua registration part

    FogCloudComponent* getFogCloudComponent(GameObject* gameObject)
    {
        return makeStrongPtr<FogCloudComponent>(gameObject->getComponent<FogCloudComponent>()).get();
    }

    FogCloudComponent* getFogCloudComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<FogCloudComponent>(gameObject->getComponentFromName<FogCloudComponent>(name)).get();
    }

    void FogCloudComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<FogCloudComponent, GameObjectComponent>("FogCloudComponent")
                .def("setActivated", &FogCloudComponent::setActivated)
                .def("isActivated", &FogCloudComponent::isActivated)
                .def("setDensity", &FogCloudComponent::setDensity)
                .def("getDensity", &FogCloudComponent::getDensity)
                .def("fadeDensity", &FogCloudComponent::fadeDensity)
                .def("setFogColor", &FogCloudComponent::setFogColor)
                .def("getFogColor", &FogCloudComponent::getFogColor)
                .def("setAreaSize", &FogCloudComponent::setAreaSize)
                .def("getAreaSize", &FogCloudComponent::getAreaSize)
                .def("setWindVelocity", &FogCloudComponent::setWindVelocity)
                .def("getWindVelocity", &FogCloudComponent::getWindVelocity)
                .def("setStirStrength", &FogCloudComponent::setStirStrength)
                .def("getStirStrength", &FogCloudComponent::getStirStrength)
                .def("stir", &FogCloudComponent::stir)];

        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "class inherits GameObjectComponent", FogCloudComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "void setActivated(bool activated)", "Sets whether the fog is active.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "bool isActivated()", "Gets whether the fog is active.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "void setDensity(float density)", "Sets the opacity of a single puff (0 - 1). Stops a running fade.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "float getDensity()", "Gets the opacity of a single puff.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "void fadeDensity(float targetDensity, float seconds)", "Fades the density to the target within the given seconds, e.g. fadeDensity(0, 5) lets the fog lift.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "void setFogColor(Vector3 color)", "Sets the HDR colour of the fog.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "Vector3 getFogColor()", "Gets the HDR colour of the fog.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "void setAreaSize(Vector3 size)", "Sets the size of the fog box in meters (centred on the game object). The cloud is scaled with it.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "Vector3 getAreaSize()", "Gets the size of the fog box.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "void setWindVelocity(Vector3 velocity)", "Sets the drift of the fog in m/s.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "Vector3 getWindVelocity()", "Gets the drift of the fog.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "void setStirStrength(float strength)", "Sets how strongly bodies stir the fog. 0 = off.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "float getStirStrength()", "Gets how strongly bodies stir the fog.");
        LuaScriptApi::getInstance()->addClassToCollection("FogCloudComponent", "void stir(Vector3 position, float radius, float strength)",
            "Pushes the puffs within the radius around the world position away (strength in m/s at the centre), e.g. for an explosion, a stomp or a gust.");

        gameObjectClass.def("getFogCloudComponentFromName", &getFogCloudComponentFromName);
        gameObjectClass.def("getFogCloudComponent", (FogCloudComponent * (*)(GameObject*)) & getFogCloudComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "FogCloudComponent getFogCloudComponent()", "Gets the component. This can be used if the game object has this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "FogCloudComponent getFogCloudComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castFogCloudComponent", &GameObjectController::cast<FogCloudComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "FogCloudComponent castFogCloudComponent(FogCloudComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool FogCloudComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Several fog layers on one game object are allowed (e.g. thin wide mist plus a thick ground layer)
        return true;
    }

}; // namespace end
