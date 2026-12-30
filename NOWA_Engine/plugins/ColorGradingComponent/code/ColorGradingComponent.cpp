#include "NOWAPrecompiled.h"
#include "ColorGradingComponent.h"
#include "gameobject/CameraComponent.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/WorkspaceComponents.h"
#include "main/AppStateManager.h"
#include "main/EventManager.h"
#include "main/Events.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"
#include "OgreMaterialManager.h"
#include "OgrePass.h"
#include "OgreTechnique.h"
#include "OgreTextureGpuManager.h"
#include "OgreTextureUnitState.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    namespace
    {
        const Ogre::String MATERIAL_NAME = "Postprocess/ColorGrading";
        const Ogre::String LUT_TEXTURE_UNIT = "LutTex";
    }

    ColorGradingComponent::ColorGradingComponent() :
        CompositorEffectBaseComponent(),
        name("ColorGradingComponent"),
        pass(nullptr),
        lutValid(false),
        lutSize(32.0f),
        simulating(false),
        lutTexture(new Variant(ColorGradingComponent::AttrLutTexture(), Ogre::String("ColorGradingLut_Neutral.png"), this->attributes)),
        lutStrength(new Variant(ColorGradingComponent::AttrLutStrength(), 1.0f, this->attributes)),
        exposure(new Variant(ColorGradingComponent::AttrExposure(), 0.0f, this->attributes)),
        temperature(new Variant(ColorGradingComponent::AttrTemperature(), 0.0f, this->attributes)),
        tint(new Variant(ColorGradingComponent::AttrTint(), 0.0f, this->attributes)),
        contrast(new Variant(ColorGradingComponent::AttrContrast(), 1.0f, this->attributes)),
        saturation(new Variant(ColorGradingComponent::AttrSaturation(), 1.0f, this->attributes)),
        shadowTint(new Variant(ColorGradingComponent::AttrShadowTint(), Ogre::Vector3::UNIT_SCALE, this->attributes)),
        highlightTint(new Variant(ColorGradingComponent::AttrHighlightTint(), Ogre::Vector3::UNIT_SCALE, this->attributes)),
        vignette(new Variant(ColorGradingComponent::AttrVignette(), 0.25f, this->attributes)),
        vignetteSoftness(new Variant(ColorGradingComponent::AttrVignetteSoftness(), 0.6f, this->attributes))
    {
        this->effectName = "ColorGrading";

        this->lutTexture->addUserData(GameObject::AttrActionFileOpenDialog(), "General");
        this->lutTexture->setDescription("Look up table strip (size * size x size pixels, e.g. 1024 x 32), e.g. ColorGradingLut_Desert.png in media/NOWA/Scripts/Postprocessing. "
                                         "Empty = no LUT. All scenes of an area should use the same LUT.");

        this->lutStrength->setConstraints(0.0f, 1.0f);
        this->lutStrength->setDescription("How strong the LUT is applied: 0 = not at all, 1 = fully.");

        this->exposure->setConstraints(-4.0f, 4.0f);
        this->exposure->setDescription("Exposure in stops (EV): +1 doubles the brightness, -1 halves it.");

        this->temperature->setConstraints(-1.0f, 1.0f);
        this->temperature->setDescription("White balance: -1 = cold blue, 0 = neutral, 1 = warm orange.");

        this->tint->setConstraints(-1.0f, 1.0f);
        this->tint->setDescription("White balance: -1 = green, 0 = neutral, 1 = magenta.");

        this->contrast->setConstraints(0.0f, 3.0f);
        this->contrast->setDescription("Contrast around mid grey: 1 = unchanged, higher = harder, lower = flatter.");

        this->saturation->setConstraints(0.0f, 3.0f);
        this->saturation->setDescription("Saturation: 0 = black and white, 1 = unchanged, higher = more colourful.");

        this->shadowTint->addUserData(GameObject::AttrActionColorDialog());
        this->shadowTint->setDescription("Colour the dark parts are multiplied with (split toning), 1 1 1 = unchanged. E.g. 0.95 1 1.08 for blue-green shadows.");

        this->highlightTint->addUserData(GameObject::AttrActionColorDialog());
        this->highlightTint->setDescription("Colour the bright parts are multiplied with (split toning), 1 1 1 = unchanged. E.g. 1.06 1.02 0.94 for warm light.");

        this->vignette->setConstraints(0.0f, 1.0f);
        this->vignette->setDescription("How much the corners are darkened: 0 = no vignette, 1 = black corners.");

        this->vignetteSoftness->setConstraints(0.01f, 1.0f);
        this->vignetteSoftness->setDescription("How far the vignette reaches into the image: small = only the corners, 1 = from the centre on.");
    }

    ColorGradingComponent::~ColorGradingComponent()
    {
        this->pass = nullptr;
    }

    const Ogre::String& ColorGradingComponent::getName() const
    {
        return this->name;
    }

    void ColorGradingComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<ColorGradingComponent>(ColorGradingComponent::getStaticClassId(), ColorGradingComponent::getStaticClassName());
    }

    void ColorGradingComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool ColorGradingComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ColorGradingComponent::AttrLutTexture())
        {
            this->lutTexture->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ColorGradingComponent::AttrLutStrength())
        {
            this->lutStrength->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ColorGradingComponent::AttrExposure())
        {
            this->exposure->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ColorGradingComponent::AttrTemperature())
        {
            this->temperature->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ColorGradingComponent::AttrTint())
        {
            this->tint->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ColorGradingComponent::AttrContrast())
        {
            this->contrast->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ColorGradingComponent::AttrSaturation())
        {
            this->saturation->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ColorGradingComponent::AttrShadowTint())
        {
            this->shadowTint->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3::UNIT_SCALE));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ColorGradingComponent::AttrHighlightTint())
        {
            this->highlightTint->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3::UNIT_SCALE));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ColorGradingComponent::AttrVignette())
        {
            this->vignette->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.25f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == ColorGradingComponent::AttrVignetteSoftness())
        {
            this->vignetteSoftness->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.6f));
            propertyElement = propertyElement->next_sibling("property");
        }
        return success;
    }

    GameObjectCompPtr ColorGradingComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool ColorGradingComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ColorGradingComponent] Init component for game object: " + this->gameObjectPtr->getName());

        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &ColorGradingComponent::handleWorkspaceRecreated), EventDataHdrActivated::getStaticEventType());

        this->material = Ogre::MaterialManager::getSingletonPtr()->getByName(MATERIAL_NAME);
        if (true == this->material.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ColorGradingComponent] Could not set: " + this->effectName + " because the material: '" + MATERIAL_NAME + "' does not exist!");
            return false;
        }

        this->pass = this->material->getTechnique(0)->getPass(0);

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            // Values of a uniform the shader compiler removed must not throw
            this->pass->getFragmentProgramParameters()->setIgnoreMissingParams(true);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ColorGradingComponent::postInit");

        // Loads the LUT and sends all loaded values to the shader
        this->setLutTexture(this->lutTexture->getString());

        return success;
    }

    bool ColorGradingComponent::connect(void)
    {
        bool success = CompositorEffectBaseComponent::connect();
        this->simulating = true;
        return success;
    }

    bool ColorGradingComponent::disconnect(void)
    {
        this->simulating = false;
        return CompositorEffectBaseComponent::disconnect();
    }

    void ColorGradingComponent::onRemoveComponent(void)
    {
        CompositorEffectBaseComponent::onRemoveComponent();

        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &ColorGradingComponent::handleWorkspaceRecreated), EventDataHdrActivated::getStaticEventType());
    }

    void ColorGradingComponent::handleWorkspaceRecreated(NOWA::EventDataPtr eventData)
    {
        if (false == NOWA::AppStateManager::getSingletonPtr()->isSafeToDispatchEvents())
        {
            return;
        }

        boost::shared_ptr<EventDataHdrActivated> castEventData = boost::static_pointer_cast<EventDataHdrActivated>(eventData);

        // Only the workspace this effect belongs to. Outside of the simulation the effect stays off (like after WorkspaceBaseComponent::disconnect).
        if (castEventData->getGameObjectId() != this->workspaceGameObjectId->getULong() || false == this->simulating || false == this->isActivated())
        {
            return;
        }

        // The new workspace has added the node switched off: enable it again. Goes through the base class, only it is a friend of WorkspaceBaseComponent (also enables the other active effects and chains all nodes)
        CompositorEffectBaseComponent::setActivated(true);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ColorGradingComponent] Workspace recreated, effect: " + this->effectName + " switched on again for game object: " + this->gameObjectPtr->getName());
    }

    void ColorGradingComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (ColorGradingComponent::AttrLutTexture() == attribute->getName())
        {
            this->setLutTexture(attribute->getString());
        }
        else if (ColorGradingComponent::AttrLutStrength() == attribute->getName())
        {
            this->setLutStrength(attribute->getReal());
        }
        else if (ColorGradingComponent::AttrExposure() == attribute->getName())
        {
            this->setExposure(attribute->getReal());
        }
        else if (ColorGradingComponent::AttrTemperature() == attribute->getName())
        {
            this->setTemperature(attribute->getReal());
        }
        else if (ColorGradingComponent::AttrTint() == attribute->getName())
        {
            this->setTint(attribute->getReal());
        }
        else if (ColorGradingComponent::AttrContrast() == attribute->getName())
        {
            this->setContrast(attribute->getReal());
        }
        else if (ColorGradingComponent::AttrSaturation() == attribute->getName())
        {
            this->setSaturation(attribute->getReal());
        }
        else if (ColorGradingComponent::AttrShadowTint() == attribute->getName())
        {
            this->setShadowTint(attribute->getVector3());
        }
        else if (ColorGradingComponent::AttrHighlightTint() == attribute->getName())
        {
            this->setHighlightTint(attribute->getVector3());
        }
        else if (ColorGradingComponent::AttrVignette() == attribute->getName())
        {
            this->setVignette(attribute->getReal());
        }
        else if (ColorGradingComponent::AttrVignetteSoftness() == attribute->getName())
        {
            this->setVignetteSoftness(attribute->getReal());
        }
    }

    void ColorGradingComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Lut Texture"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lutTexture->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Lut Strength"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lutStrength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Exposure"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->exposure->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Temperature"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->temperature->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Tint"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->tint->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Contrast"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->contrast->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Saturation"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->saturation->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Shadow Tint"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shadowTint->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Highlight Tint"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->highlightTint->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Vignette"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->vignette->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Vignette Softness"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->vignetteSoftness->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String ColorGradingComponent::getClassName(void) const
    {
        return "ColorGradingComponent";
    }

    Ogre::String ColorGradingComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    bool ColorGradingComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Once, on the game object with the camera (the effect belongs to its workspace)
        return nullptr != NOWA::makeStrongPtr(gameObject->getComponent<CameraComponent>()) && nullptr == NOWA::makeStrongPtr(gameObject->getComponent<ColorGradingComponent>());
    }

    void ColorGradingComponent::pushParameters(void)
    {
        if (nullptr == this->pass)
        {
            return;
        }

        const Ogre::Real exposureFactor = Ogre::Math::Pow(2.0f, this->exposure->getReal());

        // White balance as channel factors: temperature shifts red against blue, tint green against red and blue.
        // Divided by the luminance of the factors, so that the brightness stays the same.
        const Ogre::Real temperatureValue = this->temperature->getReal();
        const Ogre::Real tintValue = this->tint->getReal();
        Ogre::Vector3 colorBalance(1.0f + 0.25f * temperatureValue + 0.08f * tintValue, 1.0f - 0.16f * tintValue, 1.0f - 0.25f * temperatureValue + 0.08f * tintValue);
        colorBalance.x = std::max(0.0f, colorBalance.x);
        colorBalance.z = std::max(0.0f, colorBalance.z);
        const Ogre::Real balanceLuminance = colorBalance.dotProduct(Ogre::Vector3(0.2126f, 0.7152f, 0.0722f));
        if (balanceLuminance > 0.0001f)
        {
            colorBalance /= balanceLuminance;
        }

        const Ogre::Real lutStrengthValue = (true == this->lutValid) ? this->lutStrength->getReal() : 0.0f;
        const Ogre::Real lutSizeValue = this->lutSize;
        const Ogre::Real contrastValue = this->contrast->getReal();
        const Ogre::Real saturationValue = this->saturation->getReal();
        const Ogre::Vector3 shadowTintValue = this->shadowTint->getVector3();
        const Ogre::Vector3 highlightTintValue = this->highlightTint->getVector3();
        const Ogre::Real vignetteValue = this->vignette->getReal();
        const Ogre::Real vignetteSoftnessValue = std::max(0.01f, this->vignetteSoftness->getReal());
        Ogre::Pass* passPtr = this->pass;

        // Not waiting: Lua may change values every frame (e.g. a fade), the material lives as long as the program
        NOWA::GraphicsModule::RenderCommand renderCommand = [passPtr, exposureFactor, colorBalance, contrastValue, saturationValue, shadowTintValue, highlightTintValue, lutStrengthValue, lutSizeValue, vignetteValue, vignetteSoftnessValue]()
        {
            Ogre::GpuProgramParametersSharedPtr params = passPtr->getFragmentProgramParameters();
            params->setNamedConstant("exposure", exposureFactor);
            params->setNamedConstant("colorBalance", colorBalance);
            params->setNamedConstant("contrast", contrastValue);
            params->setNamedConstant("saturation", saturationValue);
            params->setNamedConstant("shadowTint", shadowTintValue);
            params->setNamedConstant("highlightTint", highlightTintValue);
            params->setNamedConstant("lutStrength", lutStrengthValue);
            params->setNamedConstant("lutSize", lutSizeValue);
            params->setNamedConstant("vignetteStrength", vignetteValue);
            params->setNamedConstant("vignetteSoftness", vignetteSoftnessValue);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ColorGradingComponent::pushParameters");
    }

    void ColorGradingComponent::setLutTexture(const Ogre::String& lutTexture)
    {
        this->lutTexture->setValue(lutTexture);

        if (nullptr == this->pass)
        {
            return;
        }

        this->lutValid = false;

        if (false == lutTexture.empty())
        {
            if (false == Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(lutTexture))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ColorGradingComponent] LUT texture: '" + lutTexture + "' does not exist, the LUT is switched off. Game object: " + this->gameObjectPtr->getName());
            }
            else
            {
                bool valid = false;
                Ogre::Real size = this->lutSize;
                Ogre::Pass* passPtr = this->pass;

                NOWA::GraphicsModule::RenderCommand renderCommand = [passPtr, lutTexture, &valid, &size]()
                {
                    Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
                    // Linear (no sRGB), no mipmaps: the colour itself is the texture coordinate
                    Ogre::TextureGpu* texture = textureManager->createOrRetrieveTexture(lutTexture, Ogre::GpuPageOutStrategy::Discard, 0u, Ogre::TextureTypes::Type2D, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, 0u);
                    if (nullptr == texture)
                    {
                        return;
                    }

                    texture->scheduleTransitionTo(Ogre::GpuResidency::Resident);
                    texture->waitForData();

                    const Ogre::uint32 height = texture->getHeight();
                    if (height < 2u || texture->getWidth() != height * height)
                    {
                        return;
                    }

                    Ogre::TextureUnitState* textureUnitState = passPtr->getTextureUnitState(LUT_TEXTURE_UNIT);
                    if (nullptr == textureUnitState)
                    {
                        return;
                    }

                    textureUnitState->setTexture(texture);
                    size = static_cast<Ogre::Real>(height);
                    valid = true;
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ColorGradingComponent::setLutTexture");

                this->lutValid = valid;
                this->lutSize = size;

                if (false == valid)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                        "[ColorGradingComponent] LUT texture: '" + lutTexture + "' could not be used (it must be size * size x size pixels, e.g. 1024 x 32), the LUT is switched off. Game object: " + this->gameObjectPtr->getName());
                }
            }
        }

        this->pushParameters();
    }

    Ogre::String ColorGradingComponent::getLutTexture(void) const
    {
        return this->lutTexture->getString();
    }

    void ColorGradingComponent::setLutStrength(Ogre::Real lutStrength)
    {
        this->lutStrength->setValue(Ogre::Math::Clamp(lutStrength, 0.0f, 1.0f));
        this->pushParameters();
    }

    Ogre::Real ColorGradingComponent::getLutStrength(void) const
    {
        return this->lutStrength->getReal();
    }

    void ColorGradingComponent::setExposure(Ogre::Real exposure)
    {
        this->exposure->setValue(Ogre::Math::Clamp(exposure, -4.0f, 4.0f));
        this->pushParameters();
    }

    Ogre::Real ColorGradingComponent::getExposure(void) const
    {
        return this->exposure->getReal();
    }

    void ColorGradingComponent::setTemperature(Ogre::Real temperature)
    {
        this->temperature->setValue(Ogre::Math::Clamp(temperature, -1.0f, 1.0f));
        this->pushParameters();
    }

    Ogre::Real ColorGradingComponent::getTemperature(void) const
    {
        return this->temperature->getReal();
    }

    void ColorGradingComponent::setTint(Ogre::Real tint)
    {
        this->tint->setValue(Ogre::Math::Clamp(tint, -1.0f, 1.0f));
        this->pushParameters();
    }

    Ogre::Real ColorGradingComponent::getTint(void) const
    {
        return this->tint->getReal();
    }

    void ColorGradingComponent::setContrast(Ogre::Real contrast)
    {
        this->contrast->setValue(Ogre::Math::Clamp(contrast, 0.0f, 3.0f));
        this->pushParameters();
    }

    Ogre::Real ColorGradingComponent::getContrast(void) const
    {
        return this->contrast->getReal();
    }

    void ColorGradingComponent::setSaturation(Ogre::Real saturation)
    {
        this->saturation->setValue(Ogre::Math::Clamp(saturation, 0.0f, 3.0f));
        this->pushParameters();
    }

    Ogre::Real ColorGradingComponent::getSaturation(void) const
    {
        return this->saturation->getReal();
    }

    void ColorGradingComponent::setShadowTint(const Ogre::Vector3& shadowTint)
    {
        this->shadowTint->setValue(shadowTint);
        this->pushParameters();
    }

    Ogre::Vector3 ColorGradingComponent::getShadowTint(void) const
    {
        return this->shadowTint->getVector3();
    }

    void ColorGradingComponent::setHighlightTint(const Ogre::Vector3& highlightTint)
    {
        this->highlightTint->setValue(highlightTint);
        this->pushParameters();
    }

    Ogre::Vector3 ColorGradingComponent::getHighlightTint(void) const
    {
        return this->highlightTint->getVector3();
    }

    void ColorGradingComponent::setVignette(Ogre::Real vignette)
    {
        this->vignette->setValue(Ogre::Math::Clamp(vignette, 0.0f, 1.0f));
        this->pushParameters();
    }

    Ogre::Real ColorGradingComponent::getVignette(void) const
    {
        return this->vignette->getReal();
    }

    void ColorGradingComponent::setVignetteSoftness(Ogre::Real vignetteSoftness)
    {
        this->vignetteSoftness->setValue(Ogre::Math::Clamp(vignetteSoftness, 0.01f, 1.0f));
        this->pushParameters();
    }

    Ogre::Real ColorGradingComponent::getVignetteSoftness(void) const
    {
        return this->vignetteSoftness->getReal();
    }

    // Lua registration part

    ColorGradingComponent* getColorGradingComponent(GameObject* gameObject)
    {
        return makeStrongPtr<ColorGradingComponent>(gameObject->getComponent<ColorGradingComponent>()).get();
    }

    ColorGradingComponent* getColorGradingComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<ColorGradingComponent>(gameObject->getComponentFromName<ColorGradingComponent>(name)).get();
    }

    void ColorGradingComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<ColorGradingComponent, GameObjectComponent>("ColorGradingComponent")
                .def("setActivated", &ColorGradingComponent::setActivated)
                .def("isActivated", &ColorGradingComponent::isActivated)
                .def("setLutTexture", &ColorGradingComponent::setLutTexture)
                .def("getLutTexture", &ColorGradingComponent::getLutTexture)
                .def("setLutStrength", &ColorGradingComponent::setLutStrength)
                .def("getLutStrength", &ColorGradingComponent::getLutStrength)
                .def("setExposure", &ColorGradingComponent::setExposure)
                .def("getExposure", &ColorGradingComponent::getExposure)
                .def("setTemperature", &ColorGradingComponent::setTemperature)
                .def("getTemperature", &ColorGradingComponent::getTemperature)
                .def("setTint", &ColorGradingComponent::setTint)
                .def("getTint", &ColorGradingComponent::getTint)
                .def("setContrast", &ColorGradingComponent::setContrast)
                .def("getContrast", &ColorGradingComponent::getContrast)
                .def("setSaturation", &ColorGradingComponent::setSaturation)
                .def("getSaturation", &ColorGradingComponent::getSaturation)
                .def("setShadowTint", &ColorGradingComponent::setShadowTint)
                .def("getShadowTint", &ColorGradingComponent::getShadowTint)
                .def("setHighlightTint", &ColorGradingComponent::setHighlightTint)
                .def("getHighlightTint", &ColorGradingComponent::getHighlightTint)
                .def("setVignette", &ColorGradingComponent::setVignette)
                .def("getVignette", &ColorGradingComponent::getVignette)
                .def("setVignetteSoftness", &ColorGradingComponent::setVignetteSoftness)
                .def("getVignetteSoftness", &ColorGradingComponent::getVignetteSoftness)];

        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "class inherits GameObjectComponent", ColorGradingComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "void setActivated(bool activated)", "Switches the colour grading on or off.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "bool isActivated()", "Gets whether the colour grading is on.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "void setLutTexture(String lutTexture)",
            "Sets the look up table strip (size * size x size pixels, e.g. ColorGradingLut_Desert.png). Loads the texture, so do not call it every frame. Empty = no LUT.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "String getLutTexture()", "Gets the look up table texture name.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "void setLutStrength(float lutStrength)", "Sets how strong the LUT is applied (0 - 1). Can be faded every frame.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "float getLutStrength()", "Gets the LUT strength.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "void setExposure(float exposure)", "Sets the exposure in stops (-4 - 4): +1 doubles the brightness, -1 halves it.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "float getExposure()", "Gets the exposure in stops.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "void setTemperature(float temperature)", "Sets the white balance temperature (-1 = cold blue, 0 = neutral, 1 = warm orange).");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "float getTemperature()", "Gets the white balance temperature.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "void setTint(float tint)", "Sets the white balance tint (-1 = green, 0 = neutral, 1 = magenta).");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "float getTint()", "Gets the white balance tint.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "void setContrast(float contrast)", "Sets the contrast around mid grey (0 - 3, 1 = unchanged).");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "float getContrast()", "Gets the contrast.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "void setSaturation(float saturation)", "Sets the saturation (0 = black and white, 1 = unchanged, up to 3).");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "float getSaturation()", "Gets the saturation.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "void setShadowTint(Vector3 shadowTint)", "Sets the colour the dark parts are multiplied with (1 1 1 = unchanged).");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "Vector3 getShadowTint()", "Gets the shadow tint.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "void setHighlightTint(Vector3 highlightTint)", "Sets the colour the bright parts are multiplied with (1 1 1 = unchanged).");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "Vector3 getHighlightTint()", "Gets the highlight tint.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "void setVignette(float vignette)", "Sets how much the corners are darkened (0 - 1).");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "float getVignette()", "Gets the vignette strength.");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "void setVignetteSoftness(float vignetteSoftness)", "Sets how far the vignette reaches into the image (0.01 - 1).");
        LuaScriptApi::getInstance()->addClassToCollection("ColorGradingComponent", "float getVignetteSoftness()", "Gets the vignette softness.");

        gameObjectClass.def("getColorGradingComponent", (ColorGradingComponent * (*)(GameObject*)) & getColorGradingComponent);
        gameObjectClass.def("getColorGradingComponentFromName", &getColorGradingComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ColorGradingComponent getColorGradingComponent()", "Gets the ColorGradingComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ColorGradingComponent getColorGradingComponentFromName(String name)", "Gets the ColorGradingComponent by its component name.");

        gameObjectControllerClass.def("castColorGradingComponent", &GameObjectController::cast<ColorGradingComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "ColorGradingComponent castColorGradingComponent(ColorGradingComponent other)", "Casts an incoming type from a function for Lua auto completion.");
    }

}; // namespace end
