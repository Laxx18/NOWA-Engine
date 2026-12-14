#include "NOWAPrecompiled.h"

#include "CameraComponent.h"
#include "GameObjectController.h"
#include "OceanComponent.h"
#include "TerraComponent.h"
#include "WorkspaceComponents.h"
#include "camera/CameraManager.h"
#include "main/AppStateManager.h"
#include "modules/OgreNewtModule.h"
#include "modules/WorkspaceModule.h"
#include "ocean/OgreHlmsOcean.h"
#include "utilities/XMLConverter.h"

#include "RenderQueueEnums.h"

#include <chrono>
#include <limits>

namespace
{
    // Ground ray for the shore map: only static bodies of the given categories. Floating/dynamic bodies (barrels, boats, player) and trigger
    // volumes (buoyancy water boxes) are no ground, the ray goes on to what lies below them.
    class ShoreGroundRaycast : public OgreNewt::BasicRaycast
    {
    public:
        explicit ShoreGroundRaycast(unsigned int categoryIds) : OgreNewt::BasicRaycast(), categoryIds(categoryIds)
        {
        }

        virtual bool userPreFilterCallback(OgreNewt::Body* body) override
        {
            if (false == OgreNewt::BasicRaycast::userPreFilterCallback(body))
            {
                return false;
            }

            ndBodyKinematic* newtonBody = body->getNewtonBody();
            if (nullptr == newtonBody || nullptr != newtonBody->GetAsBodyTriggerVolume())
            {
                return false;
            }

            if (body->getMass() > 0.0f)
            {
                return false;
            }

            const unsigned int type = body->getType();
            return type == (type & this->categoryIds);
        }

    private:
        unsigned int categoryIds;
    };
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    OceanComponent::OceanComponent() :
        GameObjectComponent(),
        ocean(nullptr),
        datablock(nullptr),
        postInitDone(false),
        usedCamera(nullptr),
        cameraId(new Variant(OceanComponent::AttrCameraId(), static_cast<unsigned long>(0), this->attributes, true)),
        deepColour(new Variant(OceanComponent::AttrDeepColour(), Ogre::Vector3(0.3f, 0.8f, 2.2f), this->attributes)),
        shallowColour(new Variant(OceanComponent::AttrShallowColour(), Ogre::Vector3(0.6f, 1.4f, 2.2f), this->attributes)),
        brdf(new Variant(OceanComponent::AttrBrdf(), {"Default", "CookTorrance", "BlinnPhong", "DefaultUncorrelated", "DefaultSeparateDiffuseFresnel", "CookTorranceSeparateDiffuseFresnel", "BlinnPhongSeparateDiffuseFresnel"}, this->attributes)),
        reflectionTextureName(new Variant(OceanComponent::AttrReflectionTexture(), std::vector<Ogre::String>(), this->attributes)),
        shaderWavesScale(new Variant(OceanComponent::AttrShaderWavesScale(), 1.0f, this->attributes)),
        wavesIntensity(new Variant(OceanComponent::AttrWavesIntensity(), 0.8f, this->attributes)),
        oceanWavesScale(new Variant(OceanComponent::AttrOceanWavesScale(), 1.6f, this->attributes)),
        oceanSize(new Variant(OceanComponent::AttrOceanSize(), Ogre::Vector2(200.0f, 200.0f), this->attributes)),
        oceanCenter(new Variant(OceanComponent::AttrOceanCenter(), Ogre::Vector3::ZERO, this->attributes)),
        useSkirts(new Variant(OceanComponent::AttrUseSkirts(), true, this->attributes)),
        waveTimeScale(new Variant(OceanComponent::AttrWaveTimeScale(), 2.0f, this->attributes)),
        waveFrequencyScale(new Variant(OceanComponent::AttrWaveFrequencyScale(), 1.0f, this->attributes)),
        waveChaos(new Variant(OceanComponent::AttrWaveChaos(), 0.0f, this->attributes)),
        reflectionStrength(new Variant(AttrReflectionStrength(), 1.0f, attributes)),
        baseRoughness(new Variant(AttrBaseRoughness(), 0.01f, attributes)),
        foamRoughness(new Variant(AttrFoamRoughness(), 0.5f, attributes)),
        ambientReduction(new Variant(AttrAmbientReduction(), 0.5f, attributes)),
        diffuseScale(new Variant(AttrDiffuseScale(), 0.01f, attributes)),
        foamIntensity(new Variant(AttrFoamIntensity(), 1.0f, attributes)),
        shoreWaves(new Variant(OceanComponent::AttrShoreWaves(), true, this->attributes)),
        shoreTexelSize(new Variant(OceanComponent::AttrShoreTexelSize(), 0.5f, this->attributes)),
        shoreMaxDepth(new Variant(OceanComponent::AttrShoreMaxDepth(), 4.0f, this->attributes)),
        shoreMaxDistance(new Variant(OceanComponent::AttrShoreMaxDistance(), 25.0f, this->attributes)),
        surfWaveLength(new Variant(OceanComponent::AttrSurfWaveLength(), 8.0f, this->attributes)),
        surfSpeed(new Variant(OceanComponent::AttrSurfSpeed(), 2.5f, this->attributes)),
        surfHeight(new Variant(OceanComponent::AttrSurfHeight(), 0.35f, this->attributes)),
        shoreWaveDamping(new Variant(OceanComponent::AttrShoreWaveDamping(), 0.7f, this->attributes)),
        shoreFoamIntensity(new Variant(OceanComponent::AttrShoreFoamIntensity(), 1.0f, this->attributes)),
        shoreFoamWidth(new Variant(OceanComponent::AttrShoreFoamWidth(), 1.5f, this->attributes)),
        shallowTint(new Variant(OceanComponent::AttrShallowTint(), 0.6f, this->attributes)),
        shoreCategories(new Variant(OceanComponent::AttrShoreCategories(), Ogre::String("All"), this->attributes)),
        underwaterCheckOffset(new Variant(OceanComponent::AttrUnderwaterCheckOffset(), Ogre::Vector3::ZERO, this->attributes)),
        underwaterTargetId(new Variant(OceanComponent::AttrUnderwaterTargetId(), static_cast<unsigned long>(0), this->attributes, true)),
        bakeShoreMapAction(new Variant(OceanComponent::AttrBakeShoreMap(), "Bake Shore Map Now", this->attributes)),
        shoreBakePending(true),
        targetUnderwater(false)
    {
        this->cameraId->setDescription("The optional camera game object id which can be set. E.g. useful if the MinimapComponent is involved, to set the minimap camera, so that ocean is painted correctly on minimap. Can be left of, default is the "
                                       "main active camera.");

        this->deepColour->setDescription("Ocean deep water colour (Vector3 RGB). Example values: Dark stormy ocean: 0.10 0.15 0.40, Natural deep blue ocean: 0.13 0.22 0.57, "
                                         "Tropical deep water: 0.20 0.30 0.60. Use lower values for darker oceans and higher values for clearer water. Values are multiplied internally by INV_PI.");
        this->deepColour->addUserData(GameObject::AttrActionColorDialog());

        this->shallowColour->setDescription("Ocean shallow water colour (Vector3 RGB). Example values: Cold shallow water: 0.25 0.50 0.80, Natural wave crests: 0.31 0.79 1.41, "
                                            "Tropical turquoise water: 0.60 1.40 2.20. Use higher and more greenish values than deepColour to get bright waves and foam. Values are multiplied internally by INV_PI.");
        this->shallowColour->addUserData(GameObject::AttrActionColorDialog());

        this->brdf->setDescription("Ocean BRDF model (enum as integer, e.g. BlinnPhong).");

        // ==================== Wave shape & detail ====================

        this->shaderWavesScale->setDescription("Shader-side wave detail scale. Controls the frequency of fine surface detail and normals. "
                                               "Lower values smooth the surface, higher values add sharper, more detailed ripples.");
        this->shaderWavesScale->setConstraints(0.25f, 4.0f);

        this->wavesIntensity->setDescription("Wave amplitude / height scale. Controls the vertical displacement of the ocean surface. "
                                             "Higher values create larger waves and stronger silhouettes. Note: the height is divided by Ocean Waves Scale (2 = half height).");
        this->wavesIntensity->setConstraints(0.0f, 10.0f);

        this->oceanWavesScale->setDescription("Wave size / tiling scale. Controls the overall wavelength of ocean waves. "
                                              "Lower values create denser, choppier waves, higher values produce large, slow swells.");
        this->oceanWavesScale->setConstraints(0.25f, 4.0f);

        // ==================== Ocean placement & geometry ====================

        this->oceanSize->setDescription("Ocean size in world units. Defines the horizontal extent of the ocean surface (X/Z). "
                                        "Larger values cover more area but may increase update cost.");

        this->oceanCenter->setDescription("Ocean center position in world space. The ocean surface is generated symmetrically around this point.");

        this->useSkirts->setDescription("Enables skirts on distant ocean cells to hide LOD cracks. "
                                        "Recommended for above-water views; automatically disabled when underwater.");

        // ==================== Wave animation ====================

        this->waveTimeScale->setDescription("Global wave animation speed multiplier. Scales the time progression of all wave motion. "
                                            "Values above 1.0 speed up the ocean, lower values slow it down.");
        this->waveTimeScale->setConstraints(0.0f, 3.0f);

        this->waveFrequencyScale->setDescription("Wave frequency scale. Controls how often wave patterns repeat across the surface. "
                                                 "Higher values increase wave density, lower values create broader, smoother patterns.");
        this->waveFrequencyScale->setConstraints(0.25f, 2.5f);

        this->waveChaos->setDescription("Wave chaos factor. Adds time-varying rotation and scale offsets to reduce visible repetition. "
                                        "Small values add natural variation; high values create chaotic, unstable motion.");
        this->waveChaos->setConstraints(0.0f, 1.0f);

        // ==================== Reflection & shading ====================

        this->reflectionStrength->setDescription("Reflection strength. Controls the intensity of specular environment reflections on the water surface. "
                                                 "Lower values reduce mirror-like appearance.");
        this->reflectionStrength->setConstraints(0.0f, 1.0f);

        this->baseRoughness->setDescription("Base water surface roughness. Controls the sharpness of reflections on calm water areas. "
                                            "Lower values produce crisp reflections, higher values blur them.");
        this->baseRoughness->setConstraints(0.001f, 1.0f);

        this->foamRoughness->setDescription("Foam roughness. Controls reflection sharpness in foam-covered areas. "
                                            "Higher values soften highlights and reduce specular intensity on foam.");
        this->foamRoughness->setConstraints(0.001f, 1.0f);

        this->ambientReduction->setDescription("Ambient light reduction factor. Reduces the contribution of ambient lighting on the ocean surface. "
                                               "Useful to prevent overly bright or flat-looking water.");
        this->ambientReduction->setConstraints(0.0f, 1.0f);

        this->diffuseScale->setDescription("Diffuse lighting scale. Controls the amount of diffuse light applied to the water surface. "
                                           "Water typically relies more on reflections than diffuse shading.");
        this->diffuseScale->setConstraints(0.0f, 1.0f);

        this->foamIntensity->setDescription("Foam intensity. Controls overall visibility and brightness of foam patterns on the water surface.");
        this->foamIntensity->setConstraints(0.0f, 1.0f);

        this->reflectionTextureName->setDescription("Reflection cubemap texture used for ocean specular reflections (Skies/*.dds).");
        this->setReflectionTextureNames();

        // ==================== Shore waves / foam ====================

        this->shoreWaves->setDescription("Shore waves and foam. A shore map is baked from the ground below the water: Terra heights where there is a Terra, "
                                         "else physics rays down onto static bodies (Shore Categories). Gives lighter shallow water, a foam line at the beach, "
                                         "calmer water in the shallows and surf crests that run onto the shore. Works for Terra, meshes, blocks, procedural objects. "
                                         "Direct3D 11, OpenGL/Vulkan and Metal.");

        this->shoreTexelSize->setDescription("Size of one shore map texel in meters. Smaller = finer coast line but longer baking (the map has at most 1024 x 1024 texels). "
                                             "With Terra baking is very fast, with physics rays it takes longer (see log 'Shore map baked').");
        this->shoreTexelSize->setConstraints(0.05f, 10.0f);

        this->shoreMaxDepth->setDescription("Water depth in meters at which the shallow water effects end (tint, calm water).");
        this->shoreMaxDepth->setConstraints(0.1f, 100.0f);

        this->shoreMaxDistance->setDescription("Distance from the shore line in meters in which surf crests are created. They grow towards the shore.");
        this->shoreMaxDistance->setConstraints(1.0f, 500.0f);

        this->surfWaveLength->setDescription("Distance between two surf crests in meters.");
        this->surfWaveLength->setConstraints(0.5f, 100.0f);

        this->surfSpeed->setDescription("Speed in m/s with which the surf crests run towards the shore (scaled by Wave Time Scale).");
        this->surfSpeed->setConstraints(0.0f, 20.0f);

        this->surfHeight->setDescription("Height of the surf crests in meters at the shore. 0 = no surf geometry, only foam.");
        this->surfHeight->setConstraints(0.0f, 5.0f);

        this->shoreWaveDamping->setDescription("How much the ocean surface calms down in shallow water (smoother normals, less wave colour and foam). The water height is not changed. 0 = not at all, 1 = smooth at the shore line.");
        this->shoreWaveDamping->setConstraints(0.0f, 1.0f);

        this->shoreFoamIntensity->setDescription("Visibility of the shore foam (foam line at the beach and foam on the surf crests).");
        this->shoreFoamIntensity->setConstraints(0.0f, 1.0f);

        this->shoreFoamWidth->setDescription("Width in meters of the foam line where the water touches the land.");
        this->shoreFoamWidth->setConstraints(0.0f, 20.0f);

        this->shallowTint->setDescription("How much the shallow water gets the brighter Shallow Colour (turquoise beach water). 0 = off.");
        this->shallowTint->setConstraints(0.0f, 1.0f);

        this->shoreCategories->setDescription("Only for parts without Terra: categories of static physics bodies that count as ground for the shore map, "
                                              "e.g. 'All' or '+All-Bridge'. Dynamic bodies and trigger volumes are always ignored.");

        this->underwaterCheckOffset->setDescription("Offset added to the camera position for the underwater test (fullscreen underwater effect). "
                                                    "A side view camera stands in front of the play plane and so outside the ocean rect, e.g. 0 0 -11 "
                                                    "for a camera 11 m in front of z 0. A negative y switches the effect on earlier, before the camera itself dives. "
                                                    "With an 'Underwater Target Id' the offset is added to the position of that game object instead.");

        this->underwaterTargetId->setDescription("Game object whose position (plus 'Underwater Check Offset') decides the fullscreen underwater effect instead "
                                                 "of the camera, 0 = the camera. For side view games, where the camera stays above the water while the "
                                                 "player swims: e.g. the player with offset 0 0.4 0 (his origin is at his feet).");

        this->bakeShoreMapAction->addUserData(GameObject::AttrActionExec());
        this->bakeShoreMapAction->addUserData(GameObject::AttrActionExecId(), "OceanComponent.BakeShoreMap");
        this->bakeShoreMapAction->setDescription("Bakes the shore map again. Press it after changing the terrain or moving islands/rocks. "
                                                 "It is also baked automatically when the scene has been loaded.");
    }

    OceanComponent::~OceanComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[OceanComponent] Destructor ocean component for game object: " + this->gameObjectPtr->getName());

        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &OceanComponent::handleSwitchCamera), EventDataSwitchCamera::getStaticEventType());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &OceanComponent::handleSceneParsed), EventDataSceneParsed::getStaticEventType());

        this->destroyOcean();
    }

    bool OceanComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CameraId")
        {
            this->cameraId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DeepColour")
        {
            this->deepColour->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3(0.0f, 0.2f, 0.4f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShallowColour")
        {
            this->shallowColour->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3(0.0f, 0.6f, 0.8f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Brdf")
        {
            this->brdf->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ReflectionTextureName")
        {
            this->reflectionTextureName->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShaderWavesScale")
        {
            this->shaderWavesScale->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WavesIntensity")
        {
            this->wavesIntensity->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.8f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OceanWavesScale")
        {
            this->oceanWavesScale->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.6f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UseSkirts")
        {
            this->useSkirts->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WaveTimeScale")
        {
            this->waveTimeScale->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WaveFrequencyScale")
        {
            this->waveFrequencyScale->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WaveChaos")
        {
            this->waveChaos->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Size")
        {
            this->oceanSize->setValue(XMLConverter::getAttribVector2(propertyElement, "data", Ogre::Vector2(200.0f, 200.0f)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Center")
        {
            this->oceanCenter->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3::ZERO));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ReflectionStrength")
        {
            reflectionStrength->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BaseRoughness")
        {
            baseRoughness->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.01f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FoamRoughness")
        {
            foamRoughness->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AmbientReduction")
        {
            ambientReduction->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DiffuseScale")
        {
            diffuseScale->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.01f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FoamIntensity")
        {
            foamIntensity->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShoreWaves")
        {
            this->shoreWaves->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShoreTexelSize")
        {
            this->shoreTexelSize->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShoreMaxDepth")
        {
            this->shoreMaxDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 4.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShoreMaxDistance")
        {
            this->shoreMaxDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data", 25.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SurfWaveLength")
        {
            this->surfWaveLength->setValue(XMLConverter::getAttribReal(propertyElement, "data", 8.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SurfSpeed")
        {
            this->surfSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 2.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SurfHeight")
        {
            this->surfHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.35f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShoreWaveDamping")
        {
            this->shoreWaveDamping->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.7f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShoreFoamIntensity")
        {
            this->shoreFoamIntensity->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShoreFoamWidth")
        {
            this->shoreFoamWidth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShallowTint")
        {
            this->shallowTint->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.6f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShoreCategories")
        {
            this->shoreCategories->setValue(XMLConverter::getAttrib(propertyElement, "data", "All"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UnderwaterCheckOffset")
        {
            this->underwaterCheckOffset->setValue(XMLConverter::getAttribVector3(propertyElement, "data", Ogre::Vector3::ZERO));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UnderwaterTargetId")
        {
            this->underwaterTargetId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr OceanComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool OceanComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[OceanComponent] Init ocean component for game object: " + this->gameObjectPtr->getName());

        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &OceanComponent::handleSwitchCamera), EventDataSwitchCamera::getStaticEventType());
        // Shore map: baked when all game objects (Terra, physics bodies) of the scene exist
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &OceanComponent::handleSceneParsed), EventDataSceneParsed::getStaticEventType());

        this->gameObjectPtr->setDoNotDestroyMovableObject(true);

        // this->gameObjectPtr->setUseReflection(false);
        // this->gameObjectPtr->getAttribute(GameObject::AttrUseReflection())->setVisible(false);
        this->gameObjectPtr->getAttribute(GameObject::AttrMeshName())->setVisible(false);
        this->gameObjectPtr->getAttribute(GameObject::AttrScale())->setVisible(false);
        this->gameObjectPtr->getAttribute(GameObject::AttrPosition())->setVisible(false);

        this->gameObjectPtr->getAttribute(GameObject::AttrCastShadows())->setVisible(false);
        this->gameObjectPtr->getAttribute(GameObject::AttrDynamic())->setVisible(false);
        this->gameObjectPtr->getAttribute(GameObject::AttrClampY())->setVisible(false);

        // Populate reflection texture dropdown and apply selection
        this->setReflectionTextureNames();
        this->setReflectionTextureName(this->reflectionTextureName->getListSelectedValue());

        this->postInitDone = true;

        this->createOcean();
        return true;
    }

    void OceanComponent::handleSwitchCamera(EventDataPtr eventData)
    {
        // An explicitly set camera (CameraId) stays bound, no matter which camera renders.
        if (0 != this->cameraId->getULong() || nullptr == this->ocean)
        {
            return;
        }

        boost::shared_ptr<EventDataSwitchCamera> castEventData = boost::static_pointer_cast<EventDataSwitchCamera>(eventData);
        unsigned long id = std::get<0>(castEventData->getCameraGameObjectData());
        bool active = std::get<2>(castEventData->getCameraGameObjectData());

        if (false == active)
        {
            return;
        }

        // Attention: The old code only looked at the OTHER cameras (id != sender). When the GameCamera got activated (e.g. by the Lua connect),
        // the MainCamera was already deactivated, so nothing matched and the ocean stayed bound to the MainCamera. The ocean culls its cells
        // against the frustum of that camera, so nothing was visible in the game view. Now the sender itself is checked. The event is queued,
        // so a stale event of a camera that is not active anymore is ignored.
        GameObjectPtr senderGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(id);
        if (nullptr == senderGameObjectPtr)
        {
            return;
        }

        auto senderCameraCompPtr = NOWA::makeStrongPtr(senderGameObjectPtr->getComponent<CameraComponent>());
        if (nullptr == senderCameraCompPtr || nullptr == senderCameraCompPtr->getCamera() || false == senderCameraCompPtr->isActivated())
        {
            return;
        }

        Ogre::Camera* newCamera = senderCameraCompPtr->getCamera();
        if (newCamera == this->usedCamera)
        {
            return;
        }

        // No destroy/create anymore: just rebind the camera (Ocean::setCamera) on the render thread and tell the workspace of the new camera
        // (primary workspace now) about the ocean (underwater effect), like createOcean does.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, newCamera]()
        {
            this->usedCamera = newCamera;
            if (nullptr != this->ocean)
            {
                this->ocean->setCamera(newCamera);
            }

            WorkspaceBaseComponent* workspaceBaseComponent = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getPrimaryWorkspaceComponent();
            if (nullptr != workspaceBaseComponent)
            {
                workspaceBaseComponent->setUseOcean(true, this);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::handleSwitchCamera");
    }

    void OceanComponent::handleSceneParsed(EventDataPtr eventData)
    {
        this->bakeShoreMap(false);
    }

    bool OceanComponent::connect(void)
    {
        // Scene was loaded without the scene parsed event (e.g. component added in the editor to a scene without Terra)
        if (true == this->shoreBakePending)
        {
            this->bakeShoreMap(false);
        }
        return true;
    }

    bool OceanComponent::disconnect(void)
    {
        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);

        this->targetUnderwater.store(false);

        return true;
    }

    void OceanComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (false == notSimulating)
        {
            this->updateTargetUnderwater();

            auto closureFunction = [this](Ogre::Real renderDt)
            {
                if (nullptr != this->ocean)
                {
                    this->ocean->update(renderDt);
                }
            };
            Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
            NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
        }
    }

    void OceanComponent::createOcean(void)
    {
        if (nullptr == this->ocean && nullptr != AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera() && true == this->postInitDone)
        {
            GraphicsModule::RenderCommand renderCommand = [this]()
            {
                if (this->cameraId->getULong() != 0)
                {
                    GameObjectPtr cameraGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->cameraId->getULong());
                    if (nullptr != cameraGameObjectPtr)
                    {
                        auto cameraCompPtr = NOWA::makeStrongPtr(cameraGameObjectPtr->getComponent<CameraComponent>());
                        if (nullptr != cameraCompPtr)
                        {
                            this->usedCamera = cameraCompPtr->getCamera();
                        }
                    }
                }
                else
                {
                    this->usedCamera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
                }

                // Create ocean
                // Attention: Render queue like Terra (11), not 0. WorkspaceBackgroundComponent (GameCamera) renders queue 0-1 BEFORE its fullscreen
                // background quad, so an ocean in queue 0 was painted over by the background layers and was invisible in the game.
                this->ocean = new Ogre::Ocean(Ogre::Id::generateNewId<Ogre::MovableObject>(), &this->gameObjectPtr->getSceneManager()->_getEntityMemoryManager(Ogre::SCENE_DYNAMIC), this->gameObjectPtr->getSceneManager(), NOWA::RENDER_QUEUE_TERRA,
                    Ogre::Root::getSingletonPtr()->getCompositorManager2(), this->usedCamera);

                this->ocean->setCastShadows(false);
                this->ocean->setName(this->gameObjectPtr->getName());

                // IMPORTANT: must be set before create() because it affects cell geometry
                this->ocean->setUseSkirts(this->useSkirts->getBool());
                Ogre::Vector3 center = this->oceanCenter->getVector3();
                Ogre::Vector2 size = this->oceanSize->getVector2();
                this->ocean->create(center, size);

                // Runtime wave parameters (Ocean side)
                this->ocean->setWavesIntensity(this->wavesIntensity->getReal());
                this->ocean->setWavesScale(this->oceanWavesScale->getReal());

                this->ocean->setWaveTimeScale(this->waveTimeScale->getReal());
                this->ocean->setWaveFrequencyScale(this->waveFrequencyScale->getReal());
                this->ocean->setWaveChaos(this->waveChaos->getReal());
                this->ocean->setUnderwaterCheckOffset(this->underwaterCheckOffset->getVector3());

                this->ocean->setBasePixelDimension(32);

                auto* hlmsOcean = static_cast<Ogre::HlmsOcean*>(Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_USER1));

                hlmsOcean->setOceanDataTextureName("oceanData.dds");
                hlmsOcean->setWeightTextureName("weight.dds");
                // Load the textures now, outside of rendering. Lazy loading in HlmsOcean::fillBuffersFor calls waitForStreamingCompletion while
                // HlmsPbs (items in queue 10) has its const buffers mapped -> "Don't advanceFrame while mapped!".
                hlmsOcean->ensureOceanTexturesLoaded();

                hlmsOcean->setAmbientLightMode(this->mapPbsLightModeToOceanMapMode(NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->getAmbientLightMode()));
                hlmsOcean->setShadowSettings(this->mapPbsShadowSettingsToOceanShadowSettings(NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->getShadowQuality()));

                if (nullptr == this->datablock)
                {
                    Ogre::String datablockName = "Ocean_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());

                    // Shore waves: the breaking surf crests fold over (overhang), the folded triangles face backwards and would be culled -> double sided.
                    Ogre::HlmsMacroblock macroblock;
                    macroblock.mCullMode = true == this->shoreWaves->getBool() ? Ogre::CULL_NONE : Ogre::CULL_CLOCKWISE;
                    this->datablock = static_cast<Ogre::HlmsOceanDatablock*>(hlmsOcean->createDatablock(datablockName, datablockName, macroblock, Ogre::HlmsBlendblock(), Ogre::HlmsParamVec()));

                    this->ocean->setDatablock(this->datablock);

                    this->datablock->setDeepColour(this->deepColour->getVector3());
                    this->datablock->setShallowColour(this->shallowColour->getVector3());

                    this->datablock->setReflectionStrength(reflectionStrength->getReal());
                    this->datablock->setBaseRoughness(baseRoughness->getReal());
                    this->datablock->setFoamRoughness(foamRoughness->getReal());
                    this->datablock->setAmbientReduction(ambientReduction->getReal());
                    this->datablock->setDiffuseScale(diffuseScale->getReal());
                    this->datablock->setFoamIntensity(foamIntensity->getReal());

                    // Transparency will not work:
                    // this->datablock->setTransparency(0.5f);

                    /*You have THREE choices :

                    OPTION A : Live with minor seams(RECOMMENDED)
                        - Keep + 1 vertices
                        - Use large cells(basePixelDimension = 256)
                        - Seams are minimal and realistic
                        - Ocean looks good from normal viewing distance

                        OPTION B : No transparency
                        - Keep + 1 vertices
                        - setTransparency(1.0f) = fully opaque
                        - No seams because no alpha blending
                        - Ocean is solid(like in your original code)

                        OPTION C : Advanced mesh solution(COMPLEX)
                        - Modify vertex shader to adjust edge vertices
                        - Requires deep understanding of mesh generation
                        - Not recommended unless you're an expert*/

                    /*
                    RECOMMENDED SETTINGS FOR BEST RESULTS:

                    For Clear Water (minimal borders):
                    - setBasePixelDimension(256)
                    - setTransparency(0.4f)
                    - setBaseRoughness(0.01f)

                    For Realistic Ocean (balanced):
                    - setBasePixelDimension(128)
                    - setTransparency(0.6f)
                    - setBaseRoughness(0.02f)

                    For Murky/Deep Water:
                    - setBasePixelDimension(64)
                    - setTransparency(0.85f)
                    - setBaseRoughness(0.05f)

                    PERFORMANCE NOTE:
                    Larger basePixelDimension = fewer cells = better performance
                    But also less geometric detail in waves

                    VISUAL QUALITY:
                    The fresnel effect makes water:
                    - More transparent when looking straight down
                    - More opaque at grazing angles (horizon)
                    This is physically accurate for water!

                    */

                    this->datablock->setBrdf(this->mapStringToOceanBrdf(this->brdf->getListSelectedValue()));

                    // Shader-side detail scale
                    this->datablock->setWavesScale(this->shaderWavesScale->getReal());

                    this->setReflectionTextureName(this->reflectionTextureName->getListSelectedValue());
                }

                // Example json material usage:
                /*Ogre::HlmsDatablock* datablock = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getHlmsManager()->getDatablock("OceanDefaultMaterial");
                if (nullptr != datablock)
                {
                    this->ocean->setDatablock(datablock);
                }*/

                this->ocean->setStatic(false);
                this->gameObjectPtr->setDynamic(true);
                this->gameObjectPtr->getSceneNode()->attachObject(this->ocean);

                this->gameObjectPtr->init(this->ocean);

                this->ocean->update(0.0f);
                // Register after the component has been created
                AppStateManager::getSingletonPtr()->getGameObjectController()->registerGameObject(gameObjectPtr);

                WorkspaceBaseComponent* workspaceBaseComponent = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getPrimaryWorkspaceComponent();
                if (nullptr != workspaceBaseComponent)
                {
                    workspaceBaseComponent->setUseOcean(true, this);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::createOcean");

            // A new ocean has no shore map. While the scene is still loading only with Terra (cheap, physics may not exist yet),
            // the complete bake follows with EventDataSceneParsed.
            this->bakeShoreMap(this->shoreBakePending);
        }
    }

    void OceanComponent::setReflectionTextureNames(void)
    {
        if (nullptr == this->reflectionTextureName)
        {
            return;
        }

        const Ogre::String prevSelected = this->reflectionTextureName->getListSelectedValue();

        std::vector<Ogre::String> compatibleSkyNames;
        compatibleSkyNames.reserve(64u);
        compatibleSkyNames.emplace_back("");

        try
        {
            if (Ogre::ResourceGroupManager::getSingleton().resourceGroupExists("Skies"))
            {
                Ogre::StringVectorPtr skyNames = Ogre::ResourceGroupManager::getSingleton().findResourceNames("Skies", "*.dds");
                if (false == skyNames.isNull())
                {
                    for (auto it = skyNames->cbegin(); it != skyNames->cend(); ++it)
                    {
                        compatibleSkyNames.emplace_back(*it);
                    }
                }
            }
        }
        catch (const Ogre::Exception& e)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[OceanComponent] setReflectionTextureNames exception: " + e.getFullDescription());
        }

        this->reflectionTextureName->getList().clear();
        this->reflectionTextureName->setValue(compatibleSkyNames);

        // Keep selection (even if it is not currently present in the list)
        this->reflectionTextureName->setListSelectedValue(prevSelected);

        boost::shared_ptr<NOWA::EventDataResourceCreated> eventDataResourceCreated(new NOWA::EventDataResourceCreated());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataResourceCreated);
    }

    void OceanComponent::setReflectionTextureName(const Ogre::String& textureName)
    {
        if (nullptr != this->reflectionTextureName)
        {
            this->reflectionTextureName->setListSelectedValue(textureName);
        }

        // Apply to HLMS (global)
        this->setEnvTexture(textureName);
    }

    void OceanComponent::setEnvTexture(const Ogre::String& envTextureName)
    {
        const Ogre::String textureName = envTextureName;
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, textureName]()
        {
            Ogre::Root* rootLocal = Ogre::Root::getSingletonPtr();
            if (nullptr == rootLocal)
            {
                return;
            }

            auto* hlmsOcean = static_cast<Ogre::HlmsOcean*>(Ogre::Root::getSingletonPtr()->getHlmsManager()->getHlms(Ogre::HLMS_USER1));

            if (hlmsOcean)
            {
                // This will internally call flushRenderables()
                hlmsOcean->setDatablockEnvReflection(this->datablock, textureName);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setEnvTexture");
    }

    Ogre::String OceanComponent::getReflectionTextureName(void) const
    {
        if (nullptr != this->reflectionTextureName)
        {
            return this->reflectionTextureName->getListSelectedValue();
        }
        return "";
    }

    void OceanComponent::actualizeShading(void)
    {
        auto* hlmsOcean = static_cast<Ogre::HlmsOcean*>(Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_USER1));

        hlmsOcean->setAmbientLightMode(this->mapPbsLightModeToOceanMapMode(NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->getAmbientLightMode()));
        hlmsOcean->setShadowSettings(this->mapPbsShadowSettingsToOceanShadowSettings(NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->getShadowQuality()));
    }

    void OceanComponent::destroyOcean(void)
    {
        if (nullptr == this->ocean)
        {
            return;
        }

        Ogre::Ocean* ocean = this->ocean;
        GameObjectPtr gameObjectPtr = this->gameObjectPtr;
        Ogre::HlmsDatablock* datablock = this->datablock;

        WorkspaceModule* workspaceModule = AppStateManager::getSingletonPtr()->getWorkspaceModule();
        WorkspaceBaseComponent* workspaceBaseComponent = nullptr;
        if (nullptr != workspaceModule)
        {
            workspaceBaseComponent = workspaceModule->getPrimaryWorkspaceComponent();
        }

        AppStateManager* appState = AppStateManager::getSingletonPtr();

        // Clear pointers on *this* immediately
        this->ocean = nullptr;
        this->datablock = nullptr;

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(
            [ocean, gameObjectPtr, workspaceBaseComponent, appState, datablock]() mutable
            {
                if (nullptr != workspaceBaseComponent)
                {
                    if (nullptr != appState && false == appState->bShutdown)
                    {
                        workspaceBaseComponent->setUseOcean(false, nullptr);
                    }
                }

                if (nullptr != ocean)
                {
                    if (true == ocean->isAttached())
                    {
                        Ogre::SceneNode* parentNode = ocean->getParentSceneNode();
                        if (nullptr != parentNode)
                        {
                            parentNode->detachObject(ocean);
                        }
                    }
                    else if (nullptr != gameObjectPtr && nullptr != gameObjectPtr->getSceneNode())
                    {
                        gameObjectPtr->getSceneNode()->detachObject(ocean);
                    }

                    delete ocean;
                    ocean = nullptr;
                }

                if (nullptr != gameObjectPtr)
                {
                    gameObjectPtr->nullMovableObject();
                }

                if (nullptr != gameObjectPtr && nullptr != gameObjectPtr->sceneManager && nullptr != gameObjectPtr->boundingBoxDraw)
                {
                    gameObjectPtr->sceneManager->destroyWireAabb(gameObjectPtr->boundingBoxDraw);
                    gameObjectPtr->boundingBoxDraw = nullptr;
                }

                if (nullptr != datablock)
                {
                    Ogre::Hlms* hlms = Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_USER1);
                    if (nullptr != hlms)
                    {
                        Ogre::HlmsDatablock* db = hlms->getDatablock(datablock->getName());
                        if (nullptr != db)
                        {
                            auto linkedRenderables = db->getLinkedRenderables();
                            if (true == linkedRenderables.empty())
                            {
                                db->getCreator()->destroyDatablock(db->getName());
                            }
                        }
                    }
                    datablock = nullptr;
                }
            },
            "OceanComponent::destroyOcean");
    }

    void OceanComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (OceanComponent::AttrCameraId() == attribute->getName())
        {
            this->setCameraId(attribute->getULong());
        }
        else if (OceanComponent::AttrDeepColour() == attribute->getName())
        {
            this->setDeepColour(attribute->getVector3());
        }
        else if (OceanComponent::AttrShallowColour() == attribute->getName())
        {
            this->setShallowColour(attribute->getVector3());
        }
        else if (OceanComponent::AttrBrdf() == attribute->getName())
        {
            this->setBrdf(attribute->getListSelectedValue());
        }
        else if (OceanComponent::AttrReflectionTexture() == attribute->getName())
        {
            this->setReflectionTextureName(attribute->getListSelectedValue());
        }
        else if (OceanComponent::AttrShaderWavesScale() == attribute->getName())
        {
            this->setShaderWavesScale(attribute->getReal());
        }
        else if (OceanComponent::AttrWavesIntensity() == attribute->getName())
        {
            this->setWavesIntensity(attribute->getReal());
        }
        else if (OceanComponent::AttrOceanWavesScale() == attribute->getName())
        {
            this->setOceanWavesScale(attribute->getReal());
        }
        else if (OceanComponent::AttrWaveTimeScale() == attribute->getName())
        {
            this->setWaveTimeScale(attribute->getReal());
        }
        else if (OceanComponent::AttrWaveFrequencyScale() == attribute->getName())
        {
            this->setWaveFrequencyScale(attribute->getReal());
        }
        else if (OceanComponent::AttrWaveChaos() == attribute->getName())
        {
            this->setWaveChaos(attribute->getReal());
        }
        else if (OceanComponent::AttrUseSkirts() == attribute->getName())
        {
            this->setUseSkirts(attribute->getBool());
            // Skirts change the geometry, so the ocean must be rebuilt
            this->destroyOcean();
            this->createOcean();
        }
        else if (OceanComponent::AttrOceanSize() == attribute->getName())
        {
            this->setOceanSize(attribute->getVector2());
            this->destroyOcean();
            this->createOcean();
        }
        else if (OceanComponent::AttrOceanCenter() == attribute->getName())
        {
            this->setOceanCenter(attribute->getVector3());
            this->destroyOcean();
            this->createOcean();
        }
        else if (AttrReflectionStrength() == attribute->getName())
        {
            setReflectionStrength(attribute->getReal());
        }
        else if (AttrBaseRoughness() == attribute->getName())
        {
            setBaseRoughness(attribute->getReal());
        }
        else if (AttrFoamRoughness() == attribute->getName())
        {
            setFoamRoughness(attribute->getReal());
        }
        else if (AttrAmbientReduction() == attribute->getName())
        {
            setAmbientReduction(attribute->getReal());
        }
        else if (AttrDiffuseScale() == attribute->getName())
        {
            setDiffuseScale(attribute->getReal());
        }
        else if (AttrFoamIntensity() == attribute->getName())
        {
            setFoamIntensity(attribute->getReal());
        }
        else if (OceanComponent::AttrShoreWaves() == attribute->getName())
        {
            this->setShoreWaves(attribute->getBool());
        }
        else if (OceanComponent::AttrShoreTexelSize() == attribute->getName())
        {
            this->setShoreTexelSize(attribute->getReal());
        }
        else if (OceanComponent::AttrShoreMaxDepth() == attribute->getName())
        {
            this->setShoreMaxDepth(attribute->getReal());
        }
        else if (OceanComponent::AttrShoreMaxDistance() == attribute->getName())
        {
            this->setShoreMaxDistance(attribute->getReal());
        }
        else if (OceanComponent::AttrSurfWaveLength() == attribute->getName())
        {
            this->setSurfWaveLength(attribute->getReal());
        }
        else if (OceanComponent::AttrSurfSpeed() == attribute->getName())
        {
            this->setSurfSpeed(attribute->getReal());
        }
        else if (OceanComponent::AttrSurfHeight() == attribute->getName())
        {
            this->setSurfHeight(attribute->getReal());
        }
        else if (OceanComponent::AttrShoreWaveDamping() == attribute->getName())
        {
            this->setShoreWaveDamping(attribute->getReal());
        }
        else if (OceanComponent::AttrShoreFoamIntensity() == attribute->getName())
        {
            this->setShoreFoamIntensity(attribute->getReal());
        }
        else if (OceanComponent::AttrShoreFoamWidth() == attribute->getName())
        {
            this->setShoreFoamWidth(attribute->getReal());
        }
        else if (OceanComponent::AttrShallowTint() == attribute->getName())
        {
            this->setShallowTint(attribute->getReal());
        }
        else if (OceanComponent::AttrShoreCategories() == attribute->getName())
        {
            this->setShoreCategories(attribute->getString());
        }
        else if (OceanComponent::AttrUnderwaterCheckOffset() == attribute->getName())
        {
            this->setUnderwaterCheckOffset(attribute->getVector3());
        }
        else if (OceanComponent::AttrUnderwaterTargetId() == attribute->getName())
        {
            this->setUnderwaterTargetId(attribute->getULong());
        }
    }

    bool OceanComponent::executeAction(const Ogre::String& actionId, NOWA::Variant* attribute)
    {
        if ("OceanComponent.BakeShoreMap" == actionId)
        {
            this->bakeShoreMap(false);
            return true;
        }

        return false;
    }

    void OceanComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CameraId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->cameraId->getULong())));
        propertiesXML->append_node(propertyXML);

        // DeepColour
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DeepColour"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->deepColour->getVector3())));
        propertiesXML->append_node(propertyXML);

        // ShallowColour
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShallowColour"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shallowColour->getVector3())));
        propertiesXML->append_node(propertyXML);

        // Brdf
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Brdf"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->brdf->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        // ReflectionTextureName
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ReflectionTextureName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->reflectionTextureName->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        // ShaderWavesScale
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShaderWavesScale"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shaderWavesScale->getReal())));
        propertiesXML->append_node(propertyXML);

        // WavesIntensity
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WavesIntensity"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wavesIntensity->getReal())));
        propertiesXML->append_node(propertyXML);

        // OceanWavesScale
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OceanWavesScale"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->oceanWavesScale->getReal())));
        propertiesXML->append_node(propertyXML);

        // UseSkirts
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseSkirts"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useSkirts->getBool())));
        propertiesXML->append_node(propertyXML);

        // WaveTimeScale
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WaveTimeScale"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waveTimeScale->getReal())));
        propertiesXML->append_node(propertyXML);

        // WaveFrequencyScale
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WaveFrequencyScale"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waveFrequencyScale->getReal())));
        propertiesXML->append_node(propertyXML);

        // WaveChaos
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WaveChaos"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waveChaos->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Size"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->oceanSize->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Center"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->oceanCenter->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ReflectionStrength"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->reflectionStrength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BaseRoughness"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->baseRoughness->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FoamRoughness"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->foamRoughness->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AmbientReduction"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->ambientReduction->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DiffuseScale"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->diffuseScale->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FoamIntensity"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->foamIntensity->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShoreWaves"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shoreWaves->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShoreTexelSize"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shoreTexelSize->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShoreMaxDepth"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shoreMaxDepth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShoreMaxDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shoreMaxDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SurfWaveLength"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfWaveLength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SurfSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SurfHeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShoreWaveDamping"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shoreWaveDamping->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShoreFoamIntensity"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shoreFoamIntensity->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShoreFoamWidth"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shoreFoamWidth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShallowTint"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shallowTint->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShoreCategories"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shoreCategories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UnderwaterCheckOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->underwaterCheckOffset->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UnderwaterTargetId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->underwaterTargetId->getULong())));
        propertiesXML->append_node(propertyXML);
    }

    /*void OceanComponent::setActivated(bool activated)
    {
        if (nullptr != this->light)
        {
            this->light->setVisible(activated);
        }
    }*/

    void OceanComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);

        WorkspaceBaseComponent* workspaceBaseComponent = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getPrimaryWorkspaceComponent();
        if (nullptr != workspaceBaseComponent && false == AppStateManager::getSingletonPtr()->bShutdown)
        {
            workspaceBaseComponent->setUseTerra(false);
        }

        this->gameObjectPtr->getAttribute(GameObject::AttrUseReflection())->setVisible(true);
        this->gameObjectPtr->getAttribute(GameObject::AttrMeshName())->setVisible(true);
        this->gameObjectPtr->getAttribute(GameObject::AttrScale())->setVisible(true);

        this->gameObjectPtr->getAttribute(GameObject::AttrDynamic())->setVisible(true);
    }

    Ogre::String OceanComponent::getClassName(void) const
    {
        return "OceanComponent";
    }

    Ogre::String OceanComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    Ogre::String OceanComponent::mapOceanBrdfToString(Ogre::OceanBrdf::OceanBrdf brdf)
    {
        // Detect flags & base BRDF (mask is defined in OceanBrdf enum)
        const uint32_t flags = static_cast<uint32_t>(brdf);
        const uint32_t base = flags & Ogre::OceanBrdf::BRDF_MASK;

        const bool uncorrelated = (flags & Ogre::OceanBrdf::FLAG_UNCORRELATED) != 0u;
        const bool sepDiffuse = (flags & Ogre::OceanBrdf::FLAG_SPERATE_DIFFUSE_FRESNEL) != 0u;

        // Prefer the combined/flagged names first
        if (base == Ogre::OceanBrdf::Default && uncorrelated)
        {
            return "DefaultUncorrelated";
        }
        if (base == Ogre::OceanBrdf::Default && sepDiffuse)
        {
            return "DefaultSeparateDiffuseFresnel";
        }
        if (base == Ogre::OceanBrdf::CookTorrance && sepDiffuse)
        {
            return "CookTorranceSeparateDiffuseFresnel";
        }
        if (base == Ogre::OceanBrdf::BlinnPhong && sepDiffuse)
        {
            return "BlinnPhongSeparateDiffuseFresnel";
        }

        // Base names
        if (base == Ogre::OceanBrdf::CookTorrance)
        {
            return "CookTorrance";
        }
        if (base == Ogre::OceanBrdf::BlinnPhong)
        {
            return "BlinnPhong";
        }

        return "Default";
    }

    Ogre::OceanBrdf::OceanBrdf OceanComponent::mapStringToOceanBrdf(const Ogre::String& strBrdf)
    {
        uint32_t brdf = Ogre::OceanBrdf::Default;

        if ("CookTorrance" == strBrdf)
        {
            brdf = Ogre::OceanBrdf::CookTorrance;
        }
        else if ("BlinnPhong" == strBrdf)
        {
            brdf = Ogre::OceanBrdf::BlinnPhong;
        }
        else if ("DefaultUncorrelated" == strBrdf)
        {
            brdf = Ogre::OceanBrdf::Default | Ogre::OceanBrdf::FLAG_UNCORRELATED;
        }
        else if ("DefaultSeparateDiffuseFresnel" == strBrdf)
        {
            brdf = Ogre::OceanBrdf::Default | Ogre::OceanBrdf::FLAG_SPERATE_DIFFUSE_FRESNEL;
        }
        else if ("CookTorranceSeparateDiffuseFresnel" == strBrdf)
        {
            brdf = Ogre::OceanBrdf::CookTorrance | Ogre::OceanBrdf::FLAG_SPERATE_DIFFUSE_FRESNEL;
        }
        else if ("BlinnPhongSeparateDiffuseFresnel" == strBrdf)
        {
            brdf = Ogre::OceanBrdf::BlinnPhong | Ogre::OceanBrdf::FLAG_SPERATE_DIFFUSE_FRESNEL;
        }

        return static_cast<Ogre::OceanBrdf::OceanBrdf>(brdf);
    }

    Ogre::HlmsOcean::AmbientLightMode OceanComponent::mapPbsLightModeToOceanMapMode(Ogre::HlmsPbs::AmbientLightMode pbsMode)
    {
        using P = Ogre::HlmsPbs;
        using O = Ogre::HlmsOcean;

        switch (pbsMode)
        {
        case P::AmbientAutoNormal:
            return O::AmbientAuto;
        case P::AmbientFixed:
            return O::AmbientFixed;
        case P::AmbientHemisphereNormal:
            return O::AmbientHemisphere;

            // Ocean doesn't support spherical harmonics.
            // Best fallback is Auto (it will pick Fixed vs Hemisphere based on upper/lower,
            // and disable if both are black).
        case P::AmbientSh:
        case P::AmbientShMonochrome:
            return O::AmbientFixed;
        case P::AmbientNone:
            return O::AmbientNone;

        default:
            return O::AmbientAuto;
        }
    }

    Ogre::HlmsOcean::ShadowFilter OceanComponent::mapPbsShadowSettingsToOceanShadowSettings(Ogre::HlmsPbs::ShadowFilter pbsFilter)
    {
        using P = Ogre::HlmsPbs;
        using O = Ogre::HlmsOcean;

        switch (pbsFilter)
        {
        case P::PCF_2x2:
            return O::PCF_2x2;
        case P::PCF_3x3:
            return O::PCF_3x3;
        case P::PCF_4x4:
            return O::PCF_4x4;

            // Ocean doesn't support 5x5 / 6x6; clamp to best available
        case P::PCF_5x5:
        case P::PCF_6x6:
            return O::PCF_4x4;

            // Ocean doesn't support ESM; fall back to highest PCF quality
        case P::ExponentialShadowMaps:
            return O::PCF_4x4;
        default:
            return O::PCF_3x3;
        }
    }

    void OceanComponent::setCameraId(unsigned long cameraId)
    {
        this->cameraId->setValue(cameraId);

        this->destroyOcean();
        this->createOcean();
    }

    void OceanComponent::setDeepColour(const Ogre::Vector3& deepColour)
    {
        this->deepColour->setValue(deepColour);

        if (nullptr != this->datablock)
        {
            const Ogre::Vector3 c = deepColour;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, c]()
            {
                if (nullptr != this->datablock)
                {
                    static_cast<Ogre::HlmsOceanDatablock*>(this->datablock)->setDeepColour(c);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setDeepColour");
        }
    }

    Ogre::Vector3 OceanComponent::getDeepColour(void) const
    {
        return this->deepColour->getVector3();
    }

    void OceanComponent::setShallowColour(const Ogre::Vector3& shallowColour)
    {
        this->shallowColour->setValue(shallowColour);

        if (nullptr != this->datablock)
        {
            const Ogre::Vector3 c = shallowColour;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, c]()
            {
                if (nullptr != this->datablock)
                {
                    static_cast<Ogre::HlmsOceanDatablock*>(this->datablock)->setShallowColour(c);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setShallowColour");
        }
    }

    Ogre::Vector3 OceanComponent::getShallowColour(void) const
    {
        return this->shallowColour->getVector3();
    }

    void OceanComponent::setBrdf(const Ogre::String& brdfStr)
    {
        // Keep Variant in sync
        if (this->brdf)
        {
            this->brdf->setListSelectedValue(brdfStr);
        }

        if (!this->datablock)
        {
            return;
        }

        const Ogre::OceanBrdf::OceanBrdf brdfFlags = this->mapStringToOceanBrdf(brdfStr);

        // Apply on render thread (match your macro name/signature)
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, brdfFlags]()
        {
            auto* oceanDb = static_cast<Ogre::HlmsOceanDatablock*>(this->datablock);
            if (oceanDb)
            {
                oceanDb->setBrdf(brdfFlags);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "OceanComponent::setBrdf");
    }

    Ogre::String OceanComponent::getBrdf(void) const
    {
        if (this->brdf)
        {
            return this->brdf->getListSelectedValue();
        }
        return "Default";
    }

    void OceanComponent::setShaderWavesScale(Ogre::Real wavesScale)
    {
        if (wavesScale < Ogre::Real(0.0f))
        {
            wavesScale = Ogre::Real(0.0f);
        }

        this->shaderWavesScale->setValue(wavesScale);

        if (nullptr != this->datablock)
        {
            const Ogre::Real s = wavesScale;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, s]()
            {
                if (nullptr != this->datablock)
                {
                    static_cast<Ogre::HlmsOceanDatablock*>(this->datablock)->setWavesScale(s);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setShaderWavesScale");
        }
    }

    Ogre::Real OceanComponent::getShaderWavesScale(void) const
    {
        return this->shaderWavesScale->getReal();
    }

    void OceanComponent::setWavesIntensity(Ogre::Real intensity)
    {
        if (intensity < Ogre::Real(0.0f))
        {
            intensity = Ogre::Real(0.0f);
        }

        this->wavesIntensity->setValue(intensity);

        if (nullptr != this->ocean)
        {
            const Ogre::Real s = intensity;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, s]()
            {
                if (nullptr != this->ocean)
                {
                    this->ocean->setWavesIntensity(s);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setWavesIntensity");
        }
    }

    Ogre::Real OceanComponent::getWavesIntensity(void) const
    {
        return this->wavesIntensity->getReal();
    }

    void OceanComponent::setOceanWavesScale(Ogre::Real wavesScale)
    {
        if (wavesScale < Ogre::Real(0.0f))
        {
            wavesScale = Ogre::Real(0.0f);
        }

        this->oceanWavesScale->setValue(wavesScale);

        if (nullptr != this->ocean)
        {
            const Ogre::Real s = wavesScale;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, s]()
            {
                if (nullptr != this->ocean)
                {
                    this->ocean->setWavesScale(s);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setOceanWavesScale");
        }
    }

    Ogre::Real OceanComponent::getOceanWavesScale(void) const
    {
        return this->oceanWavesScale->getReal();
    }

    void OceanComponent::setUseSkirts(bool useSkirts)
    {
        this->useSkirts->setValue(useSkirts);

        // Needs rebuild to change geometry, handled by caller (actualizeValue)
        if (nullptr != this->ocean)
        {
            const bool s = useSkirts;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, s]()
            {
                if (nullptr != this->ocean)
                {
                    this->ocean->setUseSkirts(s);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setUseSkirts");
        }
    }

    bool OceanComponent::getUseSkirts(void) const
    {
        return this->useSkirts->getBool();
    }

    void OceanComponent::setWaveTimeScale(Ogre::Real timeScale)
    {
        if (timeScale < Ogre::Real(0.0f))
        {
            timeScale = Ogre::Real(0.0f);
        }

        this->waveTimeScale->setValue(timeScale);

        if (nullptr != this->ocean)
        {
            const Ogre::Real s = timeScale;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, s]()
            {
                if (nullptr != this->ocean)
                {
                    this->ocean->setWaveTimeScale(s);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setWaveTimeScale");
        }
    }

    Ogre::Real OceanComponent::getWaveTimeScale(void) const
    {
        return this->waveTimeScale->getReal();
    }

    void OceanComponent::setWaveFrequencyScale(Ogre::Real freqScale)
    {
        if (freqScale < Ogre::Real(0.0f))
        {
            freqScale = Ogre::Real(0.0f);
        }

        this->waveFrequencyScale->setValue(freqScale);

        if (nullptr != this->ocean)
        {
            const Ogre::Real s = freqScale;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, s]()
            {
                if (nullptr != this->ocean)
                {
                    this->ocean->setWaveFrequencyScale(s);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setWaveFrequencyScale");
        }
    }

    Ogre::Real OceanComponent::getWaveFrequencyScale(void) const
    {
        return this->waveFrequencyScale->getReal();
    }

    void OceanComponent::setWaveChaos(Ogre::Real chaos)
    {
        if (chaos < Ogre::Real(0.0f))
        {
            chaos = Ogre::Real(0.0f);
        }

        this->waveChaos->setValue(chaos);

        if (nullptr != this->ocean)
        {
            const Ogre::Real s = chaos;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, s]()
            {
                if (nullptr != this->ocean)
                {
                    this->ocean->setWaveChaos(s);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setWaveChaos");
        }
    }

    Ogre::Real OceanComponent::getWaveChaos(void) const
    {
        return this->waveChaos->getReal();
    }

    void OceanComponent::setOceanSize(const Ogre::Vector2& size)
    {
        this->oceanSize->setValue(size);
    }

    Ogre::Vector2 OceanComponent::getOceanSize(void) const
    {
        return this->oceanSize->getVector2();
    }

    void OceanComponent::setOceanCenter(const Ogre::Vector3& center)
    {
        this->oceanCenter->setValue(center);
    }

    Ogre::Vector3 OceanComponent::getOceanCenter(void) const
    {
        return this->oceanCenter->getVector3();
    }

    void OceanComponent::setReflectionStrength(Ogre::Real strength)
    {
        this->reflectionStrength->setValue(strength);

        if (nullptr != this->datablock)
        {
            const Ogre::Real s = strength;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, s]()
            {
                if (nullptr != this->datablock)
                {
                    static_cast<Ogre::HlmsOceanDatablock*>(this->datablock)->setReflectionStrength(s);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setReflectionStrength");
        }
    }

    Ogre::Real OceanComponent::getReflectionStrength(void) const
    {
        return this->reflectionStrength->getReal();
    }

    void OceanComponent::setBaseRoughness(Ogre::Real roughness)
    {
        this->baseRoughness->setValue(roughness);

        if (nullptr != this->datablock)
        {
            const Ogre::Real r = roughness;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, r]()
            {
                if (nullptr != this->datablock)
                {
                    static_cast<Ogre::HlmsOceanDatablock*>(this->datablock)->setBaseRoughness(r);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setBaseRoughness");
        }
    }

    Ogre::Real OceanComponent::getBaseRoughness(void) const
    {
        return this->baseRoughness->getReal();
    }

    void OceanComponent::setFoamRoughness(Ogre::Real roughness)
    {
        this->foamRoughness->setValue(roughness);

        if (nullptr != this->datablock)
        {
            const Ogre::Real r = roughness;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, r]()
            {
                if (nullptr != this->datablock)
                {
                    static_cast<Ogre::HlmsOceanDatablock*>(this->datablock)->setFoamRoughness(r);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setFoamRoughness");
        }
    }

    Ogre::Real OceanComponent::getFoamRoughness(void) const
    {
        return this->foamRoughness->getReal();
    }

    void OceanComponent::setAmbientReduction(Ogre::Real reduction)
    {
        this->ambientReduction->setValue(reduction);

        if (nullptr != this->datablock)
        {
            const Ogre::Real r = reduction;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, r]()
            {
                if (nullptr != this->datablock)
                {
                    static_cast<Ogre::HlmsOceanDatablock*>(this->datablock)->setAmbientReduction(r);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setAmbientReduction");
        }
    }

    Ogre::Real OceanComponent::getAmbientReduction(void) const
    {
        return this->ambientReduction->getReal();
    }

    void OceanComponent::setDiffuseScale(Ogre::Real scale)
    {
        this->diffuseScale->setValue(scale);

        if (nullptr != this->datablock)
        {
            const Ogre::Real s = scale;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, s]()
            {
                if (nullptr != this->datablock)
                {
                    static_cast<Ogre::HlmsOceanDatablock*>(this->datablock)->setDiffuseScale(s);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setDiffuseScale");
        }
    }

    Ogre::Real OceanComponent::getDiffuseScale(void) const
    {
        return this->diffuseScale->getReal();
    }

    void OceanComponent::setFoamIntensity(Ogre::Real intensity)
    {
        this->foamIntensity->setValue(intensity);

        if (nullptr != this->datablock)
        {
            const Ogre::Real i = intensity;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, i]()
            {
                if (nullptr != this->datablock)
                {
                    static_cast<Ogre::HlmsOceanDatablock*>(this->datablock)->setFoamIntensity(i);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setFoamIntensity");
        }
    }

    Ogre::Real OceanComponent::getFoamIntensity(void) const
    {
        return this->foamIntensity->getReal();
    }

    unsigned int OceanComponent::geCameraId(void) const
    {
        return this->cameraId->getULong();
    }

    Ogre::Ocean* OceanComponent::getOcean(void) const
    {
        return this->ocean;
    }

    Ogre::HlmsOceanDatablock* OceanComponent::getDatablock(void) const
    {
        return this->datablock;
    }

    bool OceanComponent::isCameraUnderwater(void) const
    {
        // A target game object decides instead of the camera (see setUnderwaterTargetId)
        if (0 != this->underwaterTargetId->getULong())
        {
            return this->targetUnderwater.load();
        }
        if (nullptr != this->ocean)
        {
            return this->ocean->isUnderwater();
        }
        return false;
    }

    bool OceanComponent::isUnderWater(const Ogre::Vector3& position) const
    {
        if (nullptr != this->ocean)
        {
            return this->ocean->isUnderwater(position);
        }
        return false;
    }

    bool OceanComponent::isUnderWater(GameObject* gameObject)
    {
        if (nullptr != this->ocean && nullptr != gameObject)
        {
            return this->ocean->isUnderwater(gameObject->getPosition());
        }
        return false;
    }

    // ==================== Shore waves / foam ====================

    void OceanComponent::setShoreWaves(bool shoreWaves)
    {
        this->shoreWaves->setValue(shoreWaves);

        if (nullptr != this->datablock)
        {
            // Double sided only with shore waves (overhanging surf crests), see createOcean
            GraphicsModule::RenderCommand renderCommand = [this, shoreWaves]()
            {
                if (nullptr != this->datablock)
                {
                    Ogre::HlmsMacroblock macroblock = *this->datablock->getMacroblock();
                    macroblock.mCullMode = true == shoreWaves ? Ogre::CULL_NONE : Ogre::CULL_CLOCKWISE;
                    this->datablock->setMacroblock(macroblock);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::setShoreWaves");
        }

        this->bakeShoreMap(false);
    }

    bool OceanComponent::getShoreWaves(void) const
    {
        return this->shoreWaves->getBool();
    }

    void OceanComponent::setShoreTexelSize(Ogre::Real texelSize)
    {
        this->shoreTexelSize->setValue(Ogre::Math::Clamp(texelSize, 0.05f, 10.0f));
        this->bakeShoreMap(false);
    }

    Ogre::Real OceanComponent::getShoreTexelSize(void) const
    {
        return this->shoreTexelSize->getReal();
    }

    void OceanComponent::setShoreMaxDepth(Ogre::Real maxDepth)
    {
        this->shoreMaxDepth->setValue(Ogre::Math::Clamp(maxDepth, 0.1f, 100.0f));
        // Depth is stored normalized by the max depth in the map
        this->bakeShoreMap(false);
    }

    Ogre::Real OceanComponent::getShoreMaxDepth(void) const
    {
        return this->shoreMaxDepth->getReal();
    }

    void OceanComponent::setShoreMaxDistance(Ogre::Real maxDistance)
    {
        this->shoreMaxDistance->setValue(Ogre::Math::Clamp(maxDistance, 1.0f, 500.0f));
        // Distance is stored normalized by the max distance in the map
        this->bakeShoreMap(false);
    }

    Ogre::Real OceanComponent::getShoreMaxDistance(void) const
    {
        return this->shoreMaxDistance->getReal();
    }

    void OceanComponent::setSurfWaveLength(Ogre::Real waveLength)
    {
        this->surfWaveLength->setValue(Ogre::Math::Clamp(waveLength, 0.5f, 100.0f));
        this->applyShoreParams();
    }

    Ogre::Real OceanComponent::getSurfWaveLength(void) const
    {
        return this->surfWaveLength->getReal();
    }

    void OceanComponent::setSurfSpeed(Ogre::Real speed)
    {
        this->surfSpeed->setValue(Ogre::Math::Clamp(speed, 0.0f, 20.0f));
        this->applyShoreParams();
    }

    Ogre::Real OceanComponent::getSurfSpeed(void) const
    {
        return this->surfSpeed->getReal();
    }

    void OceanComponent::setSurfHeight(Ogre::Real height)
    {
        this->surfHeight->setValue(Ogre::Math::Clamp(height, 0.0f, 5.0f));
        this->applyShoreParams();
    }

    Ogre::Real OceanComponent::getSurfHeight(void) const
    {
        return this->surfHeight->getReal();
    }

    void OceanComponent::setShoreWaveDamping(Ogre::Real damping)
    {
        this->shoreWaveDamping->setValue(Ogre::Math::Clamp(damping, 0.0f, 1.0f));
        this->applyShoreParams();
    }

    Ogre::Real OceanComponent::getShoreWaveDamping(void) const
    {
        return this->shoreWaveDamping->getReal();
    }

    void OceanComponent::setShoreFoamIntensity(Ogre::Real intensity)
    {
        this->shoreFoamIntensity->setValue(Ogre::Math::Clamp(intensity, 0.0f, 1.0f));
        this->applyShoreParams();
    }

    Ogre::Real OceanComponent::getShoreFoamIntensity(void) const
    {
        return this->shoreFoamIntensity->getReal();
    }

    void OceanComponent::setShoreFoamWidth(Ogre::Real width)
    {
        this->shoreFoamWidth->setValue(Ogre::Math::Clamp(width, 0.0f, 20.0f));
        this->applyShoreParams();
    }

    Ogre::Real OceanComponent::getShoreFoamWidth(void) const
    {
        return this->shoreFoamWidth->getReal();
    }

    void OceanComponent::setShallowTint(Ogre::Real tint)
    {
        this->shallowTint->setValue(Ogre::Math::Clamp(tint, 0.0f, 1.0f));
        this->applyShoreParams();
    }

    Ogre::Real OceanComponent::getShallowTint(void) const
    {
        return this->shallowTint->getReal();
    }

    void OceanComponent::setShoreCategories(const Ogre::String& categories)
    {
        this->shoreCategories->setValue(categories);
        this->bakeShoreMap(false);
    }

    Ogre::String OceanComponent::getShoreCategories(void) const
    {
        return this->shoreCategories->getString();
    }

    void OceanComponent::setUnderwaterCheckOffset(const Ogre::Vector3& offset)
    {
        this->underwaterCheckOffset->setValue(offset);
        if (nullptr != this->ocean)
        {
            // Read by Ocean::update on the render thread
            Ogre::Ocean* ocean = this->ocean;
            NOWA::GraphicsModule::RenderCommand renderCommand = [ocean, offset]()
            {
                ocean->setUnderwaterCheckOffset(offset);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "OceanComponent::setUnderwaterCheckOffset");
        }
    }

    Ogre::Vector3 OceanComponent::getUnderwaterCheckOffset(void) const
    {
        return this->underwaterCheckOffset->getVector3();
    }

    void OceanComponent::setUnderwaterTargetId(unsigned long targetId)
    {
        this->underwaterTargetId->setValue(targetId);
        if (0 == targetId)
        {
            this->targetUnderwater.store(false);
        }
    }

    unsigned long OceanComponent::getUnderwaterTargetId(void) const
    {
        return this->underwaterTargetId->getULong();
    }

    void OceanComponent::updateTargetUnderwater(void)
    {
        const unsigned long targetId = this->underwaterTargetId->getULong();
        if (0 == targetId || nullptr == this->ocean)
        {
            this->targetUnderwater.store(false);
            return;
        }

        GameObjectPtr targetGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(targetId);
        if (nullptr == targetGameObjectPtr)
        {
            this->targetUnderwater.store(false);
            return;
        }

        // Same small hysteresis as Ocean::update for the camera, so the effect does not flicker at the waterline. The ocean rect and its
        // base height are only set when the ocean is created, so reading them here on the logic thread is fine.
        const Ogre::Real hysteresis = 0.05f;
        const Ogre::Vector3 checkPos = targetGameObjectPtr->getPosition() + this->underwaterCheckOffset->getVector3();
        if (false == this->targetUnderwater.load())
        {
            this->targetUnderwater.store(this->ocean->isUnderwater(checkPos + Ogre::Vector3(0.0f, hysteresis, 0.0f)));
        }
        else
        {
            this->targetUnderwater.store(this->ocean->isUnderwater(checkPos - Ogre::Vector3(0.0f, hysteresis, 0.0f)));
        }
    }

    void OceanComponent::applyShoreParams(void)
    {
        if (nullptr == this->ocean)
        {
            return;
        }

        // See Ocean::m_shoreParams0 / m_shoreParams1
        const Ogre::Vector4 params0(this->surfWaveLength->getReal(), this->surfSpeed->getReal(), this->surfHeight->getReal(), this->shoreWaveDamping->getReal());
        const Ogre::Vector4 params1(this->shoreFoamIntensity->getReal(), this->shoreFoamWidth->getReal(), this->shoreMaxDistance->getReal(), this->shallowTint->getReal());

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, params0, params1]()
        {
            if (nullptr != this->ocean)
            {
                this->ocean->setShoreParams(params0, params1);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::applyShoreParams");
    }

    void OceanComponent::bakeShoreMap(bool onlyIfTerra)
    {
        if (nullptr == this->ocean)
        {
            return;
        }

        if (false == this->shoreWaves->getBool())
        {
            this->shoreBakePending = false;
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                if (nullptr != this->ocean)
                {
                    this->ocean->clearShoreMap();
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::clearShoreMap");
            return;
        }

        // All Terras of the scene (their height map is on the CPU, getHeightAt is cheap)
        std::vector<Ogre::Terra*> terras;
        const auto terraGameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromComponent(TerraComponent::getStaticClassName());
        for (const auto& terraGameObjectPtr : terraGameObjects)
        {
            auto terraCompPtr = NOWA::makeStrongPtr(terraGameObjectPtr->getComponent<TerraComponent>());
            if (nullptr != terraCompPtr && nullptr != terraCompPtr->getTerra())
            {
                terras.push_back(terraCompPtr->getTerra());
            }
        }

        if (true == onlyIfTerra && true == terras.empty())
        {
            // Scene still loading, physics may not exist yet: wait for EventDataSceneParsed
            return;
        }

        const auto startTime = std::chrono::steady_clock::now();

        const Ogre::Vector3 center = this->oceanCenter->getVector3();
        const Ogre::Vector2 size = this->oceanSize->getVector2();
        if (size.x <= 0.0f || size.y <= 0.0f)
        {
            return;
        }

        const Ogre::Vector2 origin(center.x - size.x * 0.5f, center.z - size.y * 0.5f);
        const Ogre::Real surfaceY = center.y;
        const Ogre::Real texelSize = std::max(this->shoreTexelSize->getReal(), 0.05f);
        const Ogre::Real maxDepth = std::max(this->shoreMaxDepth->getReal(), 0.1f);
        const Ogre::Real maxDistance = std::max(this->shoreMaxDistance->getReal(), 1.0f);

        const unsigned int width = static_cast<unsigned int>(Ogre::Math::Clamp(std::ceil(size.x / texelSize), 16.0f, 1024.0f));
        const unsigned int height = static_cast<unsigned int>(Ogre::Math::Clamp(std::ceil(size.y / texelSize), 16.0f, 1024.0f));
        const Ogre::Real dx = size.x / static_cast<Ogre::Real>(width);
        const Ogre::Real dz = size.y / static_cast<Ogre::Real>(height);
        const size_t texelCount = static_cast<size_t>(width) * height;

        // Physics rays only where no Terra is, and not while the scene is still loading
        OgreNewt::World* ogreNewt = nullptr;
        unsigned int categoryIds = 0;
        if (false == onlyIfTerra && nullptr != AppStateManager::getSingletonPtr()->getOgreNewtModule())
        {
            ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();
            categoryIds = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->shoreCategories->getString());
        }

        // Rays start high above the water, so that cliffs and rocks that rise out of the water are hit from above.
        const Ogre::Real rayStartY = surfaceY + 200.0f;
        const Ogre::Real rayEndY = surfaceY - maxDepth - 1.0f;
        const Ogre::Real rayLength = rayStartY - rayEndY;

        // 1) Water depth per texel (<= 0 = land)
        std::vector<float> depths(texelCount, maxDepth * 2.0f);
        size_t landTexels = 0;
        size_t groundTexels = 0;

        for (unsigned int j = 0; j < height; ++j)
        {
            const Ogre::Real z = origin.y + (static_cast<Ogre::Real>(j) + 0.5f) * dz;
            for (unsigned int i = 0; i < width; ++i)
            {
                const Ogre::Real x = origin.x + (static_cast<Ogre::Real>(i) + 0.5f) * dx;

                bool groundFound = false;
                Ogre::Real groundY = -std::numeric_limits<Ogre::Real>::max();

                for (Ogre::Terra* terra : terras)
                {
                    const Ogre::Vector3 terraOrigin = terra->getTerrainOrigin();
                    const Ogre::Vector2 terraSize = terra->getXZDimensions();
                    // Attention: Terra::getHeightAt only checks the upper bounds, a position left/front of the Terra would read outside of the height map
                    if (x < terraOrigin.x || z < terraOrigin.z || x >= terraOrigin.x + terraSize.x || z >= terraOrigin.z + terraSize.y)
                    {
                        continue;
                    }

                    Ogre::Vector3 position(x, groundY, z);
                    if (true == terra->getHeightAt(position))
                    {
                        groundY = std::max(groundY, position.y);
                        groundFound = true;
                    }
                }

                if (false == groundFound && nullptr != ogreNewt)
                {
                    ShoreGroundRaycast ray(categoryIds);
                    ray.go(ogreNewt, Ogre::Vector3(x, rayStartY, z), Ogre::Vector3(x, rayEndY, z), true);
                    OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();
                    if (nullptr != info.mBody)
                    {
                        groundY = rayStartY - info.mDistance * rayLength;
                        groundFound = true;
                    }
                }

                if (true == groundFound)
                {
                    const float depth = static_cast<float>(surfaceY - groundY);
                    depths[static_cast<size_t>(j) * width + i] = depth;
                    ++groundTexels;
                    if (depth <= 0.0f)
                    {
                        ++landTexels;
                    }
                }
            }
        }

        if (0 == landTexels)
        {
            // Open sea, nothing to do for the shader
            this->shoreBakePending = onlyIfTerra;
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
                "[OceanComponent] No shore found below ocean '" + this->gameObjectPtr->getName() + "' (ground texels: " + Ogre::StringConverter::toString(groundTexels) + "), shore map removed.");

            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                if (nullptr != this->ocean)
                {
                    this->ocean->clearShoreMap();
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::clearShoreMap");
            return;
        }

        // 2) Distance to the next land texel in meters (two pass chamfer distance transform, 8 neighbours)
        const float infinity = std::numeric_limits<float>::max() * 0.5f;
        const float costX = static_cast<float>(dx);
        const float costZ = static_cast<float>(dz);
        const float costDiagonal = std::sqrt(costX * costX + costZ * costZ);

        std::vector<float> distances(texelCount, infinity);
        for (size_t k = 0; k < texelCount; ++k)
        {
            if (depths[k] <= 0.0f)
            {
                distances[k] = 0.0f;
            }
        }

        const int w = static_cast<int>(width);
        const int h = static_cast<int>(height);

        // Forward pass: left, upper left, up, upper right
        for (int j = 0; j < h; ++j)
        {
            for (int i = 0; i < w; ++i)
            {
                float& d = distances[static_cast<size_t>(j) * w + i];
                if (i > 0)
                {
                    d = std::min(d, distances[static_cast<size_t>(j) * w + i - 1] + costX);
                }
                if (j > 0)
                {
                    d = std::min(d, distances[static_cast<size_t>(j - 1) * w + i] + costZ);
                    if (i > 0)
                    {
                        d = std::min(d, distances[static_cast<size_t>(j - 1) * w + i - 1] + costDiagonal);
                    }
                    if (i < w - 1)
                    {
                        d = std::min(d, distances[static_cast<size_t>(j - 1) * w + i + 1] + costDiagonal);
                    }
                }
            }
        }

        // Backward pass: right, lower right, down, lower left
        for (int j = h - 1; j >= 0; --j)
        {
            for (int i = w - 1; i >= 0; --i)
            {
                float& d = distances[static_cast<size_t>(j) * w + i];
                if (i < w - 1)
                {
                    d = std::min(d, distances[static_cast<size_t>(j) * w + i + 1] + costX);
                }
                if (j < h - 1)
                {
                    d = std::min(d, distances[static_cast<size_t>(j + 1) * w + i] + costZ);
                    if (i < w - 1)
                    {
                        d = std::min(d, distances[static_cast<size_t>(j + 1) * w + i + 1] + costDiagonal);
                    }
                    if (i > 0)
                    {
                        d = std::min(d, distances[static_cast<size_t>(j + 1) * w + i - 1] + costDiagonal);
                    }
                }
            }
        }

        // 3) RGBA8: R = depth / max depth, G = distance / max distance
        std::vector<Ogre::uint8> pixels(texelCount * 4u, 0u);
        for (size_t k = 0; k < texelCount; ++k)
        {
            const float depth01 = Ogre::Math::Clamp(depths[k] / static_cast<float>(maxDepth), 0.0f, 1.0f);
            const float distance01 = Ogre::Math::Clamp(distances[k] / static_cast<float>(maxDistance), 0.0f, 1.0f);
            pixels[k * 4u + 0u] = static_cast<Ogre::uint8>(depth01 * 255.0f + 0.5f);
            pixels[k * 4u + 1u] = static_cast<Ogre::uint8>(distance01 * 255.0f + 0.5f);
            pixels[k * 4u + 2u] = 0u;
            pixels[k * 4u + 3u] = 255u;
        }

        const Ogre::Vector4 params0(this->surfWaveLength->getReal(), this->surfSpeed->getReal(), this->surfHeight->getReal(), this->shoreWaveDamping->getReal());
        const Ogre::Vector4 params1(this->shoreFoamIntensity->getReal(), this->shoreFoamWidth->getReal(), maxDistance, this->shallowTint->getReal());

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, pixels = std::move(pixels), width, height, origin, size, params0, params1]()
        {
            if (nullptr != this->ocean)
            {
                this->ocean->setShoreParams(params0, params1);
                this->ocean->setShoreMap(pixels.data(), width, height, origin, size);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "OceanComponent::bakeShoreMap");

        // While loading only with Terra: the full bake (with physics rays) follows with EventDataSceneParsed
        this->shoreBakePending = onlyIfTerra;

        const double bakeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startTime).count();
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[OceanComponent] Shore map baked for ocean '" + this->gameObjectPtr->getName() + "': " + Ogre::StringConverter::toString(width) + "x" +
                                                                              Ogre::StringConverter::toString(height) + " texels, " + Ogre::StringConverter::toString(terras.size()) +
                                                                              " Terra(s), land texels: " + Ogre::StringConverter::toString(landTexels) + ", duration: " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(bakeMs)) + " ms");
    }

}; // namespace end