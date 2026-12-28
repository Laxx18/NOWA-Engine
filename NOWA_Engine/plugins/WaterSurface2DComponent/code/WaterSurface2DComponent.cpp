#include "NOWAPrecompiled.h"
#include "WaterSurface2DComponent.h"
#include "RenderQueueEnums.h"
#include "camera/CameraManager.h"
#include "gameobject/CameraComponent.h"
#include "gameobject/DatablockPbsComponent.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "gameobject/PhysicsBuoyancyComponent.h"
#include "gameobject/SimpleSoundComponent.h"
#include "main/AppStateManager.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

#include "OgreHlmsPbs.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreHlmsUnlit.h"
#include "OgreHlmsUnlitDatablock.h"
#include "OgreTextureFilters.h"
#include "OgreTextureGpuManager.h"

#include "OgreAbiUtils.h"

namespace
{
    // Fixed simulation step, so the spring chain behaves the same at every frame rate and stays stable
    const Ogre::Real SIMULATION_STEP = 1.0f / 120.0f;
    // More steps are dropped after a hitch instead of being caught up (spiral of death)
    const int MAX_SIMULATION_STEPS = 8;
    // The surface never moves further than this from the resting level
    const Ogre::Real MAX_DISPLACEMENT = 1.2f;
    // How far the faint front band reaches down from the surface
    // The surface geometry is drawn slightly in front of the box, so it never z-fights with a visible box material
    const Ogre::Real FRONT_OFFSET = 0.02f;
    // Bodies whose top is less deep than this below the surface make a bow wave when they move along it
    const Ogre::Real WADE_DEPTH = 0.3f;
    // How strongly a body moving through the water pushes the surface (times its speed and the 'Splash Strength')
    const Ogre::Real WADE_PUSH = 7.0f;
    // Splashes below this strength play no sound
    const Ogre::Real SOUND_MIN_STRENGTH = 1.5f;
    // The candidate list (bodies of the categories with a PhysicsActiveComponent) is refreshed this often, so spawned bodies are found too
    const Ogre::Real CANDIDATE_REFRESH_TIME = 0.5f;
    const Ogre::Real GRAVITY = 9.81f;
    // Normal map of the top of the water (seamless). It lies twice over itself, in two sizes, both layers scroll in other directions.
    // Missing: the top is lit, but flat.
    const Ogre::String WATER_NORMAL_TEXTURE = "WaterSurfaceNormal.png";
    // Size of the small normal map layer compared with the big one ('Normal Size')
    const Ogre::Real WATER_NORMAL_SMALL_FACTOR = 0.4f;
    // The front sheet (waterfall) stretches the patterns along the fall: long streaks instead of the round ripples of the top, and with the same
    // texture offset the sheet falls 1 / 0.4 = 2.5 times faster than the top flows towards the edge.
    const Ogre::Real WATER_SHEET_STRETCH = 0.4f;
    // Foam patches (white, alpha = foam) floating on the lit water, 'Surface Foam'. Missing: no foam.
    const Ogre::String WATER_FOAM_TEXTURE = "WaterSurfaceFoam.png";
    // Light caustic net on the water seen from the side (below the surface), tinted by 'Front Color'. Missing: plain colour.
    const Ogre::String WATER_CAUSTIC_TEXTURE = "WaterSurfaceRipples.png";
    // Lighting of the top: water reflects about 2 % head on (fresnel F0) and much more at flat angles
    const Ogre::Real WATER_FRESNEL = 0.02f;

    // The surface closest to the camera drives the WaterVolume/Quad shader. Only touched on the logic thread.
    NOWA::WaterSurface2DComponent* shaderOwner = nullptr;
    Ogre::Real shaderOwnerDistance = 0.0f;

    Ogre::ColourValue toColour(const Ogre::Vector4& value, Ogre::Real alphaFactor = 1.0f)
    {
        return Ogre::ColourValue(value.x, value.y, value.z, Ogre::Math::Clamp(value.w * alphaFactor, 0.0f, 1.0f));
    }

    Ogre::ColourValue brighten(const Ogre::ColourValue& colour, Ogre::Real amount)
    {
        return Ogre::ColourValue(std::min(colour.r + amount, 1.0f), std::min(colour.g + amount, 1.0f), std::min(colour.b + amount, 1.0f), colour.a);
    }
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    WaterSurface2DComponent::WaterSurface2DComponent() :
        GameObjectComponent(),
        name("WaterSurface2DComponent"),
        boundsValid(false),
        minX(0.0f),
        maxX(0.0f),
        bottomY(0.0f),
        restY(0.0f),
        boxTopY(0.0f),
        frontZ(0.0f),
        backZ(0.0f),
        columnCount(0),
        rowCount(1),
        simulationAccumulator(0.0f),
        totalTime(0.0f),
        candidateRefreshTimer(0.0f),
        categoryId(0),
        baseSoundVolume(-1.0f),
        surfaceNode(nullptr),
        manualObject(nullptr),
        manualObjectBegun(false),
        builtVertexCount(0),
        activated(new Variant(WaterSurface2DComponent::AttrActivated(), true, this->attributes)),
        columns(new Variant(WaterSurface2DComponent::AttrColumns(), 96, this->attributes)),
        rows(new Variant(WaterSurface2DComponent::AttrRows(), 12, this->attributes)),
        headroom(new Variant(WaterSurface2DComponent::AttrHeadroom(), 0.15f, this->attributes)),
        stiffness(new Variant(WaterSurface2DComponent::AttrStiffness(), 20.0f, this->attributes)),
        damping(new Variant(WaterSurface2DComponent::AttrDamping(), 2.2f, this->attributes)),
        waveSpeed(new Variant(WaterSurface2DComponent::AttrWaveSpeed(), 5.0f, this->attributes)),
        splashStrength(new Variant(WaterSurface2DComponent::AttrSplashStrength(), 0.35f, this->attributes)),
        splashRadius(new Variant(WaterSurface2DComponent::AttrSplashRadius(), 0.6f, this->attributes)),
        idleWaveHeight(new Variant(WaterSurface2DComponent::AttrIdleWaveHeight(), 0.04f, this->attributes)),
        flowSpeed(new Variant(WaterSurface2DComponent::AttrFlowSpeed(), 0.0f, this->attributes)),
        categories(new Variant(WaterSurface2DComponent::AttrCategories(), Ogre::String("All"), this->attributes)),
        surfaceColor(new Variant(WaterSurface2DComponent::AttrSurfaceColor(), Ogre::Vector4(0.03f, 0.2f, 0.38f, 0.8f), this->attributes)),
        frontColor(new Variant(WaterSurface2DComponent::AttrFrontColor(), Ogre::Vector4(0.1f, 0.3f, 0.48f, 0.55f), this->attributes)),
        foamColor(new Variant(WaterSurface2DComponent::AttrFoamColor(), Ogre::Vector4(0.92f, 0.97f, 1.0f, 0.85f), this->attributes)),
        foamWidth(new Variant(WaterSurface2DComponent::AttrFoamWidth(), 0.05f, this->attributes)),
        flowDirection(new Variant(WaterSurface2DComponent::AttrFlowDirection(), Ogre::Vector3(1.0f, 0.0f, 0.0f), this->attributes)),
        frontSheet(new Variant(WaterSurface2DComponent::AttrFrontSheet(), false, this->attributes)),
        frontSheetAlpha(new Variant(WaterSurface2DComponent::AttrFrontSheetAlpha(), 0.3f, this->attributes)),
        normalStrength(new Variant(WaterSurface2DComponent::AttrNormalStrength(), 1.0f, this->attributes)),
        normalSize(new Variant(WaterSurface2DComponent::AttrNormalSize(), 2.2f, this->attributes)),
        surfaceRoughness(new Variant(WaterSurface2DComponent::AttrSurfaceRoughness(), 0.08f, this->attributes)),
        surfaceFoam(new Variant(WaterSurface2DComponent::AttrSurfaceFoam(), 0.35f, this->attributes)),
        surfaceFoamSize(new Variant(WaterSurface2DComponent::AttrSurfaceFoamSize(), 3.0f, this->attributes)),
        frontCausticSize(new Variant(WaterSurface2DComponent::AttrFrontCausticSize(), 0.8f, this->attributes)),
        frontCausticStrength(new Variant(WaterSurface2DComponent::AttrFrontCausticStrength(), 1.6f, this->attributes)),
        dropletsEnabled(new Variant(WaterSurface2DComponent::AttrDroplets(), true, this->attributes)),
        wetnessEnabled(new Variant(WaterSurface2DComponent::AttrWetness(), true, this->attributes)),
        wetRoughness(new Variant(WaterSurface2DComponent::AttrWetRoughness(), 0.12f, this->attributes)),
        wetClearCoat(new Variant(WaterSurface2DComponent::AttrWetClearCoat(), 0.8f, this->attributes)),
        wetDarkening(new Variant(WaterSurface2DComponent::AttrWetDarkening(), 0.25f, this->attributes)),
        dryTime(new Variant(WaterSurface2DComponent::AttrDryTime(), 5.0f, this->attributes))
    {
        this->activated->setDescription("Activates the water surface. It is only simulated and visible while the simulation runs.");

        this->columns->setDescription("Number of springs along the width of the pool. More columns = finer waves. Changing it rebuilds the surface.");
        this->columns->setConstraints(16.0f, 256.0f);

        this->rows->setDescription("Number of spring rows from the front to the back edge of the pool. 1: only the front edge moves, waves run only along X. "
                                   "More: round ripples in all directions when something falls in or walks through. Changing it rebuilds the surface.");
        this->rows->setConstraints(1.0f, 32.0f);

        this->headroom->setDescription("How far the resting water level lies below the top of the box. Gives the wave crests room inside the box, "
                                       "so the underwater look of the WaterVolumeComponent reaches up to them. Ignored if a PhysicsBuoyancyComponent "
                                       "in mode 'Surface' defines the water height (OffsetHeight).");
        this->headroom->setConstraints(0.0f, 5.0f);

        this->stiffness->setDescription("How strongly every column is pulled back to the resting level. Higher = faster, choppier bobbing.");
        this->stiffness->setConstraints(0.0f, 200.0f);

        this->damping->setDescription("How fast the waves calm down again.");
        this->damping->setConstraints(0.0f, 20.0f);

        this->waveSpeed->setDescription("How fast the waves run to the left and right, in m/s.");
        this->waveSpeed->setConstraints(0.0f, 30.0f);

        this->splashStrength->setDescription("How much of the falling speed of a body goes into the surface.");
        this->splashStrength->setConstraints(0.0f, 5.0f);

        this->splashRadius->setDescription("Width of the dent a splash makes, in meters.");
        this->splashRadius->setConstraints(0.05f, 10.0f);

        this->idleWaveHeight->setDescription("Height of the small waves, which keep the water moving while nothing happens. 0 = calm water.");
        this->idleWaveHeight->setConstraints(0.0f, 1.0f);

        this->flowSpeed->setDescription("Speed of the flow along 'Flow Direction' in m/s, e.g. for a river or a waterfall. Negative values flow the other way.");
        this->flowSpeed->setConstraints(-20.0f, 20.0f);

        this->categories->setDescription("Categories of game objects with a PhysicsActiveComponent, which make splashes and get wet. E.g. 'All' or '+Player+Enemy'.");

        this->surfaceColor->setDescription("Colour of the lit water (top and front sheet), the sun makes it brighter. Alpha = how opaque it is seen from above, at flat angles it gets more opaque.");
        this->surfaceColor->addUserData(GameObject::AttrActionColorDialog());

        this->frontColor->setDescription("Colour and alpha of the water seen from the side, from the surface down to the bottom. The caustic net (WaterSurfaceRipples.png) "
                                         "is tinted with it, the bottom gets a little darker.");
        this->frontColor->addUserData(GameObject::AttrActionColorDialog());

        this->foamColor->setDescription("Colour and alpha of the foam line along the front edge and of the droplets.");
        this->foamColor->addUserData(GameObject::AttrActionColorDialog());

        this->foamWidth->setDescription("Thickness of the foam line in meters.");
        this->foamWidth->setConstraints(0.0f, 1.0f);

        this->flowDirection->setDescription("Direction in which the water flows with 'Flow Speed' (normalised). 1 0 0 = river to the right, 0 -1 0 = waterfall downwards. The normal maps and the foam of the lit water move along it, the simulated "
                                            "waves only with its X part.");

        this->frontSheet->setDescription("Draws the lit, flowing water over the whole front of the volume, from the surface down to the bottom, e.g. for a waterfall (with Flow Direction 0 -1 0).");
        this->frontSheetAlpha->setDescription("Opacity of the front sheet: 0 = invisible, 1 = like the top ('Surface Color' alpha). Low, so the player behind a waterfall stays visible.");
        this->frontSheetAlpha->setConstraints(0.0f, 1.0f);

        this->normalStrength->setDescription("How strong the small waves of the normal maps are on the lit water. 0 = smooth.");
        this->normalStrength->setConstraints(0.0f, 3.0f);

        this->normalSize->setDescription("Meters per repetition of the big normal map layer, the small layer is 0.4 times as big.");
        this->normalSize->setConstraints(0.1f, 20.0f);

        this->surfaceRoughness->setDescription("Roughness of the lit water. Low = small, sharp sun glints, high = dull.");
        this->surfaceRoughness->setConstraints(0.001f, 1.0f);

        this->surfaceFoam->setDescription("How much foam floats on the lit water (patches, they move with the flow). 0 = no foam.");
        this->surfaceFoam->setConstraints(0.0f, 1.0f);

        this->surfaceFoamSize->setDescription("Meters per repetition of the foam patches.");
        this->surfaceFoamSize->setConstraints(0.2f, 30.0f);

        this->frontCausticSize->setDescription("Meters per repetition of the caustic net on the water seen from the side. Smaller = finer net.");
        this->frontCausticSize->setConstraints(0.1f, 20.0f);
        this->frontCausticStrength->setDescription("Brightness of the caustic net on the water seen from the side. 1 = the texture as it is, higher = brighter and more visible net, 0 = dark.");
        this->frontCausticStrength->setConstraints(0.0f, 5.0f);

        this->dropletsEnabled->setDescription("Droplets fly up on splashes and drip from wet bodies.");

        this->wetnessEnabled->setDescription("Bodies, which were in the water, look wet (DatablockPbsComponents required on them) and dry again on land.");

        this->wetRoughness->setDescription("Roughness of a soaking wet body. Surfaces, which are already smoother, stay as they are.");
        this->wetRoughness->setConstraints(0.001f, 1.0f);

        this->wetClearCoat->setDescription("Clear coat (glossy water film) of a soaking wet body.");
        this->wetClearCoat->setConstraints(0.0f, 1.0f);

        this->wetDarkening->setDescription("How much darker the diffuse colour of a soaking wet body gets. 0.25 = 25 percent darker.");
        this->wetDarkening->setConstraints(0.0f, 1.0f);

        this->dryTime->setDescription("Seconds until a body is dry again after leaving the water.");
        this->dryTime->setConstraints(0.1f, 120.0f);
    }

    WaterSurface2DComponent::~WaterSurface2DComponent(void)
    {
    }

    void WaterSurface2DComponent::initialise()
    {
    }

    const Ogre::String& WaterSurface2DComponent::getName() const
    {
        return this->name;
    }

    void WaterSurface2DComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<WaterSurface2DComponent>(WaterSurface2DComponent::getStaticClassId(), WaterSurface2DComponent::getStaticClassName());
    }

    void WaterSurface2DComponent::shutdown()
    {
        // Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
    }

    void WaterSurface2DComponent::uninstall()
    {
        // Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
    }

    void WaterSurface2DComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool WaterSurface2DComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrColumns())
        {
            this->columns->setValue(Ogre::Math::Clamp(XMLConverter::getAttribInt(propertyElement, "data", 96), 16, 256));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrRows())
        {
            this->rows->setValue(Ogre::Math::Clamp(XMLConverter::getAttribInt(propertyElement, "data", 12), 1, 32));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrHeadroom())
        {
            this->headroom->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.15f), 0.0f, 5.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrStiffness())
        {
            this->stiffness->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 20.0f), 0.0f, 200.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrDamping())
        {
            this->damping->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 2.2f), 0.0f, 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrWaveSpeed())
        {
            this->waveSpeed->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 5.0f), 0.0f, 30.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrSplashStrength())
        {
            this->splashStrength->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.35f), 0.0f, 5.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrSplashRadius())
        {
            this->splashRadius->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.6f), 0.05f, 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrIdleWaveHeight())
        {
            this->idleWaveHeight->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.04f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrFlowSpeed())
        {
            this->flowSpeed->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.0f), -20.0f, 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrCategories())
        {
            this->categories->setValue(XMLConverter::getAttrib(propertyElement, "data", "All"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrSurfaceColor())
        {
            this->surfaceColor->setValue(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrFrontColor())
        {
            this->frontColor->setValue(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrFoamColor())
        {
            this->foamColor->setValue(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrFoamWidth())
        {
            this->foamWidth->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.05f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrFlowDirection())
        {
            this->setFlowDirection(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrFrontSheet())
        {
            this->frontSheet->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrFrontSheetAlpha())
        {
            this->frontSheetAlpha->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.3f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrNormalStrength())
        {
            this->normalStrength->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.0f), 0.0f, 3.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrNormalSize())
        {
            this->normalSize->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 2.2f), 0.1f, 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrSurfaceRoughness())
        {
            this->surfaceRoughness->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.08f), 0.001f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrSurfaceFoam())
        {
            this->surfaceFoam->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.35f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrSurfaceFoamSize())
        {
            this->surfaceFoamSize->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 3.0f), 0.2f, 30.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrFrontCausticSize())
        {
            this->frontCausticSize->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.8f), 0.1f, 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrFrontCausticStrength())
        {
            this->frontCausticStrength->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.6f), 0.0f, 5.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrDroplets())
        {
            this->dropletsEnabled->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrWetness())
        {
            this->wetnessEnabled->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrWetRoughness())
        {
            this->wetRoughness->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.12f), 0.001f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrWetClearCoat())
        {
            this->wetClearCoat->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.8f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrWetDarkening())
        {
            this->wetDarkening->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.25f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterSurface2DComponent::AttrDryTime())
        {
            this->dryTime->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 5.0f), 0.1f, 120.0f));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr WaterSurface2DComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        WaterSurface2DComponentPtr clonedCompPtr(boost::make_shared<WaterSurface2DComponent>());

        // Plain value copies without side effects - the surface itself is created on connect()
        clonedCompPtr->activated->setValue(this->activated->getBool());
        clonedCompPtr->columns->setValue(this->columns->getInt());
        clonedCompPtr->rows->setValue(this->rows->getInt());
        clonedCompPtr->headroom->setValue(this->headroom->getReal());
        clonedCompPtr->stiffness->setValue(this->stiffness->getReal());
        clonedCompPtr->damping->setValue(this->damping->getReal());
        clonedCompPtr->waveSpeed->setValue(this->waveSpeed->getReal());
        clonedCompPtr->splashStrength->setValue(this->splashStrength->getReal());
        clonedCompPtr->splashRadius->setValue(this->splashRadius->getReal());
        clonedCompPtr->idleWaveHeight->setValue(this->idleWaveHeight->getReal());
        clonedCompPtr->flowSpeed->setValue(this->flowSpeed->getReal());
        clonedCompPtr->categories->setValue(this->categories->getString());
        clonedCompPtr->surfaceColor->setValue(this->surfaceColor->getVector4());
        clonedCompPtr->frontColor->setValue(this->frontColor->getVector4());
        clonedCompPtr->foamColor->setValue(this->foamColor->getVector4());
        clonedCompPtr->foamWidth->setValue(this->foamWidth->getReal());
        clonedCompPtr->flowDirection->setValue(this->flowDirection->getVector3());
        clonedCompPtr->frontSheet->setValue(this->frontSheet->getBool());
        clonedCompPtr->frontSheetAlpha->setValue(this->frontSheetAlpha->getReal());
        clonedCompPtr->normalStrength->setValue(this->normalStrength->getReal());
        clonedCompPtr->normalSize->setValue(this->normalSize->getReal());
        clonedCompPtr->surfaceRoughness->setValue(this->surfaceRoughness->getReal());
        clonedCompPtr->surfaceFoam->setValue(this->surfaceFoam->getReal());
        clonedCompPtr->surfaceFoamSize->setValue(this->surfaceFoamSize->getReal());
        clonedCompPtr->frontCausticSize->setValue(this->frontCausticSize->getReal());
        clonedCompPtr->frontCausticStrength->setValue(this->frontCausticStrength->getReal());
        clonedCompPtr->dropletsEnabled->setValue(this->dropletsEnabled->getBool());
        clonedCompPtr->wetnessEnabled->setValue(this->wetnessEnabled->getBool());
        clonedCompPtr->wetRoughness->setValue(this->wetRoughness->getReal());
        clonedCompPtr->wetClearCoat->setValue(this->wetClearCoat->getReal());
        clonedCompPtr->wetDarkening->setValue(this->wetDarkening->getReal());
        clonedCompPtr->dryTime->setValue(this->dryTime->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool WaterSurface2DComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WaterSurface2DComponent] Init component for game object: " + this->gameObjectPtr->getName());

        return true;
    }

    bool WaterSurface2DComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->categoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->categories->getString());

        auto simpleSoundCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<SimpleSoundComponent>());
        if (nullptr != simpleSoundCompPtr)
        {
            this->baseSoundVolume = simpleSoundCompPtr->getVolume();
        }

        if (true == this->activated->getBool())
        {
            this->createSurface();
        }

        return true;
    }

    bool WaterSurface2DComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->destroySurface();

        auto simpleSoundCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<SimpleSoundComponent>());
        if (nullptr != simpleSoundCompPtr && this->baseSoundVolume >= 0.0f)
        {
            simpleSoundCompPtr->setVolume(this->baseSoundVolume);
        }
        this->baseSoundVolume = -1.0f;

        return true;
    }

    bool WaterSurface2DComponent::onCloned(void)
    {

        return true;
    }

    void WaterSurface2DComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->destroySurface();
    }

    Ogre::String WaterSurface2DComponent::getUpdateClosureId(void) const
    {
        return this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
    }

    bool WaterSurface2DComponent::readPoolBounds(void)
    {
        bool valid = false;
        Ogre::Aabb worldAabb;

        GraphicsModule::getInstance()->enqueueAndWait(
            [this, &valid, &worldAabb]()
            {
                if (NOWA::ITEM != this->gameObjectPtr->getType())
                {
                    return;
                }

                Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
                if (nullptr == item)
                {
                    return;
                }

                worldAabb = item->getWorldAabbUpdated();
                valid = true;
            },
            "WaterSurface2DComponent::readPoolBounds");

        if (false == valid)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WaterSurface2DComponent] Game object is not an item (mesh), the water surface cannot be created: " + this->gameObjectPtr->getName());
            this->boundsValid = false;
            return false;
        }

        const Ogre::Vector3 minimum = worldAabb.getMinimum();
        const Ogre::Vector3 maximum = worldAabb.getMaximum();

        this->minX = minimum.x;
        this->maxX = maximum.x;
        this->bottomY = minimum.y;
        // 2.5D: the camera looks along -Z, so the front of the pool is its maximum Z
        this->frontZ = maximum.z;
        this->backZ = minimum.z;

        this->restY = maximum.y - this->headroom->getReal();
        this->boxTopY = maximum.y;

        // A buoyancy in mode 'Surface' defines the water height itself, the visible surface follows it, so swimming and surface match
        auto buoyancyCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsBuoyancyComponent>());
        if (nullptr != buoyancyCompPtr && "Surface" == buoyancyCompPtr->getBuoyancyMode() && 0.0f != buoyancyCompPtr->getOffsetHeight())
        {
            this->restY = buoyancyCompPtr->getOffsetHeight();
        }

        this->restY = Ogre::Math::Clamp(this->restY, minimum.y + 0.05f, maximum.y);

        this->boundsValid = (this->maxX - this->minX) > 0.1f;
        return this->boundsValid;
    }

    void WaterSurface2DComponent::resetSimulation(void)
    {
        this->columnCount = static_cast<size_t>(Ogre::Math::Clamp(this->columns->getInt(), 16, 256));
        this->rowCount = static_cast<size_t>(Ogre::Math::Clamp(this->rows->getInt(), 1, 32));

        this->heights.assign(this->columnCount * this->rowCount, 0.0f);
        this->velocities.assign(this->columnCount * this->rowCount, 0.0f);
        this->simulationAccumulator = 0.0f;
        this->totalTime = 0.0f;
        this->candidateIds.clear();
        this->candidateRefreshTimer = 0.0f;
        this->trackedRelativeY.clear();
        this->droplets.clear();
        this->droplets.reserve(MAX_DROPLETS);
    }

    size_t WaterSurface2DComponent::getVertexCount(void) const
    {
        // Per segment between two columns: the foam line, a quad of two triangles (6 vertices). Plus one quad per droplet.
        // The top and the front sheet (another 12 per segment) are an own section with the lit Pbs datablock, the water seen from the
        // side (another 6) a third one with the caustic texture.
        const size_t segments = this->columnCount > 1 ? this->columnCount - 1 : 0;
        return segments * 6u + static_cast<size_t>(MAX_DROPLETS) * 6u;
    }

    void WaterSurface2DComponent::createSurface(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        this->destroySurface();

        if (false == this->readPoolBounds())
        {
            return;
        }

        this->resetSimulation();
        this->builtVertexCount = this->getVertexCount();

        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

                Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();
                Ogre::HlmsUnlit* hlmsUnlit = static_cast<Ogre::HlmsUnlit*>(hlmsManager->getHlms(Ogre::HLMS_UNLIT));

                this->datablockName = "WaterSurface2D_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(this->index);

                if (nullptr == hlmsUnlit->getDatablock(this->datablockName))
                {
                    // Transparent water: alpha blending, depth check on (hidden behind scene geometry), no depth write (the layers are painted over each other
                    // in triangle order and the WaterVolume post effect still sees the scene depth behind the water), no culling (seen from above and below)
                    Ogre::HlmsMacroblock macroblock;
                    macroblock.mDepthCheck = true;
                    macroblock.mDepthWrite = false;
                    macroblock.mCullMode = Ogre::CULL_NONE;

                    Ogre::HlmsBlendblock blendblock;
                    blendblock.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);

                    hlmsUnlit->createDatablock(this->datablockName, this->datablockName, macroblock, blendblock, Ogre::HlmsParamVec());
                }

                // The water seen from the side: same blending, plus the caustic net (wraps), tinted by the vertex colours ('Front Color')
                this->frontDatablockName = this->datablockName + "_Front";
                if (nullptr == hlmsUnlit->getDatablock(this->frontDatablockName))
                {
                    Ogre::HlmsMacroblock macroblock;
                    macroblock.mDepthCheck = true;
                    macroblock.mDepthWrite = false;
                    macroblock.mCullMode = Ogre::CULL_NONE;

                    Ogre::HlmsBlendblock blendblock;
                    blendblock.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);

                    Ogre::HlmsUnlitDatablock* frontDatablock = static_cast<Ogre::HlmsUnlitDatablock*>(hlmsUnlit->createDatablock(this->frontDatablockName, this->frontDatablockName, macroblock, blendblock, Ogre::HlmsParamVec()));

                    if (true == Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(WATER_CAUSTIC_TEXTURE))
                    {
                        try
                        {
                            Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
                            // Attention: with mipmaps. Without them a png has only its full size, seen from a distance the fine net flickered and looked pixelated.
                            Ogre::TextureGpu* texture = textureManager->createOrRetrieveTexture(WATER_CAUSTIC_TEXTURE, Ogre::GpuPageOutStrategy::Discard, Ogre::TextureFlags::AutomaticBatching, Ogre::TextureTypes::Type2D,
                                Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, static_cast<Ogre::uint32>(Ogre::TextureFilter::FilterTypes::TypeGenerateDefaultMipmaps));

                            Ogre::HlmsSamplerblock samplerblock;
                            samplerblock.mU = Ogre::TAM_WRAP;
                            samplerblock.mV = Ogre::TAM_WRAP;
                            samplerblock.mW = Ogre::TAM_WRAP;
                            samplerblock.mMinFilter = Ogre::FO_ANISOTROPIC;
                            samplerblock.mMagFilter = Ogre::FO_ANISOTROPIC;
                            samplerblock.mMipFilter = Ogre::FO_LINEAR;
                            samplerblock.mMaxAnisotropy = 8.0f;
                            frontDatablock->setTexture(0, texture, &samplerblock);
                        }
                        catch (const Ogre::Exception& exception)
                        {
                            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WaterSurface2DComponent] Could not load '" + WATER_CAUSTIC_TEXTURE + "': " + exception.getDescription());
                        }
                    }
                    else
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[WaterSurface2DComponent] '" + WATER_CAUSTIC_TEXTURE + "' not found, the water seen from the side has a plain colour.");
                    }
                }

                // The top of the water: lit (Pbs), so the sun makes glints and the sky is reflected at flat angles. Two scrolling normal maps.
                this->topDatablockName = this->datablockName + "_Top";
                Ogre::HlmsPbs* hlmsPbs = static_cast<Ogre::HlmsPbs*>(Ogre::Root::getSingletonPtr()->getHlmsManager()->getHlms(Ogre::HLMS_PBS));
                if (nullptr == hlmsPbs->getDatablock(this->topDatablockName))
                {
                    Ogre::HlmsMacroblock macroblock;
                    macroblock.mDepthCheck = true;
                    macroblock.mDepthWrite = false;
                    macroblock.mCullMode = Ogre::CULL_NONE;

                    Ogre::HlmsBlendblock blendblock;
                    blendblock.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);

                    Ogre::HlmsPbsDatablock* topDatablock = static_cast<Ogre::HlmsPbsDatablock*>(hlmsPbs->createDatablock(this->topDatablockName, this->topDatablockName, macroblock, blendblock, Ogre::HlmsParamVec()));

                    topDatablock->setWorkflow(Ogre::HlmsPbsDatablock::SpecularAsFresnelWorkflow);
                    topDatablock->setSpecular(Ogre::Vector3::UNIT_SCALE);
                    topDatablock->setFresnel(Ogre::Vector3(WATER_FRESNEL, WATER_FRESNEL, WATER_FRESNEL), false);
                    topDatablock->setRoughness(this->surfaceRoughness->getReal());
                    // Seen from above and from below (the macroblock has no culling already)
                    topDatablock->setTwoSidedLighting(true, false);
                    // Diffuse and transparency follow 'Surface Color', see uploadVerticesInternal
                    topDatablock->setTransparency(0.5f, Ogre::HlmsPbsDatablock::Transparent);

                    if (true == Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(WATER_NORMAL_TEXTURE))
                    {
                        try
                        {
                            Ogre::HlmsSamplerblock samplerblock;
                            samplerblock.mU = Ogre::TAM_WRAP;
                            samplerblock.mV = Ogre::TAM_WRAP;
                            samplerblock.mW = Ogre::TAM_WRAP;
                            samplerblock.mMinFilter = Ogre::FO_ANISOTROPIC;
                            samplerblock.mMagFilter = Ogre::FO_ANISOTROPIC;
                            samplerblock.mMipFilter = Ogre::FO_LINEAR;
                            samplerblock.mMaxAnisotropy = 8.0f;

                            topDatablock->setTexture(Ogre::PBSM_DETAIL0_NM, WATER_NORMAL_TEXTURE, &samplerblock);
                            topDatablock->setTexture(Ogre::PBSM_DETAIL1_NM, WATER_NORMAL_TEXTURE, &samplerblock);
                        }
                        catch (const Ogre::Exception& exception)
                        {
                            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WaterSurface2DComponent] Could not load '" + WATER_NORMAL_TEXTURE + "': " + exception.getDescription());
                        }
                    }
                    else
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[WaterSurface2DComponent] '" + WATER_NORMAL_TEXTURE + "' not found, the top of the water is lit, but flat.");
                    }

                    // Foam: detail diffuse map 2 (normal blending with its alpha), its weight is 'Surface Foam'
                    if (true == Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(WATER_FOAM_TEXTURE))
                    {
                        try
                        {
                            Ogre::HlmsSamplerblock samplerblock;
                            samplerblock.mU = Ogre::TAM_WRAP;
                            samplerblock.mV = Ogre::TAM_WRAP;
                            samplerblock.mW = Ogre::TAM_WRAP;
                            samplerblock.mMinFilter = Ogre::FO_ANISOTROPIC;
                            samplerblock.mMagFilter = Ogre::FO_ANISOTROPIC;
                            samplerblock.mMipFilter = Ogre::FO_LINEAR;
                            samplerblock.mMaxAnisotropy = 8.0f;

                            topDatablock->setTexture(Ogre::PBSM_DETAIL2, WATER_FOAM_TEXTURE, &samplerblock);
                        }
                        catch (const Ogre::Exception& exception)
                        {
                            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WaterSurface2DComponent] Could not load '" + WATER_FOAM_TEXTURE + "': " + exception.getDescription());
                        }
                    }
                    else
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[WaterSurface2DComponent] '" + WATER_FOAM_TEXTURE + "' not found, no foam on the lit water.");
                    }
                }
                // The front sheet: a clone of the top (same normal maps, foam and lighting), but with its own transparency ('Front Sheet Alpha')
                this->sheetDatablockName = this->datablockName + "_Sheet";
                if (nullptr == hlmsPbs->getDatablock(this->sheetDatablockName))
                {
                    Ogre::HlmsDatablock* topDatablockToClone = hlmsPbs->getDatablock(this->topDatablockName);
                    if (nullptr != topDatablockToClone)
                    {
                        topDatablockToClone->clone(this->sheetDatablockName);
                    }
                }

                // Forces the first upload to write the values into the datablock
                this->topLookApplied = false;

                // World space geometry: an own node under the root, so the (scaled) box node does not distort it
                this->surfaceNode = sceneManager->getRootSceneNode()->createChildSceneNode();
                this->surfaceNode->setName("WaterSurface2DNodeOf: " + this->gameObjectPtr->getName());

                this->manualObject = sceneManager->createManualObject();
                this->manualObject->setName("WaterSurface2D_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(this->index));
                // Rendered after the effect render queues (16 - 18) in the main scene pass, i.e. before the WaterVolume post effect
                this->manualObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MANUAL);
                this->manualObject->setQueryFlags(0 << 0);
                this->manualObject->setCastShadows(false);
                this->surfaceNode->attachObject(this->manualObject);
                this->manualObject->setCastShadows(this->gameObjectPtr->getCastShadows());

                this->manualObjectBegun = false;
            },
            "WaterSurface2DComponent::createSurface");
    }

    void WaterSurface2DComponent::destroySurface(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->getUpdateClosureId());

        this->releaseShader();
        this->restoreAllWetness();

        this->trackedRelativeY.clear();
        this->candidateIds.clear();
        this->droplets.clear();

        if (nullptr == this->manualObject && nullptr == this->surfaceNode && true == this->datablockName.empty())
        {
            return;
        }

        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

                if (nullptr != this->manualObject)
                {
                    if (nullptr != this->surfaceNode)
                    {
                        this->surfaceNode->detachAllObjects();
                    }
                    sceneManager->destroyManualObject(this->manualObject);
                    this->manualObject = nullptr;
                    this->manualObjectBegun = false;
                }
                if (nullptr != this->surfaceNode)
                {
                    this->surfaceNode->getParentSceneNode()->removeAndDestroyChild(this->surfaceNode);
                    this->surfaceNode = nullptr;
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
                if (false == this->topDatablockName.empty())
                {
                    Ogre::HlmsDatablock* topDatablock = Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(this->topDatablockName);
                    if (nullptr != topDatablock && true == topDatablock->getLinkedRenderables().empty())
                    {
                        topDatablock->getCreator()->destroyDatablock(this->topDatablockName);
                    }
                    this->topDatablockName.clear();
                }
                if (false == this->sheetDatablockName.empty())
                {
                    Ogre::HlmsDatablock* sheetDatablock = Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(this->sheetDatablockName);
                    if (nullptr != sheetDatablock && true == sheetDatablock->getLinkedRenderables().empty())
                    {
                        sheetDatablock->getCreator()->destroyDatablock(this->sheetDatablockName);
                    }
                    this->sheetDatablockName.clear();
                }
                if (false == this->frontDatablockName.empty())
                {
                    Ogre::HlmsDatablock* frontDatablock = Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(this->frontDatablockName);
                    if (nullptr != frontDatablock && true == frontDatablock->getLinkedRenderables().empty())
                    {
                        frontDatablock->getCreator()->destroyDatablock(this->frontDatablockName);
                    }
                    this->frontDatablockName.clear();
                }
                this->waterVolumeMaterial.reset();
            },
            "WaterSurface2DComponent::destroySurface");
    }

    // ------------------------------------------------------------------------
    // Surface shape
    // ------------------------------------------------------------------------

    Ogre::Real WaterSurface2DComponent::getColumnX(size_t column) const
    {
        if (this->columnCount < 2)
        {
            return this->minX;
        }
        return this->minX + (this->maxX - this->minX) * static_cast<Ogre::Real>(column) / static_cast<Ogre::Real>(this->columnCount - 1);
    }

    Ogre::Real WaterSurface2DComponent::getSplashDistanceZ(size_t row, Ogre::Real bodyZ) const
    {
        if (this->rowCount < 2)
        {
            return 0.0f;
        }
        const Ogre::Real rowZ = this->getRowZ(row);
        // Attention: the camera looks from the front, what is seen of the waves is the front edge (row 0). With the round dent only, a body in
        // the middle of the pool (the player walks at z -7, the front edge is nearer to the camera) hit the front rows weakly or not at all,
        // and the ring lost most of its height on the way there: the water hardly moved. So the rows between the body and the front edge
        // get the full push (like the old chain), the waves still run away round to the back and to the sides.
        if (rowZ >= bodyZ)
        {
            return 0.0f;
        }
        return bodyZ - rowZ;
    }

    Ogre::Real WaterSurface2DComponent::getSplashReachZ(Ogre::Real radius) const
    {
        if (this->rowCount < 2)
        {
            return radius;
        }
        // At least one and a half rows, else a small Splash Radius hits no row at all when the body is between two rows.
        const Ogre::Real rowSpacing = (this->frontZ - this->backZ) / static_cast<Ogre::Real>(this->rowCount - 1);
        return std::max(radius, rowSpacing * 1.5f);
    }

    Ogre::Real WaterSurface2DComponent::getRowZ(size_t row) const
    {
        if (this->rowCount < 2)
        {
            return this->frontZ;
        }
        return this->frontZ - (this->frontZ - this->backZ) * static_cast<Ogre::Real>(row) / static_cast<Ogre::Real>(this->rowCount - 1);
    }

    Ogre::Real WaterSurface2DComponent::getIdleHeight(Ogre::Real x) const
    {
        const Ogre::Real amplitude = this->idleWaveHeight->getReal();
        if (amplitude <= 0.0f)
        {
            return 0.0f;
        }

        // Two sine waves with different lengths and speeds, so the pattern never repeats visibly. Both move with the flow.
        const Ogre::Real flowX = x - this->getFlowSpeedX() * this->totalTime;
        return amplitude * (0.6f * std::sin(1.7f * flowX + 1.3f * this->totalTime) + 0.4f * std::sin(3.1f * flowX - 2.1f * this->totalTime + 1.7f));
    }

    Ogre::Real WaterSurface2DComponent::getDisplacementAt(Ogre::Real x) const
    {
        // The front edge (row 0)
        if (false == this->boundsValid || this->columnCount < 2 || this->heights.size() < this->columnCount || x < this->minX || x > this->maxX)
        {
            return 0.0f;
        }

        const Ogre::Real position = (x - this->minX) / (this->maxX - this->minX) * static_cast<Ogre::Real>(this->columnCount - 1);
        const size_t column0 = std::min(static_cast<size_t>(position), this->columnCount - 2);
        const Ogre::Real fraction = position - static_cast<Ogre::Real>(column0);

        const Ogre::Real simulated = this->heights[column0] + (this->heights[column0 + 1] - this->heights[column0]) * fraction;
        return Ogre::Math::Clamp(simulated + this->getIdleHeight(x), -MAX_DISPLACEMENT, MAX_DISPLACEMENT);
    }

    Ogre::Real WaterSurface2DComponent::getDisplacementAt(Ogre::Real x, Ogre::Real z) const
    {
        if (this->rowCount < 2)
        {
            return this->getDisplacementAt(x);
        }
        if (false == this->boundsValid || this->columnCount < 2 || this->heights.size() < this->columnCount * this->rowCount || x < this->minX || x > this->maxX)
        {
            return 0.0f;
        }

        const Ogre::Real columnPosition = (x - this->minX) / (this->maxX - this->minX) * static_cast<Ogre::Real>(this->columnCount - 1);
        const size_t column0 = std::min(static_cast<size_t>(columnPosition), this->columnCount - 2);
        const Ogre::Real columnFraction = columnPosition - static_cast<Ogre::Real>(column0);

        // Row 0 at the front (frontZ), the last row at the back (backZ)
        const Ogre::Real depth = std::max(this->frontZ - this->backZ, 0.001f);
        const Ogre::Real rowPosition = Ogre::Math::Clamp((this->frontZ - z) / depth, 0.0f, 1.0f) * static_cast<Ogre::Real>(this->rowCount - 1);
        const size_t row0 = std::min(static_cast<size_t>(rowPosition), this->rowCount - 2);
        const Ogre::Real rowFraction = rowPosition - static_cast<Ogre::Real>(row0);

        const size_t index00 = row0 * this->columnCount + column0;
        const size_t index10 = (row0 + 1) * this->columnCount + column0;
        const Ogre::Real nearRow = this->heights[index00] + (this->heights[index00 + 1] - this->heights[index00]) * columnFraction;
        const Ogre::Real farRow = this->heights[index10] + (this->heights[index10 + 1] - this->heights[index10]) * columnFraction;
        const Ogre::Real simulated = nearRow + (farRow - nearRow) * rowFraction;
        return Ogre::Math::Clamp(simulated + this->getIdleHeight(x), -MAX_DISPLACEMENT, MAX_DISPLACEMENT);
    }

    Ogre::Real WaterSurface2DComponent::getSurfaceHeightAt(Ogre::Real x) const
    {
        return this->restY + this->getDisplacementAt(x);
    }

    Ogre::Real WaterSurface2DComponent::getRestingLevel(void) const
    {
        return this->restY;
    }

    // ------------------------------------------------------------------------
    // Simulation
    // ------------------------------------------------------------------------

    void WaterSurface2DComponent::splash(Ogre::Real x, Ogre::Real strength)
    {
        // From lua there is no Z: the middle of the pool, the ring reaches the front and the back.
        this->splashAt(x, (this->frontZ + this->backZ) * 0.5f, strength);
    }

    void WaterSurface2DComponent::splashAt(Ogre::Real x, Ogre::Real z, Ogre::Real strength)
    {
        if (false == this->boundsValid || this->columnCount < 2 || this->heights.size() < this->columnCount * this->rowCount || x < this->minX - 0.5f || x > this->maxX + 0.5f)
        {
            return;
        }

        strength = Ogre::Math::Clamp(strength, 0.0f, 25.0f);
        const Ogre::Real radius = std::max(this->splashRadius->getReal(), 0.05f);
        // Pushes the water under the body down: a dent, whose edges rise and run away as waves. With rows the dent is round, so the
        // waves run away as a ring in all directions. Without rows only the distance along X counts (the old chain).
        const Ogre::Real impulse = strength * this->splashStrength->getReal();
        const Ogre::Real splashZ = Ogre::Math::Clamp(z, this->backZ, this->frontZ);

        const Ogre::Real reachZ = this->getSplashReachZ(radius);
        for (size_t row = 0; row < this->rowCount; ++row)
        {
            const Ogre::Real distanceZ = this->getSplashDistanceZ(row, splashZ);
            if (distanceZ >= reachZ)
            {
                continue;
            }
            // Along Z the dent reaches at least over one and a half rows, see getSplashReachZ.
            const Ogre::Real scaledZ = distanceZ * radius / reachZ;
            for (size_t i = 0; i < this->columnCount; ++i)
            {
                const Ogre::Real distanceX = this->getColumnX(i) - x;
                const Ogre::Real distance = std::sqrt(distanceX * distanceX + scaledZ * scaledZ);
                if (distance < radius)
                {
                    const Ogre::Real falloff = 0.5f * (1.0f + std::cos(Ogre::Math::PI * distance / radius));
                    this->velocities[row * this->columnCount + i] -= impulse * falloff;
                }
            }
        }

        this->spawnDroplets(Ogre::Math::Clamp(x, this->minX, this->maxX), this->getSurfaceHeightAt(x), strength);
    }

    void WaterSurface2DComponent::simulate(Ogre::Real dt)
    {
        const size_t columnCount = this->columnCount;
        const size_t rowCount = this->rowCount;
        if (columnCount < 2 || this->heights.size() < columnCount * rowCount)
        {
            return;
        }

        const Ogre::Real dx = (this->maxX - this->minX) / static_cast<Ogre::Real>(columnCount - 1);
        // With rows: the spacing from the front to the back edge
        const Ogre::Real dz = rowCount > 1 ? std::max((this->frontZ - this->backZ) / static_cast<Ogre::Real>(rowCount - 1), 0.01f) : 0.0f;
        // Wave equation is only stable while a wave travels less than one cell per step (CFL), in 2D over both spacings, so very small cells
        // limit the speed
        const Ogre::Real inverseSpacing = std::sqrt(1.0f / (dx * dx) + (rowCount > 1 ? 1.0f / (dz * dz) : 0.0f));
        const Ogre::Real speed = std::min(this->waveSpeed->getReal(), 0.7f / (SIMULATION_STEP * inverseSpacing));
        const Ogre::Real spread = (speed * speed) / (dx * dx);
        const Ogre::Real spreadZ = rowCount > 1 ? (speed * speed) / (dz * dz) : 0.0f;
        const size_t cellCount = columnCount * rowCount;
        const Ogre::Real springStiffness = this->stiffness->getReal();
        const Ogre::Real springDamping = this->damping->getReal();

        this->simulationAccumulator = std::min(this->simulationAccumulator + dt, SIMULATION_STEP * static_cast<Ogre::Real>(MAX_SIMULATION_STEPS));

        while (this->simulationAccumulator >= SIMULATION_STEP)
        {
            this->simulationAccumulator -= SIMULATION_STEP;

            // Semi implicit Euler: velocities from the old heights first, then the heights from the new velocities
            for (size_t row = 0; row < rowCount; ++row)
            {
                const size_t rowStart = row * columnCount;
                for (size_t column = 0; column < columnCount; ++column)
                {
                    const size_t i = rowStart + column;
                    // The pool edges reflect the waves (mirrored neighbour)
                    const Ogre::Real left = column > 0 ? this->heights[i - 1] : this->heights[i];
                    const Ogre::Real right = column + 1 < columnCount ? this->heights[i + 1] : this->heights[i];
                    Ogre::Real acceleration = spread * (left + right - 2.0f * this->heights[i]);
                    if (rowCount > 1)
                    {
                        const Ogre::Real front = row > 0 ? this->heights[i - columnCount] : this->heights[i];
                        const Ogre::Real back = row + 1 < rowCount ? this->heights[i + columnCount] : this->heights[i];
                        acceleration += spreadZ * (front + back - 2.0f * this->heights[i]);
                    }

                    acceleration += -springStiffness * this->heights[i] - springDamping * this->velocities[i];
                    this->velocities[i] += acceleration * SIMULATION_STEP;
                }
            }

            for (size_t i = 0; i < cellCount; ++i)
            {
                this->heights[i] = Ogre::Math::Clamp(this->heights[i] + this->velocities[i] * SIMULATION_STEP, -MAX_DISPLACEMENT, MAX_DISPLACEMENT);
            }
        }
    }

    void WaterSurface2DComponent::refreshCandidates(void)
    {
        this->candidateIds.clear();

        auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();
        const auto gameObjects = gameObjectController->getGameObjectsFromCategoryId(this->categoryId);

        for (const auto& gameObjectPtr : gameObjects)
        {
            if (nullptr == gameObjectPtr || gameObjectPtr.get() == this->gameObjectPtr.get())
            {
                continue;
            }

            auto physicsActiveCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponent<PhysicsActiveComponent>());
            if (nullptr != physicsActiveCompPtr)
            {
                // Only ids are kept, never the shared pointers, so the life cycle of the game objects is not extended
                this->candidateIds.emplace_back(gameObjectPtr->getId());
            }
        }
    }

    void WaterSurface2DComponent::trackBodies(Ogre::Real dt, std::vector<SplashEvent>& outSplashEvents)
    {
        auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();

        for (const unsigned long id : this->candidateIds)
        {
            GameObjectPtr bodyGameObjectPtr = gameObjectController->getGameObjectFromId(id);
            if (nullptr == bodyGameObjectPtr)
            {
                this->trackedRelativeY.erase(id);
                continue;
            }

            auto physicsActiveCompPtr = NOWA::makeStrongPtr(bodyGameObjectPtr->getComponent<PhysicsActiveComponent>());
            if (nullptr == physicsActiveCompPtr)
            {
                this->trackedRelativeY.erase(id);
                continue;
            }

            const Ogre::Vector3 position = bodyGameObjectPtr->getPosition();

            // Not above or in the pool: forget it, so coming in from the side under water makes no splash
            if (position.x < this->minX || position.x > this->maxX || position.z < this->backZ - 0.5f || position.z > this->frontZ + 0.5f || position.y < this->bottomY - 0.5f)
            {
                this->trackedRelativeY.erase(id);
                continue;
            }

            // The surface where the body is (with rows also its Z), so a ring that runs under it counts too
            const Ogre::Real relativeY = position.y - (this->restY + this->getDisplacementAt(position.x, position.z));
            const Ogre::Vector3 velocity = physicsActiveCompPtr->getVelocity();

            auto found = this->trackedRelativeY.find(id);
            if (found != this->trackedRelativeY.end())
            {
                const Ogre::Real lastRelativeY = found->second;

                if (lastRelativeY > 0.0f && relativeY <= 0.0f)
                {
                    // Fell in: the faster, the bigger the splash. A little sideways speed counts too, e.g. for a running jump.
                    const Ogre::Real strength = std::max(1.0f, std::sqrt(velocity.y * velocity.y + 0.2f * velocity.x * velocity.x));
                    this->splashAt(position.x, position.z, strength);
                    outSplashEvents.push_back({id, strength, true});
                }
                else if (lastRelativeY < 0.0f && relativeY >= 0.0f)
                {
                    // Came out: a smaller splash
                    const Ogre::Real strength = std::max(0.6f, std::abs(velocity.y)) * 0.5f;
                    this->splashAt(position.x, position.z, strength);
                    outSplashEvents.push_back({id, strength, false});
                }
            }
            // First sight (e.g. spawned in the water): no splash

            this->trackedRelativeY[id] = relativeY;

            if (relativeY <= 0.0f)
            {
                // Walking or swimming through the water: the body pushes the water up in front of it and leaves a trough behind it, so the
                // surface sloshes while the body moves, not only when it jumps in. Attention: the position is the feet (or the middle) of the
                // body, walking on the bottom of a deep pool it is far below the surface, so the top of the body counts: as long as it is not
                // deeper than WADE_DEPTH under the surface, the body moves the water.
                const Ogre::Real horizontalSpeed = std::abs(velocity.x);
                const Ogre::Real bodyHeight = std::max(bodyGameObjectPtr->getSize().y, 0.1f);
                const bool touchesSurface = relativeY + bodyHeight > -WADE_DEPTH;
                if (true == touchesSurface && horizontalSpeed > 0.5f && this->columnCount > 1)
                {
                    const Ogre::Real direction = velocity.x > 0.0f ? 1.0f : -1.0f;
                    // The bow wave is a bit wider than the dent of a splash
                    const Ogre::Real reach = std::max(this->splashRadius->getReal(), 0.05f) * 1.5f;
                    // Acceleration of the columns, capped for very fast bodies (e.g. a thrown crate)
                    const Ogre::Real push = std::min(horizontalSpeed, 8.0f) * this->splashStrength->getReal() * WADE_PUSH * dt;

                    // With rows the bow wave is round too: it fades out to the sides (along Z) over the same reach, so it spreads as a wake.
                    const Ogre::Real bodyZ = Ogre::Math::Clamp(position.z, this->backZ, this->frontZ);
                    const Ogre::Real reachZ = this->getSplashReachZ(reach);
                    for (size_t row = 0; row < this->rowCount; ++row)
                    {
                        Ogre::Real sideFalloff = 1.0f;
                        if (this->rowCount > 1)
                        {
                            // Full push from the body to the front edge (what the camera sees), see getSplashDistanceZ.
                            const Ogre::Real distanceZ = this->getSplashDistanceZ(row, bodyZ);
                            if (distanceZ >= reachZ)
                            {
                                continue;
                            }
                            sideFalloff = 0.5f * (1.0f + std::cos(Ogre::Math::PI * distanceZ / reachZ));
                        }
                        for (size_t i = 0; i < this->columnCount; ++i)
                        {
                            // > 0 in front of the body, < 0 behind it
                            const Ogre::Real offset = (this->getColumnX(i) - position.x) * direction;
                            if (std::abs(offset) < reach)
                            {
                                // One full sine over the reach: up in front, down behind, 0 right at the body and at the edges
                                this->velocities[row * this->columnCount + i] += push * sideFalloff * std::sin(Ogre::Math::PI * offset / reach);
                            }
                        }
                    }

                    const Ogre::Real bowX = position.x + direction * reach * 0.5f;
                    if (true == this->dropletsEnabled->getBool() && Ogre::Math::UnitRandom() < horizontalSpeed * dt * 1.5f)
                    {
                        this->spawnDroplets(bowX, this->getSurfaceHeightAt(bowX), 0.8f);
                    }
                }

                if (true == this->wetnessEnabled->getBool())
                {
                    this->makeWet(bodyGameObjectPtr.get(), true);
                }
            }
        }
    }

    // ------------------------------------------------------------------------
    // Droplets
    // ------------------------------------------------------------------------

    void WaterSurface2DComponent::spawnDroplets(Ogre::Real x, Ogre::Real y, Ogre::Real strength)
    {
        if (false == this->dropletsEnabled->getBool())
        {
            return;
        }

        const int count = Ogre::Math::Clamp(static_cast<int>(strength * 3.0f), 2, 28);
        const Ogre::Real spread = std::max(this->splashRadius->getReal(), 0.1f) * 0.5f;
        // Higher splash for faster bodies, but not linear, a cannon ball should not shoot droplets to the ceiling
        const Ogre::Real upSpeed = 1.6f + 1.2f * std::sqrt(strength);

        for (int i = 0; i < count; ++i)
        {
            if (this->droplets.size() >= MAX_DROPLETS)
            {
                // Oldest droplet makes room
                this->droplets.erase(this->droplets.begin());
            }

            Droplet droplet;
            droplet.position = Ogre::Vector3(x + Ogre::Math::RangeRandom(-spread, spread), y + 0.02f, this->frontZ + FRONT_OFFSET + 0.03f);
            droplet.velocity = Ogre::Vector3(Ogre::Math::RangeRandom(-1.6f, 1.6f), upSpeed * Ogre::Math::RangeRandom(0.55f, 1.15f), 0.0f);
            droplet.maxLife = Ogre::Math::RangeRandom(0.6f, 1.2f);
            droplet.life = droplet.maxLife;
            droplet.size = Ogre::Math::RangeRandom(0.035f, 0.08f);
            droplet.diesInWater = true;
            this->droplets.push_back(droplet);
        }
    }

    void WaterSurface2DComponent::spawnDrip(const Ogre::Vector3& position)
    {
        if (this->droplets.size() >= MAX_DROPLETS)
        {
            return;
        }

        Droplet droplet;
        droplet.position = position;
        droplet.velocity = Ogre::Vector3(0.0f, -0.4f, 0.0f);
        droplet.maxLife = Ogre::Math::RangeRandom(0.35f, 0.6f);
        droplet.life = droplet.maxLife;
        droplet.size = Ogre::Math::RangeRandom(0.025f, 0.045f);
        droplet.diesInWater = false;
        this->droplets.push_back(droplet);
    }

    void WaterSurface2DComponent::updateDroplets(Ogre::Real dt)
    {
        for (auto& droplet : this->droplets)
        {
            droplet.velocity.y -= GRAVITY * dt;
            droplet.position += droplet.velocity * dt;
            droplet.life -= dt;

            if (true == droplet.diesInWater && droplet.velocity.y < 0.0f && droplet.position.x >= this->minX && droplet.position.x <= this->maxX && droplet.position.y < this->getSurfaceHeightAt(droplet.position.x))
            {
                droplet.life = 0.0f;
            }
        }

        this->droplets.erase(std::remove_if(this->droplets.begin(), this->droplets.end(),
                                 [](const Droplet& droplet)
                                 {
                                     return droplet.life <= 0.0f;
                                 }),
            this->droplets.end());
    }

    // ------------------------------------------------------------------------
    // Wetness
    // ------------------------------------------------------------------------

    void WaterSurface2DComponent::makeWet(GameObject* gameObject, bool inWater)
    {
        auto found = this->wetEntries.find(gameObject->getId());
        if (found == this->wetEntries.end())
        {
            WetEntry wetEntry;
            wetEntry.wetness = 0.0f;
            wetEntry.appliedWetness = 0.0f;
            wetEntry.inWater = false;
            wetEntry.dripTimer = 0.0f;

            // The values before the body got wet. They are restored exactly when it is dry again.
            for (unsigned int i = 0;; ++i)
            {
                auto datablockPbsCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<DatablockPbsComponent>(i));
                if (nullptr == datablockPbsCompPtr)
                {
                    break;
                }

                WetMaterial wetMaterial;
                wetMaterial.roughness = datablockPbsCompPtr->getRoughness();
                wetMaterial.diffuseColor = datablockPbsCompPtr->getDiffuseColor();
                wetMaterial.clearCoat = datablockPbsCompPtr->getClearCoat();
                wetMaterial.clearCoatRoughness = datablockPbsCompPtr->getClearCoatRoughness();
                wetEntry.originals.push_back(wetMaterial);
            }

            found = this->wetEntries.emplace(gameObject->getId(), wetEntry).first;
        }

        found->second.wetness = 1.0f;
        if (true == inWater)
        {
            found->second.inWater = true;
        }
    }

    void WaterSurface2DComponent::applyWetness(GameObject* gameObject, WetEntry& wetEntry, Ogre::Real wetness)
    {
        wetness = Ogre::Math::Clamp(wetness, 0.0f, 1.0f);

        const Ogre::Real targetRoughness = this->wetRoughness->getReal();
        const Ogre::Real targetClearCoat = this->wetClearCoat->getReal();
        const Ogre::Real darkening = this->wetDarkening->getReal();

        for (unsigned int i = 0; i < static_cast<unsigned int>(wetEntry.originals.size()); ++i)
        {
            auto datablockPbsCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<DatablockPbsComponent>(i));
            if (nullptr == datablockPbsCompPtr)
            {
                continue;
            }

            const WetMaterial& original = wetEntry.originals[i];

            if (wetness <= 0.0f)
            {
                datablockPbsCompPtr->setRoughness(original.roughness);
                datablockPbsCompPtr->setDiffuseColor(original.diffuseColor);
                datablockPbsCompPtr->setClearCoat(original.clearCoat);
                datablockPbsCompPtr->setClearCoatRoughness(original.clearCoatRoughness);
                continue;
            }

            // Wet = smoother, a glossy water film on top and darker, because the water soaks in. Surfaces, which are already smoother or glossier, stay so.
            const Ogre::Real wetRoughnessValue = std::min(original.roughness, targetRoughness);
            const Ogre::Real wetClearCoatValue = std::max(original.clearCoat, targetClearCoat);
            const Ogre::Real wetClearCoatRoughnessValue = std::min(original.clearCoatRoughness, 0.08f);

            datablockPbsCompPtr->setRoughness(original.roughness + (wetRoughnessValue - original.roughness) * wetness);
            datablockPbsCompPtr->setDiffuseColor(original.diffuseColor * (1.0f - darkening * wetness));
            datablockPbsCompPtr->setClearCoat(original.clearCoat + (wetClearCoatValue - original.clearCoat) * wetness);
            datablockPbsCompPtr->setClearCoatRoughness(original.clearCoatRoughness + (wetClearCoatRoughnessValue - original.clearCoatRoughness) * wetness);
        }

        wetEntry.appliedWetness = wetness;
    }

    void WaterSurface2DComponent::updateWetness(Ogre::Real dt)
    {
        auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();
        const Ogre::Real dryingPerSecond = 1.0f / std::max(this->dryTime->getReal(), 0.1f);

        for (auto it = this->wetEntries.begin(); it != this->wetEntries.end();)
        {
            GameObjectPtr wetGameObjectPtr = gameObjectController->getGameObjectFromId(it->first);
            if (nullptr == wetGameObjectPtr)
            {
                it = this->wetEntries.erase(it);
                continue;
            }

            WetEntry& wetEntry = it->second;

            if (true == wetEntry.inWater)
            {
                wetEntry.wetness = 1.0f;
            }
            else
            {
                wetEntry.wetness = std::max(wetEntry.wetness - dryingPerSecond * dt, 0.0f);

                // A wet body drips on land, less and less while it dries
                if (true == this->dropletsEnabled->getBool() && wetEntry.wetness > 0.2f)
                {
                    wetEntry.dripTimer -= dt;
                    if (wetEntry.dripTimer <= 0.0f)
                    {
                        const Ogre::Vector3 position = wetGameObjectPtr->getPosition();
                        this->spawnDrip(Ogre::Vector3(position.x + Ogre::Math::RangeRandom(-0.25f, 0.25f), position.y + Ogre::Math::RangeRandom(0.1f, 0.9f), position.z + 0.3f));
                        wetEntry.dripTimer = Ogre::Math::RangeRandom(0.06f, 0.25f) / wetEntry.wetness;
                    }
                }
            }

            // Datablock setters only when the look changed noticeably, every call is a render command
            if (std::abs(wetEntry.wetness - wetEntry.appliedWetness) >= 0.02f || (wetEntry.wetness <= 0.0f && wetEntry.appliedWetness > 0.0f))
            {
                this->applyWetness(wetGameObjectPtr.get(), wetEntry, wetEntry.wetness);
            }

            // Set again by trackBodies() in the next frame, while the body is still in the water
            wetEntry.inWater = false;

            if (wetEntry.wetness <= 0.0f && wetEntry.appliedWetness <= 0.0f)
            {
                it = this->wetEntries.erase(it);
                continue;
            }

            ++it;
        }
    }

    void WaterSurface2DComponent::restoreAllWetness(void)
    {
        if (true == this->wetEntries.empty())
        {
            return;
        }

        auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();
        if (nullptr != gameObjectController)
        {
            for (auto& wetEntry : this->wetEntries)
            {
                GameObjectPtr wetGameObjectPtr = gameObjectController->getGameObjectFromId(wetEntry.first);
                if (nullptr != wetGameObjectPtr)
                {
                    this->applyWetness(wetGameObjectPtr.get(), wetEntry.second, 0.0f);
                }
            }
        }

        this->wetEntries.clear();
    }

    void WaterSurface2DComponent::setGameObjectWetness(GameObject* gameObject, Ogre::Real wetness)
    {
        if (nullptr == gameObject)
        {
            return;
        }

        this->makeWet(gameObject, false);
        this->wetEntries[gameObject->getId()].wetness = Ogre::Math::Clamp(wetness, 0.0f, 1.0f);
    }

    Ogre::Real WaterSurface2DComponent::getGameObjectWetness(GameObject* gameObject) const
    {
        if (nullptr == gameObject)
        {
            return 0.0f;
        }

        auto found = this->wetEntries.find(gameObject->getId());
        if (found == this->wetEntries.end())
        {
            return 0.0f;
        }
        return found->second.wetness;
    }

    // ------------------------------------------------------------------------
    // Splash reactions
    // ------------------------------------------------------------------------

    void WaterSurface2DComponent::playSplashSound(Ogre::Real strength)
    {
        if (strength < SOUND_MIN_STRENGTH)
        {
            return;
        }

        auto simpleSoundCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<SimpleSoundComponent>());
        if (nullptr == simpleSoundCompPtr)
        {
            return;
        }

        if (this->baseSoundVolume < 0.0f)
        {
            this->baseSoundVolume = simpleSoundCompPtr->getVolume();
        }

        // Louder for heavier splashes, a little different pitch each time, so many splashes do not sound like a machine
        simpleSoundCompPtr->setVolume(this->baseSoundVolume * Ogre::Math::Clamp(0.35f + strength / 10.0f, 0.35f, 1.0f));
        simpleSoundCompPtr->setPitch(Ogre::Math::RangeRandom(0.9f, 1.1f));
        simpleSoundCompPtr->setActivated(false);
        simpleSoundCompPtr->setActivated(true);
    }

    void WaterSurface2DComponent::callSplashClosure(const SplashEvent& splashEvent)
    {
        if (false == this->splashClosureFunction.is_valid())
        {
            return;
        }

        GameObjectPtr bodyGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(splashEvent.gameObjectId);
        if (nullptr == bodyGameObjectPtr)
        {
            return;
        }

        try
        {
            luabind::call_function<void>(this->splashClosureFunction, bodyGameObjectPtr.get(), splashEvent.strength, splashEvent.entered);
        }
        catch (luabind::error& error)
        {
            luabind::object errorMsg(luabind::from_stack(error.state(), -1));
            std::stringstream msg;
            msg << errorMsg;

            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[LuaScript] Caught error in 'reactOnSplash' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
        }
    }

    void WaterSurface2DComponent::reactOnSplash(luabind::object closureFunction)
    {
        this->splashClosureFunction = closureFunction;
    }

    // ------------------------------------------------------------------------
    // Geometry
    // ------------------------------------------------------------------------

    void WaterSurface2DComponent::buildVertices(std::vector<SurfaceVertex>& vertices, std::vector<SurfaceVertex>& topVertices, std::vector<SurfaceVertex>& frontVertices, std::vector<SurfaceVertex>& sheetVertices) const
    {
        const size_t columnCount = this->columnCount;
        vertices.clear();
        vertices.reserve(this->builtVertexCount);
        topVertices.clear();
        topVertices.reserve(columnCount > 1 ? (columnCount - 1) * 6u * (std::max(this->rowCount, static_cast<size_t>(2)) - 1u) : 0u);
        sheetVertices.clear();
        sheetVertices.reserve(columnCount > 1 ? (columnCount - 1) * 6u : 0u);
        frontVertices.clear();
        frontVertices.reserve(columnCount > 1 ? (columnCount - 1) * 6u : 0u);

        auto addQuad = [&vertices](const Ogre::Vector3& topLeft, const Ogre::Vector3& topRight, const Ogre::Vector3& bottomRight, const Ogre::Vector3& bottomLeft, const Ogre::ColourValue& topLeftColour, const Ogre::ColourValue& topRightColour,
                           const Ogre::ColourValue& bottomRightColour, const Ogre::ColourValue& bottomLeftColour)
        {
            vertices.push_back({topLeft, topLeftColour, Ogre::Vector3::UNIT_Y, Ogre::Vector3::UNIT_X, Ogre::Vector2::ZERO});
            vertices.push_back({bottomLeft, bottomLeftColour, Ogre::Vector3::UNIT_Y, Ogre::Vector3::UNIT_X, Ogre::Vector2::ZERO});
            vertices.push_back({topRight, topRightColour, Ogre::Vector3::UNIT_Y, Ogre::Vector3::UNIT_X, Ogre::Vector2::ZERO});

            vertices.push_back({topRight, topRightColour, Ogre::Vector3::UNIT_Y, Ogre::Vector3::UNIT_X, Ogre::Vector2::ZERO});
            vertices.push_back({bottomLeft, bottomLeftColour, Ogre::Vector3::UNIT_Y, Ogre::Vector3::UNIT_X, Ogre::Vector2::ZERO});
            vertices.push_back({bottomRight, bottomRightColour, Ogre::Vector3::UNIT_Y, Ogre::Vector3::UNIT_X, Ogre::Vector2::ZERO});
        };

        const Ogre::Vector4 frontColour = this->frontColor->getVector4();
        const Ogre::Vector4 foamColour = this->foamColor->getVector4();
        const Ogre::Real halfFoam = this->foamWidth->getReal() * 0.5f;
        const Ogre::Real z = this->frontZ + FRONT_OFFSET;
        const Ogre::Real flow = this->getFlowSpeedX();

        // Per column values: surface height, how much it is a crest (brighter) and how much it moves (more foam)
        std::vector<Ogre::Real> surfaceY(columnCount);
        std::vector<Ogre::Real> crest(columnCount);
        std::vector<Ogre::Real> foam(columnCount);
        for (size_t i = 0; i < columnCount; ++i)
        {
            const Ogre::Real x = this->getColumnX(i);
            const Ogre::Real displacement = this->getDisplacementAt(x);
            surfaceY[i] = this->restY + displacement;
            crest[i] = Ogre::Math::Clamp(displacement / 0.25f, 0.0f, 1.0f);
            // Foam flickers a little along X and drifts with the flow
            const Ogre::Real foamNoise = 0.5f + 0.5f * std::sin(7.3f * (x - flow * this->totalTime) + 2.0f * this->totalTime) * std::sin(2.9f * x - 1.1f * this->totalTime);
            foam[i] = Ogre::Math::Clamp(0.45f + 0.35f * foamNoise + std::abs(this->velocities[i]) * 0.8f + crest[i] * 0.4f, 0.0f, 1.0f);
        }

        // 1. The water seen from the side: from the surface down to the bottom, the caustic net tinted by 'Front Color' (unlit; 'Surface Color'
        // is the lit top). The bottom is a little darker. The net wobbles and drifts with the flow, uv = world X/Y in repetitions.
        const Ogre::Real causticSize = std::max(this->frontCausticSize->getReal(), 0.1f);
        const Ogre::Vector3 flowDirectionVector = this->flowDirection->getVector3();
        // Only X and Y: the side view shows no movement along Z
        const Ogre::Vector2 causticDrift = Ogre::Vector2(flowDirectionVector.x, flowDirectionVector.y) * (this->flowSpeed->getReal() * this->totalTime);
        auto causticUv = [this, causticSize, causticDrift](Ogre::Real x, Ogre::Real y) -> Ogre::Vector2
        {
            const Ogre::Real wobbleX = 0.06f * std::sin(1.3f * y + 0.9f * this->totalTime);
            const Ogre::Real wobbleY = 0.05f * std::sin(1.1f * x - 0.7f * this->totalTime);
            return Ogre::Vector2(std::fmod((x - causticDrift.x + wobbleX) / causticSize + 0.03f * this->totalTime, 1000.0f), std::fmod((-(y - causticDrift.y) + wobbleY) / causticSize + 0.02f * this->totalTime, 1000.0f));
        };
        // 'Front Caustic Strength' scales the colour of the net: the vertex colours are floats, above 1 the bright lines of the texture shine more
        const Ogre::Real causticStrength = this->frontCausticStrength->getReal();
        const Ogre::ColourValue frontBottom(frontColour.x * 0.6f * causticStrength, frontColour.y * 0.6f * causticStrength, frontColour.z * 0.6f * causticStrength, frontColour.w);
        for (size_t i = 0; i + 1 < columnCount; ++i)
        {
            const Ogre::Real x0 = this->getColumnX(i);
            const Ogre::Real x1 = this->getColumnX(i + 1);

            Ogre::ColourValue top0 = brighten(toColour(frontColour), crest[i] * 0.15f);
            Ogre::ColourValue top1 = brighten(toColour(frontColour), crest[i + 1] * 0.15f);
            top0.r *= causticStrength;
            top0.g *= causticStrength;
            top0.b *= causticStrength;
            top1.r *= causticStrength;
            top1.g *= causticStrength;
            top1.b *= causticStrength;

            SurfaceVertex topLeft;
            SurfaceVertex topRight;
            SurfaceVertex bottomLeft;
            SurfaceVertex bottomRight;
            for (SurfaceVertex* vertex : {&topLeft, &topRight, &bottomLeft, &bottomRight})
            {
                vertex->normal = Ogre::Vector3::UNIT_Z;
                vertex->tangent = Ogre::Vector3::UNIT_X;
            }
            topLeft.position = Ogre::Vector3(x0, surfaceY[i], z);
            topRight.position = Ogre::Vector3(x1, surfaceY[i + 1], z);
            bottomLeft.position = Ogre::Vector3(x0, this->bottomY, z);
            bottomRight.position = Ogre::Vector3(x1, this->bottomY, z);
            topLeft.colour = top0;
            topRight.colour = top1;
            bottomLeft.colour = frontBottom;
            bottomRight.colour = frontBottom;
            topLeft.uv = causticUv(x0, surfaceY[i]);
            topRight.uv = causticUv(x1, surfaceY[i + 1]);
            bottomLeft.uv = causticUv(x0, this->bottomY);
            bottomRight.uv = causticUv(x1, this->bottomY);

            frontVertices.push_back(topLeft);
            frontVertices.push_back(bottomLeft);
            frontVertices.push_back(topRight);

            frontVertices.push_back(topRight);
            frontVertices.push_back(bottomLeft);
            frontVertices.push_back(bottomRight);
        }

        // 2. Top of the water: from the front edge to the back edge, one strip per row of the spring grid. Without rows the back edge
        // follows the front edge at 35 % (the old look). The idle waves fade to 35 % towards the back as well.
        // Lit: the normals follow the slope of the waves (along X from the neighbour columns, along Z from the neighbour rows).
        const size_t topRowCount = std::max(this->rowCount, static_cast<size_t>(2));
        std::vector<Ogre::Real> topRowZ(topRowCount);
        std::vector<Ogre::Real> topY(topRowCount * columnCount);
        for (size_t row = 0; row < topRowCount; ++row)
        {
            const Ogre::Real rowT = static_cast<Ogre::Real>(row) / static_cast<Ogre::Real>(topRowCount - 1);
            topRowZ[row] = 0 == row ? z : this->frontZ - (this->frontZ - this->backZ) * rowT;
            const Ogre::Real idleFactor = 1.0f - 0.65f * rowT;
            for (size_t i = 0; i < columnCount; ++i)
            {
                Ogre::Real y = surfaceY[i];
                if (row > 0)
                {
                    if (this->rowCount > 1)
                    {
                        const Ogre::Real x = this->getColumnX(i);
                        const Ogre::Real displacement = this->heights[row * columnCount + i] + this->getIdleHeight(x) * idleFactor;
                        y = this->restY + Ogre::Math::Clamp(displacement, -MAX_DISPLACEMENT, MAX_DISPLACEMENT);
                    }
                    else
                    {
                        y = this->restY + (surfaceY[i] - this->restY) * 0.35f;
                    }
                }
                topY[row * columnCount + i] = y;
            }
        }

        auto topSlopeX = [this, &topY, columnCount](size_t row, size_t i) -> Ogre::Real
        {
            const size_t left = i > 0 ? i - 1 : i;
            const size_t right = i + 1 < columnCount ? i + 1 : i;
            const Ogre::Real dx = this->getColumnX(right) - this->getColumnX(left);
            return dx > 0.0f ? (topY[row * columnCount + right] - topY[row * columnCount + left]) / dx : 0.0f;
        };
        // dy/dz, z grows towards the front (row 0)
        auto topSlopeZ = [&topY, &topRowZ, columnCount, topRowCount](size_t row, size_t i) -> Ogre::Real
        {
            const size_t front = row > 0 ? row - 1 : row;
            const size_t back = row + 1 < topRowCount ? row + 1 : row;
            const Ogre::Real dz = topRowZ[front] - topRowZ[back];
            return dz > 0.0f ? (topY[front * columnCount + i] - topY[back * columnCount + i]) / dz : 0.0f;
        };

        auto topVertex = [](Ogre::Real x, Ogre::Real y, Ogre::Real vertexZ, Ogre::Real slopeAlongX, Ogre::Real slopeAlongZ) -> SurfaceVertex
        {
            SurfaceVertex vertex;
            vertex.position = Ogre::Vector3(x, y, vertexZ);
            vertex.colour = Ogre::ColourValue::White;
            vertex.normal = Ogre::Vector3(-slopeAlongX, 1.0f, -slopeAlongZ).normalisedCopy();
            vertex.tangent = Ogre::Vector3(1.0f, slopeAlongX, 0.0f).normalisedCopy();
            // World meters: the normal map layers get their size and scrolling from the detail map offset/scale of the datablock
            vertex.uv = Ogre::Vector2(x, vertexZ);
            return vertex;
        };

        for (size_t row = 0; row + 1 < topRowCount; ++row)
        {
            const size_t backRow = row + 1;
            for (size_t i = 0; i + 1 < columnCount; ++i)
            {
                const Ogre::Real x0 = this->getColumnX(i);
                const Ogre::Real x1 = this->getColumnX(i + 1);

                const SurfaceVertex backLeft = topVertex(x0, topY[backRow * columnCount + i], topRowZ[backRow], topSlopeX(backRow, i), topSlopeZ(backRow, i));
                const SurfaceVertex backRight = topVertex(x1, topY[backRow * columnCount + i + 1], topRowZ[backRow], topSlopeX(backRow, i + 1), topSlopeZ(backRow, i + 1));
                const SurfaceVertex frontLeft = topVertex(x0, topY[row * columnCount + i], topRowZ[row], topSlopeX(row, i), topSlopeZ(row, i));
                const SurfaceVertex frontRight = topVertex(x1, topY[row * columnCount + i + 1], topRowZ[row], topSlopeX(row, i + 1), topSlopeZ(row, i + 1));

                // Own section, same triangle order as addQuad
                topVertices.push_back(backLeft);
                topVertices.push_back(frontLeft);
                topVertices.push_back(backRight);

                topVertices.push_back(backRight);
                topVertices.push_back(frontLeft);
                topVertices.push_back(frontRight);
            }
        }

        // 2b. Front sheet (waterfall), own section: the lit water over the whole front, from the surface down to the bottom, uv = world X/Y. Off: collapsed
        // quads, the vertex count stays constant.
        const bool frontSheetOn = this->frontSheet->getBool();
        const Ogre::Real sheetZ = z + 0.005f;
        for (size_t i = 0; i + 1 < columnCount; ++i)
        {
            SurfaceVertex topLeft;
            SurfaceVertex topRight;
            SurfaceVertex bottomLeft;
            SurfaceVertex bottomRight;
            const Ogre::Real x0 = this->getColumnX(i);
            const Ogre::Real x1 = true == frontSheetOn ? this->getColumnX(i + 1) : x0;
            const Ogre::Real top0 = surfaceY[i];
            const Ogre::Real top1 = true == frontSheetOn ? surfaceY[i + 1] : top0;
            const Ogre::Real bottom = true == frontSheetOn ? this->bottomY : top0;

            for (SurfaceVertex* vertex : {&topLeft, &topRight, &bottomLeft, &bottomRight})
            {
                vertex->colour = Ogre::ColourValue::White;
                vertex->normal = Ogre::Vector3::UNIT_Z;
                vertex->tangent = Ogre::Vector3::UNIT_X;
            }
            topLeft.position = Ogre::Vector3(x0, top0, sheetZ);
            topRight.position = Ogre::Vector3(x1, top1, sheetZ);
            bottomLeft.position = Ogre::Vector3(x0, bottom, sheetZ);
            bottomRight.position = Ogre::Vector3(x1, bottom, sheetZ);
            // v = -y: going down on the sheet is the same uv direction as going towards the viewer (+Z) on the top (v = z), so one offset moves
            // the water over the edge of the top and then down the sheet.
            topLeft.uv = Ogre::Vector2(x0, -top0 * WATER_SHEET_STRETCH);
            topRight.uv = Ogre::Vector2(x1, -top1 * WATER_SHEET_STRETCH);
            bottomLeft.uv = Ogre::Vector2(x0, -bottom * WATER_SHEET_STRETCH);
            bottomRight.uv = Ogre::Vector2(x1, -bottom * WATER_SHEET_STRETCH);

            sheetVertices.push_back(topLeft);
            sheetVertices.push_back(bottomLeft);
            sheetVertices.push_back(topRight);

            sheetVertices.push_back(topRight);
            sheetVertices.push_back(bottomLeft);
            sheetVertices.push_back(bottomRight);
        }

        // 3. Foam line along the front edge
        for (size_t i = 0; i + 1 < columnCount; ++i)
        {
            const Ogre::Real x0 = this->getColumnX(i);
            const Ogre::Real x1 = this->getColumnX(i + 1);
            const Ogre::Real foamZ = z + 0.01f;

            const Ogre::ColourValue colour0 = toColour(foamColour, foam[i]);
            const Ogre::ColourValue colour1 = toColour(foamColour, foam[i + 1]);

            addQuad(Ogre::Vector3(x0, surfaceY[i] + halfFoam, foamZ), Ogre::Vector3(x1, surfaceY[i + 1] + halfFoam, foamZ), Ogre::Vector3(x1, surfaceY[i + 1] - halfFoam, foamZ), Ogre::Vector3(x0, surfaceY[i] - halfFoam, foamZ), colour0, colour1,
                colour1, colour0);
        }

        // 4. Droplets: small diamonds facing the camera. Unused slots are written as invisible, collapsed quads, the vertex count must stay constant.
        for (unsigned int i = 0; i < MAX_DROPLETS; ++i)
        {
            if (i < this->droplets.size())
            {
                const Droplet& droplet = this->droplets[i];
                const Ogre::Real fade = Ogre::Math::Clamp(droplet.life / std::max(droplet.maxLife, 0.001f) * 2.0f, 0.0f, 1.0f);
                const Ogre::ColourValue colour = toColour(foamColour, fade);
                const Ogre::Vector3& p = droplet.position;
                const Ogre::Real s = droplet.size;
                // Stretched along the flight direction a little, reads as a falling drop
                const Ogre::Real stretch = 1.0f + std::min(std::abs(droplet.velocity.y) * 0.15f, 1.0f);

                addQuad(Ogre::Vector3(p.x, p.y + s * stretch, p.z), Ogre::Vector3(p.x + s, p.y, p.z), Ogre::Vector3(p.x, p.y - s * stretch, p.z), Ogre::Vector3(p.x - s, p.y, p.z), colour, colour, colour, colour);
            }
            else
            {
                const Ogre::Vector3 hidden(this->minX, this->restY, z);
                const Ogre::ColourValue invisible(0.0f, 0.0f, 0.0f, 0.0f);
                addQuad(hidden, hidden, hidden, hidden, invisible, invisible, invisible, invisible);
            }
        }
    }

    void WaterSurface2DComponent::uploadVerticesInternal(const std::vector<SurfaceVertex>& vertices, const std::vector<SurfaceVertex>& topVertices, const std::vector<SurfaceVertex>& frontVertices, const std::vector<SurfaceVertex>& sheetVertices,
        const TopLookData& topLook)
    {
        // RUNS ON RENDER THREAD (tracked closure from update())
        if (nullptr == this->manualObject || true == vertices.empty() || true == topVertices.empty() || true == frontVertices.empty() || true == sheetVertices.empty() || true == this->datablockName.empty() || true == this->topDatablockName.empty() ||
            true == this->frontDatablockName.empty() || true == this->sheetDatablockName.empty())
        {
            return;
        }

        // begin() exactly once, then beginUpdate(0) with the SAME vertex count every frame: ManualObject::position() does no bounds check on the
        // beginUpdate() path. The count only changes with 'Columns' or 'Rows', which rebuild the whole surface.
        if (false == this->manualObjectBegun)
        {
            this->manualObject->begin(this->datablockName, Ogre::OT_TRIANGLE_LIST);
        }
        else
        {
            this->manualObject->beginUpdate(0);
        }

        Ogre::uint32 index = 0;
        for (const auto& vertex : vertices)
        {
            this->manualObject->position(vertex.position);
            this->manualObject->colour(vertex.colour);
            this->manualObject->index(index++);
        }

        // Same as in the other NOWA ManualObject users (e.g. SpeechBubbleComponent): one extra index, else the geometry is a mess
        this->manualObject->index(0);

        this->manualObject->end();

        // Section 1: the top of the water, lit (Pbs) with normal maps
        if (false == this->manualObjectBegun)
        {
            this->manualObject->begin(this->topDatablockName, Ogre::OT_TRIANGLE_LIST);
        }
        else
        {
            this->manualObject->beginUpdate(1);
        }

        index = 0;
        for (const auto& vertex : topVertices)
        {
            this->manualObject->position(vertex.position);
            this->manualObject->normal(vertex.normal);
            this->manualObject->tangent(vertex.tangent);
            this->manualObject->textureCoord(vertex.uv.x, vertex.uv.y);
            this->manualObject->index(index++);
        }
        this->manualObject->index(0);

        this->manualObject->end();

        // Section 2: the water seen from the side, caustic net tinted by the vertex colours
        if (false == this->manualObjectBegun)
        {
            this->manualObject->begin(this->frontDatablockName, Ogre::OT_TRIANGLE_LIST);
        }
        else
        {
            this->manualObject->beginUpdate(2);
        }

        index = 0;
        for (const auto& vertex : frontVertices)
        {
            this->manualObject->position(vertex.position);
            this->manualObject->colour(vertex.colour);
            this->manualObject->textureCoord(vertex.uv.x, vertex.uv.y);
            this->manualObject->index(index++);
        }
        this->manualObject->index(0);

        this->manualObject->end();

        // Section 3: the front sheet (waterfall), lit like the top, own datablock with 'Front Sheet Alpha'
        if (false == this->manualObjectBegun)
        {
            this->manualObject->begin(this->sheetDatablockName, Ogre::OT_TRIANGLE_LIST);
        }
        else
        {
            this->manualObject->beginUpdate(3);
        }

        index = 0;
        for (const auto& vertex : sheetVertices)
        {
            this->manualObject->position(vertex.position);
            this->manualObject->normal(vertex.normal);
            this->manualObject->tangent(vertex.tangent);
            this->manualObject->textureCoord(vertex.uv.x, vertex.uv.y);
            this->manualObject->index(index++);
        }
        this->manualObject->index(0);

        this->manualObject->end();

        this->manualObjectBegun = true;

        // The top and the front sheet get the same look, only the transparency differs
        const bool applyMaterial = false == this->topLookApplied || false == topLook.sameMaterial(this->appliedTopLook);
        const Ogre::String* pbsDatablockNames[2] = {&this->topDatablockName, &this->sheetDatablockName};
        for (int datablockIndex = 0; datablockIndex < 2; ++datablockIndex)
        {
            Ogre::HlmsPbsDatablock* pbsDatablock = dynamic_cast<Ogre::HlmsPbsDatablock*>(Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(*pbsDatablockNames[datablockIndex]));
            if (nullptr == pbsDatablock)
            {
                continue;
            }

            // Only when a value changed: setTransparency is not for every frame
            if (true == applyMaterial)
            {
                pbsDatablock->setDiffuse(Ogre::Vector3(topLook.colour.x, topLook.colour.y, topLook.colour.z));
                // Alpha = how opaque the water is seen from above, the fresnel makes it more opaque at flat angles. The sheet uses its own alpha.
                const Ogre::Real alpha = 0 == datablockIndex ? topLook.colour.w : topLook.sheetAlpha;
                pbsDatablock->setTransparency(Ogre::Math::Clamp(alpha, 0.0f, 1.0f), Ogre::HlmsPbsDatablock::Transparent);
                pbsDatablock->setRoughness(topLook.roughness);
                pbsDatablock->setDetailNormalWeight(0, topLook.normalStrength);
                pbsDatablock->setDetailNormalWeight(1, topLook.normalStrength * 0.6f);
                pbsDatablock->setDetailMapWeight(2, topLook.foam);
            }

            // The normal map layers and the foam scroll (uv = world meters, offset in repetitions)
            for (Ogre::uint8 i = 0; i < 3; ++i)
            {
                pbsDatablock->setDetailMapOffsetScale(i, topLook.offsetScale[i]);
            }
        }
        if (true == applyMaterial)
        {
            this->appliedTopLook = topLook;
            this->topLookApplied = true;
        }
    }

    // ------------------------------------------------------------------------
    // WaterVolume coupling
    // ------------------------------------------------------------------------

    void WaterSurface2DComponent::fillShaderData(ShaderSurfaceData& shaderData, const Ogre::Vector3& cameraPosition)
    {
        shaderData.enabled = false;

        // Horizontal distance of the camera to the pool, 0 inside its X range
        Ogre::Real distance = 0.0f;
        if (cameraPosition.x < this->minX)
        {
            distance = this->minX - cameraPosition.x;
        }
        else if (cameraPosition.x > this->maxX)
        {
            distance = cameraPosition.x - this->maxX;
        }

        if (shaderOwner == this)
        {
            shaderOwnerDistance = distance;
        }
        else if (nullptr == shaderOwner || distance + 1.0f < shaderOwnerDistance)
        {
            // The closer surface takes over. The margin avoids flipping back and forth between two pools at the same distance.
            shaderOwner = this;
            shaderOwnerDistance = distance;
        }
        else
        {
            return;
        }

        shaderData.enabled = true;
        shaderData.range = Ogre::Vector4(this->minX, this->maxX, this->bottomY, this->restY);
        for (unsigned int i = 0; i < SHADER_HEIGHT_COUNT; ++i)
        {
            const Ogre::Real x = this->minX + (this->maxX - this->minX) * static_cast<Ogre::Real>(i) / static_cast<Ogre::Real>(SHADER_HEIGHT_COUNT - 1);
            shaderData.heights[i] = this->getDisplacementAt(x);
        }
    }

    void WaterSurface2DComponent::applyShaderDataInternal(const ShaderSurfaceData& shaderData, Ogre::Camera* camera)
    {
        // RUNS ON RENDER THREAD
        if (false == shaderData.enabled || nullptr == camera)
        {
            return;
        }

        if (true == this->waterVolumeMaterial.isNull())
        {
            this->waterVolumeMaterial = std::static_pointer_cast<Ogre::Material>(Ogre::MaterialManager::getSingleton().load("WaterVolume/Quad", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME));
            if (true == this->waterVolumeMaterial.isNull())
            {
                return;
            }
        }

        Ogre::Pass* pass = this->waterVolumeMaterial->getTechnique(0)->getPass(0);
        Ogre::GpuProgramParametersSharedPtr psParams = pass->getFragmentProgramParameters();

        const Ogre::Quaternion orientation = camera->getDerivedOrientation();

        // z = top of the box: the shader tells the top face of the volume (seen from above) from its front and side faces
        psParams->setNamedConstant("surfaceParams", Ogre::Vector4(1.0f, this->frontZ, this->boxTopY, 0.0f));
        psParams->setNamedConstant("surfaceRange", shaderData.range);
        // The shader rebuilds world positions from the view depth with these axes, so a pitched or rotated camera works too
        psParams->setNamedConstant("surfaceCameraRight", orientation * Ogre::Vector3::UNIT_X);
        psParams->setNamedConstant("surfaceCameraUp", orientation * Ogre::Vector3::UNIT_Y);
        psParams->setNamedConstant("surfaceCameraForward", orientation * Ogre::Vector3::NEGATIVE_UNIT_Z);
        // 64 heights as 16 float4
        psParams->setNamedConstant("surfaceHeights", shaderData.heights, SHADER_HEIGHT_COUNT / 4u, 4u);
    }

    void WaterSurface2DComponent::releaseShader(void)
    {
        if (shaderOwner != this)
        {
            return;
        }

        shaderOwner = nullptr;
        shaderOwnerDistance = 0.0f;

        // Back to the plain box top with the old fake waterline, until another surface takes over
        NOWA::GraphicsModule::RenderCommand renderCommand = []()
        {
            Ogre::MaterialPtr material = std::static_pointer_cast<Ogre::Material>(Ogre::MaterialManager::getSingleton().load("WaterVolume/Quad", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME));
            if (true == material.isNull())
            {
                return;
            }
            material->getTechnique(0)->getPass(0)->getFragmentProgramParameters()->setNamedConstant("surfaceParams", Ogre::Vector4::ZERO);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "WaterSurface2DComponent::releaseShader");
    }

    // ------------------------------------------------------------------------
    // Update
    // ------------------------------------------------------------------------

    void WaterSurface2DComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || false == this->activated->getBool() || false == this->boundsValid || nullptr == this->manualObject)
        {
            return;
        }

        this->totalTime += dt;

        this->candidateRefreshTimer -= dt;
        if (this->candidateRefreshTimer <= 0.0f)
        {
            this->refreshCandidates();
            this->candidateRefreshTimer = CANDIDATE_REFRESH_TIME;
        }

        std::vector<SplashEvent> splashEvents;
        this->trackBodies(dt, splashEvents);

        this->simulate(dt);
        this->updateDroplets(dt);
        this->updateWetness(dt);

        // Sound and Lua after all loops: a Lua closure may create or destroy game objects
        for (const auto& splashEvent : splashEvents)
        {
            if (true == splashEvent.entered)
            {
                this->playSplashSound(splashEvent.strength);
            }
            this->callSplashClosure(splashEvent);
        }

        // Camera fetched on the logic thread, only its pointer is handed to the render thread.
        // Lax 2026-12-22 (Level8 pool): the shader rebuilds the world position of every water pixel with the camera axes set here
        // (surfaceCameraRight/Up/Forward), but the position comes from the RENDERING camera (auto param cameraPosition). Here the axes always
        // came from the MainCamera, also when another camera renders (PrehistoricLax: the GameCamera, the MainCamera stands still somewhere
        // in the level, in Level8 pitched by -20 degrees). With the wrong pitch the view rays hit the box at wrong heights: the waterline test
        // cut holes into the front below the waves (Lax seen through the water) and the waves did not match the edge of the box.
        // Now the ACTIVE camera, the MainCamera only as fallback (same as WaterVolumeComponent).
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        Ogre::Vector3 cameraPosition = Ogre::Vector3::ZERO;
        if (nullptr != camera)
        {
            // Read on the logic thread like TransformComponent / BackgroundScrollComponent do, only used to pick the closest pool for the shader
            cameraPosition = camera->getDerivedPosition();
        }
        else
        {
            auto mainCameraGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(GameObjectController::MAIN_CAMERA_ID);
            if (nullptr != mainCameraGameObject)
            {
                auto cameraCompPtr = NOWA::makeStrongPtr(mainCameraGameObject->getComponent<CameraComponent>());
                if (nullptr != cameraCompPtr)
                {
                    camera = cameraCompPtr->getCamera();
                    cameraPosition = mainCameraGameObject->getPosition();
                }
            }
        }

        auto vertices = std::make_shared<std::vector<SurfaceVertex>>();
        auto topVertices = std::make_shared<std::vector<SurfaceVertex>>();
        auto frontVertices = std::make_shared<std::vector<SurfaceVertex>>();
        auto sheetVertices = std::make_shared<std::vector<SurfaceVertex>>();
        this->buildVertices(*vertices, *topVertices, *frontVertices, *sheetVertices);

        auto shaderData = std::make_shared<ShaderSurfaceData>();
        shaderData->enabled = false;
        if (nullptr != camera)
        {
            this->fillShaderData(*shaderData, cameraPosition);
        }

        // The lit water: the uv is world (X, Z) on the top and (X, -Y) on the front sheet, so +Z (towards the viewer) on the top and down on the
        // sheet are the same uv direction: v moves with Z - Y of the flow direction. A waterfall (0 -1 0) flows over the top towards the edge
        // and then down; Y + Z made the top flow away from the viewer (-Z). The two normal layers also drift slowly in other directions, so the
        // water never stands still. Offsets in repetitions, kept in [-1, 1] (precision).
        const Ogre::Vector3 direction = this->flowDirection->getVector3();
        const Ogre::Vector2 flowUv = Ogre::Vector2(direction.x, direction.z - direction.y) * (this->flowSpeed->getReal() * this->totalTime);
        const Ogre::Real bigSize = std::max(this->normalSize->getReal(), 0.1f);
        const Ogre::Real smallSize = bigSize * WATER_NORMAL_SMALL_FACTOR;
        const Ogre::Real foamSize = std::max(this->surfaceFoamSize->getReal(), 0.2f);
        auto offsetScale = [](const Ogre::Vector2& movement, Ogre::Real size) -> Ogre::Vector4
        {
            return Ogre::Vector4(std::fmod(-movement.x / size, 1.0f), std::fmod(-movement.y / size, 1.0f), 1.0f / size, 1.0f / size);
        };

        TopLookData topLook;
        topLook.colour = this->surfaceColor->getVector4();
        topLook.normalStrength = this->normalStrength->getReal();
        topLook.roughness = this->surfaceRoughness->getReal();
        topLook.foam = this->surfaceFoam->getReal();
        topLook.sheetAlpha = this->frontSheetAlpha->getReal();
        if (this->flowSpeed->getReal() > 0.001f)
        {
            topLook.offsetScale[0] = offsetScale(flowUv + Ogre::Vector2(0.12f, -0.04f) * this->totalTime, bigSize);
            topLook.offsetScale[1] = offsetScale(flowUv + Ogre::Vector2(-0.09f, 0.06f) * this->totalTime, smallSize);
            topLook.offsetScale[2] = offsetScale(flowUv + Ogre::Vector2(0.03f, 0.02f) * this->totalTime, foamSize);
        }
        else
        {
            // Still water (pool, lake): the layers only sway around their place on slow circles with different periods, so the surface lives,
            // but nothing drifts in one direction (a constant drift looked like a river, on the front sheet even like a waterfall)
            const Ogre::Real t = this->totalTime;
            topLook.offsetScale[0] = offsetScale(Ogre::Vector2(std::sin(t * 0.31f), std::cos(t * 0.23f)) * 0.35f, bigSize);
            topLook.offsetScale[1] = offsetScale(Ogre::Vector2(std::cos(t * 0.41f), -std::sin(t * 0.37f)) * 0.25f, smallSize);
            topLook.offsetScale[2] = offsetScale(Ogre::Vector2(std::sin(t * 0.17f), std::cos(t * 0.13f)) * 0.15f, foamSize);
        }

        auto closureFunction = [this, vertices, topVertices, frontVertices, sheetVertices, shaderData, camera, topLook](Ogre::Real renderDt)
        {
            this->uploadVerticesInternal(*vertices, *topVertices, *frontVertices, *sheetVertices, topLook);
            this->applyShaderDataInternal(*shaderData, camera);
        };
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(this->getUpdateClosureId(), closureFunction, false);
    }

    void WaterSurface2DComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (WaterSurface2DComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (WaterSurface2DComponent::AttrColumns() == attribute->getName())
        {
            this->setColumns(attribute->getInt());
        }
        else if (WaterSurface2DComponent::AttrRows() == attribute->getName())
        {
            this->setRows(attribute->getInt());
        }
        else if (WaterSurface2DComponent::AttrHeadroom() == attribute->getName())
        {
            this->setHeadroom(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrStiffness() == attribute->getName())
        {
            this->setStiffness(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrDamping() == attribute->getName())
        {
            this->setDamping(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrWaveSpeed() == attribute->getName())
        {
            this->setWaveSpeed(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrSplashStrength() == attribute->getName())
        {
            this->setSplashStrength(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrSplashRadius() == attribute->getName())
        {
            this->setSplashRadius(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrIdleWaveHeight() == attribute->getName())
        {
            this->setIdleWaveHeight(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrFlowSpeed() == attribute->getName())
        {
            this->setFlowSpeed(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrCategories() == attribute->getName())
        {
            this->setCategories(attribute->getString());
        }
        else if (WaterSurface2DComponent::AttrSurfaceColor() == attribute->getName())
        {
            this->setSurfaceColor(attribute->getVector4());
        }
        else if (WaterSurface2DComponent::AttrFrontColor() == attribute->getName())
        {
            this->setFrontColor(attribute->getVector4());
        }
        else if (WaterSurface2DComponent::AttrFoamColor() == attribute->getName())
        {
            this->setFoamColor(attribute->getVector4());
        }
        else if (WaterSurface2DComponent::AttrFoamWidth() == attribute->getName())
        {
            this->setFoamWidth(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrFlowDirection() == attribute->getName())
        {
            this->setFlowDirection(attribute->getVector3());
        }
        else if (WaterSurface2DComponent::AttrFrontSheet() == attribute->getName())
        {
            this->setFrontSheet(attribute->getBool());
        }
        else if (WaterSurface2DComponent::AttrFrontSheetAlpha() == attribute->getName())
        {
            this->setFrontSheetAlpha(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrNormalStrength() == attribute->getName())
        {
            this->setNormalStrength(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrNormalSize() == attribute->getName())
        {
            this->setNormalSize(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrSurfaceRoughness() == attribute->getName())
        {
            this->setSurfaceRoughness(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrSurfaceFoam() == attribute->getName())
        {
            this->setSurfaceFoam(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrSurfaceFoamSize() == attribute->getName())
        {
            this->setSurfaceFoamSize(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrFrontCausticSize() == attribute->getName())
        {
            this->setFrontCausticSize(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrFrontCausticStrength() == attribute->getName())
        {
            this->setFrontCausticStrength(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrDroplets() == attribute->getName())
        {
            this->setDroplets(attribute->getBool());
        }
        else if (WaterSurface2DComponent::AttrWetness() == attribute->getName())
        {
            this->setWetness(attribute->getBool());
        }
        else if (WaterSurface2DComponent::AttrWetRoughness() == attribute->getName())
        {
            this->setWetRoughness(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrWetClearCoat() == attribute->getName())
        {
            this->setWetClearCoat(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrWetDarkening() == attribute->getName())
        {
            this->setWetDarkening(attribute->getReal());
        }
        else if (WaterSurface2DComponent::AttrDryTime() == attribute->getName())
        {
            this->setDryTime(attribute->getReal());
        }
    }

    void WaterSurface2DComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrActivated().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrColumns().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->columns->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrRows().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->rows->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrHeadroom().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->headroom->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrStiffness().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->stiffness->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrDamping().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->damping->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrWaveSpeed().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waveSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrSplashStrength().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->splashStrength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrSplashRadius().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->splashRadius->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrIdleWaveHeight().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->idleWaveHeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrFlowSpeed().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->flowSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrCategories().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->categories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrSurfaceColor().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfaceColor->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrFrontColor().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->frontColor->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrFoamColor().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->foamColor->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrFoamWidth().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->foamWidth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrFlowDirection().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->flowDirection->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrFrontSheet().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->frontSheet->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrFrontSheetAlpha().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->frontSheetAlpha->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrNormalStrength().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->normalStrength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrNormalSize().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->normalSize->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrSurfaceRoughness().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfaceRoughness->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrSurfaceFoam().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfaceFoam->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrSurfaceFoamSize().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfaceFoamSize->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrFrontCausticSize().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->frontCausticSize->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrFrontCausticStrength().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->frontCausticStrength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrDroplets().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->dropletsEnabled->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrWetness().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wetnessEnabled->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrWetRoughness().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wetRoughness->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrWetClearCoat().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wetClearCoat->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrWetDarkening().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wetDarkening->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterSurface2DComponent::AttrDryTime().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->dryTime->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String WaterSurface2DComponent::getClassName(void) const
    {
        return "WaterSurface2DComponent";
    }

    Ogre::String WaterSurface2DComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    // ------------------------------------------------------------------------
    // Setters / getters
    // ------------------------------------------------------------------------

    void WaterSurface2DComponent::setActivated(bool activated)
    {
        const bool wasActivated = this->activated->getBool();
        this->activated->setValue(activated);

        // Only while connected (simulation running). Before, connect() creates the surface.
        if (false == this->bConnected)
        {
            return;
        }

        if (true == activated && (false == wasActivated || nullptr == this->manualObject))
        {
            this->createSurface();
        }
        else if (false == activated)
        {
            this->destroySurface();
        }
    }

    bool WaterSurface2DComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void WaterSurface2DComponent::setColumns(int columns)
    {
        columns = Ogre::Math::Clamp(columns, 16, 256);
        const bool changed = columns != this->columns->getInt();
        this->columns->setValue(columns);

        // The vertex count depends on it, so the ManualObject has to be built anew
        if (true == changed && true == this->bConnected && true == this->activated->getBool())
        {
            this->createSurface();
        }
    }

    void WaterSurface2DComponent::setRows(int rows)
    {
        rows = Ogre::Math::Clamp(rows, 1, 32);
        const bool changed = rows != this->rows->getInt();
        this->rows->setValue(rows);

        // The vertex count of the top depends on it, so the ManualObject has to be built anew
        if (true == changed && true == this->bConnected && true == this->activated->getBool())
        {
            this->createSurface();
        }
    }

    int WaterSurface2DComponent::getRows(void) const
    {
        return this->rows->getInt();
    }

    int WaterSurface2DComponent::getColumns(void) const
    {
        return this->columns->getInt();
    }

    void WaterSurface2DComponent::setHeadroom(Ogre::Real headroom)
    {
        this->headroom->setValue(Ogre::Math::Clamp(headroom, 0.0f, 5.0f));

        if (true == this->bConnected && true == this->activated->getBool())
        {
            this->createSurface();
        }
    }

    Ogre::Real WaterSurface2DComponent::getHeadroom(void) const
    {
        return this->headroom->getReal();
    }

    void WaterSurface2DComponent::setStiffness(Ogre::Real stiffness)
    {
        this->stiffness->setValue(Ogre::Math::Clamp(stiffness, 0.0f, 200.0f));
    }

    Ogre::Real WaterSurface2DComponent::getStiffness(void) const
    {
        return this->stiffness->getReal();
    }

    void WaterSurface2DComponent::setDamping(Ogre::Real damping)
    {
        this->damping->setValue(Ogre::Math::Clamp(damping, 0.0f, 20.0f));
    }

    Ogre::Real WaterSurface2DComponent::getDamping(void) const
    {
        return this->damping->getReal();
    }

    void WaterSurface2DComponent::setWaveSpeed(Ogre::Real waveSpeed)
    {
        this->waveSpeed->setValue(Ogre::Math::Clamp(waveSpeed, 0.0f, 30.0f));
    }

    Ogre::Real WaterSurface2DComponent::getWaveSpeed(void) const
    {
        return this->waveSpeed->getReal();
    }

    void WaterSurface2DComponent::setSplashStrength(Ogre::Real splashStrength)
    {
        this->splashStrength->setValue(Ogre::Math::Clamp(splashStrength, 0.0f, 5.0f));
    }

    Ogre::Real WaterSurface2DComponent::getSplashStrength(void) const
    {
        return this->splashStrength->getReal();
    }

    void WaterSurface2DComponent::setSplashRadius(Ogre::Real splashRadius)
    {
        this->splashRadius->setValue(Ogre::Math::Clamp(splashRadius, 0.05f, 10.0f));
    }

    Ogre::Real WaterSurface2DComponent::getSplashRadius(void) const
    {
        return this->splashRadius->getReal();
    }

    void WaterSurface2DComponent::setIdleWaveHeight(Ogre::Real idleWaveHeight)
    {
        this->idleWaveHeight->setValue(Ogre::Math::Clamp(idleWaveHeight, 0.0f, 1.0f));
    }

    Ogre::Real WaterSurface2DComponent::getIdleWaveHeight(void) const
    {
        return this->idleWaveHeight->getReal();
    }

    void WaterSurface2DComponent::setFlowSpeed(Ogre::Real flowSpeed)
    {
        this->flowSpeed->setValue(Ogre::Math::Clamp(flowSpeed, -20.0f, 20.0f));
    }

    Ogre::Real WaterSurface2DComponent::getFlowSpeed(void) const
    {
        return this->flowSpeed->getReal();
    }

    void WaterSurface2DComponent::setCategories(const Ogre::String& categories)
    {
        this->categories->setValue(categories);

        if (true == this->bConnected)
        {
            this->categoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(categories);
            // Picked up with the next candidate refresh
            this->candidateRefreshTimer = 0.0f;
            this->trackedRelativeY.clear();
        }
    }

    Ogre::String WaterSurface2DComponent::getCategories(void) const
    {
        return this->categories->getString();
    }

    void WaterSurface2DComponent::setSurfaceColor(const Ogre::Vector4& surfaceColor)
    {
        this->surfaceColor->setValue(surfaceColor);
    }

    Ogre::Vector4 WaterSurface2DComponent::getSurfaceColor(void) const
    {
        return this->surfaceColor->getVector4();
    }

    void WaterSurface2DComponent::setFrontColor(const Ogre::Vector4& frontColor)
    {
        this->frontColor->setValue(frontColor);
    }

    Ogre::Vector4 WaterSurface2DComponent::getFrontColor(void) const
    {
        return this->frontColor->getVector4();
    }

    void WaterSurface2DComponent::setFoamColor(const Ogre::Vector4& foamColor)
    {
        this->foamColor->setValue(foamColor);
    }

    Ogre::Vector4 WaterSurface2DComponent::getFoamColor(void) const
    {
        return this->foamColor->getVector4();
    }

    void WaterSurface2DComponent::setFoamWidth(Ogre::Real foamWidth)
    {
        this->foamWidth->setValue(Ogre::Math::Clamp(foamWidth, 0.0f, 1.0f));
    }

    Ogre::Real WaterSurface2DComponent::getFoamWidth(void) const
    {
        return this->foamWidth->getReal();
    }

    Ogre::Real WaterSurface2DComponent::getFlowSpeedX(void) const
    {
        return this->flowSpeed->getReal() * this->flowDirection->getVector3().x;
    }

    void WaterSurface2DComponent::setFlowDirection(const Ogre::Vector3& flowDirection)
    {
        Ogre::Vector3 direction = flowDirection;
        if (direction.squaredLength() < 0.000001f)
        {
            direction = Ogre::Vector3::UNIT_X;
        }
        this->flowDirection->setValue(direction.normalisedCopy());
    }

    Ogre::Vector3 WaterSurface2DComponent::getFlowDirection(void) const
    {
        return this->flowDirection->getVector3();
    }

    void WaterSurface2DComponent::setFrontSheet(bool frontSheet)
    {
        this->frontSheet->setValue(frontSheet);
    }

    bool WaterSurface2DComponent::getFrontSheet(void) const
    {
        return this->frontSheet->getBool();
    }

    void WaterSurface2DComponent::setFrontSheetAlpha(Ogre::Real frontSheetAlpha)
    {
        this->frontSheetAlpha->setValue(Ogre::Math::Clamp(frontSheetAlpha, 0.0f, 1.0f));
    }

    Ogre::Real WaterSurface2DComponent::getFrontSheetAlpha(void) const
    {
        return this->frontSheetAlpha->getReal();
    }

    void WaterSurface2DComponent::setNormalStrength(Ogre::Real normalStrength)
    {
        this->normalStrength->setValue(Ogre::Math::Clamp(normalStrength, 0.0f, 3.0f));
    }

    Ogre::Real WaterSurface2DComponent::getNormalStrength(void) const
    {
        return this->normalStrength->getReal();
    }

    void WaterSurface2DComponent::setNormalSize(Ogre::Real normalSize)
    {
        this->normalSize->setValue(Ogre::Math::Clamp(normalSize, 0.1f, 20.0f));
    }

    Ogre::Real WaterSurface2DComponent::getNormalSize(void) const
    {
        return this->normalSize->getReal();
    }

    void WaterSurface2DComponent::setSurfaceRoughness(Ogre::Real surfaceRoughness)
    {
        this->surfaceRoughness->setValue(Ogre::Math::Clamp(surfaceRoughness, 0.001f, 1.0f));
    }

    Ogre::Real WaterSurface2DComponent::getSurfaceRoughness(void) const
    {
        return this->surfaceRoughness->getReal();
    }

    void WaterSurface2DComponent::setSurfaceFoam(Ogre::Real surfaceFoam)
    {
        this->surfaceFoam->setValue(Ogre::Math::Clamp(surfaceFoam, 0.0f, 1.0f));
    }

    Ogre::Real WaterSurface2DComponent::getSurfaceFoam(void) const
    {
        return this->surfaceFoam->getReal();
    }

    void WaterSurface2DComponent::setSurfaceFoamSize(Ogre::Real surfaceFoamSize)
    {
        this->surfaceFoamSize->setValue(Ogre::Math::Clamp(surfaceFoamSize, 0.2f, 30.0f));
    }

    Ogre::Real WaterSurface2DComponent::getSurfaceFoamSize(void) const
    {
        return this->surfaceFoamSize->getReal();
    }

    void WaterSurface2DComponent::setFrontCausticSize(Ogre::Real frontCausticSize)
    {
        this->frontCausticSize->setValue(Ogre::Math::Clamp(frontCausticSize, 0.1f, 20.0f));
    }

    Ogre::Real WaterSurface2DComponent::getFrontCausticSize(void) const
    {
        return this->frontCausticSize->getReal();
    }

    void WaterSurface2DComponent::setFrontCausticStrength(Ogre::Real frontCausticStrength)
    {
        this->frontCausticStrength->setValue(Ogre::Math::Clamp(frontCausticStrength, 0.0f, 5.0f));
    }

    Ogre::Real WaterSurface2DComponent::getFrontCausticStrength(void) const
    {
        return this->frontCausticStrength->getReal();
    }

    void WaterSurface2DComponent::setDroplets(bool droplets)
    {
        this->dropletsEnabled->setValue(droplets);
        if (false == droplets)
        {
            this->droplets.clear();
        }
    }

    bool WaterSurface2DComponent::getDroplets(void) const
    {
        return this->dropletsEnabled->getBool();
    }

    void WaterSurface2DComponent::setWetness(bool wetness)
    {
        this->wetnessEnabled->setValue(wetness);
        if (false == wetness)
        {
            this->restoreAllWetness();
        }
    }

    bool WaterSurface2DComponent::getWetness(void) const
    {
        return this->wetnessEnabled->getBool();
    }

    void WaterSurface2DComponent::setWetRoughness(Ogre::Real wetRoughness)
    {
        this->wetRoughness->setValue(Ogre::Math::Clamp(wetRoughness, 0.001f, 1.0f));
    }

    Ogre::Real WaterSurface2DComponent::getWetRoughness(void) const
    {
        return this->wetRoughness->getReal();
    }

    void WaterSurface2DComponent::setWetClearCoat(Ogre::Real wetClearCoat)
    {
        this->wetClearCoat->setValue(Ogre::Math::Clamp(wetClearCoat, 0.0f, 1.0f));
    }

    Ogre::Real WaterSurface2DComponent::getWetClearCoat(void) const
    {
        return this->wetClearCoat->getReal();
    }

    void WaterSurface2DComponent::setWetDarkening(Ogre::Real wetDarkening)
    {
        this->wetDarkening->setValue(Ogre::Math::Clamp(wetDarkening, 0.0f, 1.0f));
    }

    Ogre::Real WaterSurface2DComponent::getWetDarkening(void) const
    {
        return this->wetDarkening->getReal();
    }

    void WaterSurface2DComponent::setDryTime(Ogre::Real dryTime)
    {
        this->dryTime->setValue(Ogre::Math::Clamp(dryTime, 0.1f, 120.0f));
    }

    Ogre::Real WaterSurface2DComponent::getDryTime(void) const
    {
        return this->dryTime->getReal();
    }

    // Lua registration part

    WaterSurface2DComponent* getWaterSurface2DComponent(GameObject* gameObject)
    {
        return makeStrongPtr<WaterSurface2DComponent>(gameObject->getComponent<WaterSurface2DComponent>()).get();
    }

    WaterSurface2DComponent* getWaterSurface2DComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<WaterSurface2DComponent>(gameObject->getComponentFromName<WaterSurface2DComponent>(name)).get();
    }

    void WaterSurface2DComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<WaterSurface2DComponent, GameObjectComponent>("WaterSurface2DComponent")
                .def("setActivated", &WaterSurface2DComponent::setActivated)
                .def("isActivated", &WaterSurface2DComponent::isActivated)
                .def("splash", &WaterSurface2DComponent::splash)
                .def("getSurfaceHeightAt", &WaterSurface2DComponent::getSurfaceHeightAt)
                .def("getRestingLevel", &WaterSurface2DComponent::getRestingLevel)
                .def("setGameObjectWetness", &WaterSurface2DComponent::setGameObjectWetness)
                .def("getGameObjectWetness", &WaterSurface2DComponent::getGameObjectWetness)
                .def("reactOnSplash", &WaterSurface2DComponent::reactOnSplash)
                .def("setStiffness", &WaterSurface2DComponent::setStiffness)
                .def("getStiffness", &WaterSurface2DComponent::getStiffness)
                .def("setDamping", &WaterSurface2DComponent::setDamping)
                .def("getDamping", &WaterSurface2DComponent::getDamping)
                .def("setWaveSpeed", &WaterSurface2DComponent::setWaveSpeed)
                .def("getWaveSpeed", &WaterSurface2DComponent::getWaveSpeed)
                .def("setSplashStrength", &WaterSurface2DComponent::setSplashStrength)
                .def("getSplashStrength", &WaterSurface2DComponent::getSplashStrength)
                .def("setIdleWaveHeight", &WaterSurface2DComponent::setIdleWaveHeight)
                .def("getIdleWaveHeight", &WaterSurface2DComponent::getIdleWaveHeight)
                .def("setFlowSpeed", &WaterSurface2DComponent::setFlowSpeed)
                .def("setFlowDirection", &WaterSurface2DComponent::setFlowDirection)
                .def("getFlowDirection", &WaterSurface2DComponent::getFlowDirection)
                .def("setFrontSheet", &WaterSurface2DComponent::setFrontSheet)
                .def("getFrontSheet", &WaterSurface2DComponent::getFrontSheet)
                .def("setFrontSheetAlpha", &WaterSurface2DComponent::setFrontSheetAlpha)
                .def("getFrontSheetAlpha", &WaterSurface2DComponent::getFrontSheetAlpha)
                .def("setSurfaceFoam", &WaterSurface2DComponent::setSurfaceFoam)
                .def("getSurfaceFoam", &WaterSurface2DComponent::getSurfaceFoam)
                .def("getFlowSpeed", &WaterSurface2DComponent::getFlowSpeed)
                .def("setDroplets", &WaterSurface2DComponent::setDroplets)
                .def("getDroplets", &WaterSurface2DComponent::getDroplets)
                .def("setWetness", &WaterSurface2DComponent::setWetness)
                .def("getWetness", &WaterSurface2DComponent::getWetness)
                .def("setDryTime", &WaterSurface2DComponent::setDryTime)
                .def("getDryTime", &WaterSurface2DComponent::getDryTime)];

        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "class inherits GameObjectComponent", WaterSurface2DComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setActivated(bool activated)", "Sets whether the water surface is active.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "bool isActivated()", "Gets whether the water surface is active.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void splash(float x, float strength)",
            "Lets the surface splash at the given world X position. Strength is roughly the falling speed in m/s (1 = a drop, 10 = a heavy body).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "float getSurfaceHeightAt(float x)", "Gets the world Y of the moving surface at the given world X, e.g. to let something float on it.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "float getRestingLevel()", "Gets the world Y of the resting water level.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setGameObjectWetness(GameObject gameObject, float wetness)",
            "Sets how wet the game object is (0 = dry, 1 = soaking wet). It dries as usual afterwards. Requires DatablockPbsComponents on it.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "float getGameObjectWetness(GameObject gameObject)", "Gets how wet the game object is (0 = dry, 1 = soaking wet).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void reactOnSplash(func closure, GameObject gameObject, float strength, bool entered)",
            "Called on every splash of a watched game object. 'entered' is true when it fell into the water and false when it came out. E.g. for particles or a sound per body.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setStiffness(float stiffness)", "Sets how strongly the surface is pulled back to the resting level.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "float getStiffness()", "Gets the stiffness.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setDamping(float damping)", "Sets how fast the waves calm down.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "float getDamping()", "Gets the damping.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setWaveSpeed(float waveSpeed)", "Sets how fast the waves run to the sides in m/s.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "float getWaveSpeed()", "Gets the wave speed.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setSplashStrength(float splashStrength)", "Sets how much of the falling speed of a body goes into the surface.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "float getSplashStrength()", "Gets the splash strength.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setIdleWaveHeight(float height)", "Sets the height of the small waves, which keep the water moving. 0 = calm water.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "float getIdleWaveHeight()", "Gets the idle wave height.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setFlowSpeed(float flowSpeed)", "Sets the flow speed in m/s along the flow direction. Negative values flow the other way.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "float getFlowSpeed()", "Gets the flow speed.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setFlowDirection(Vector3 direction)", "Sets the direction in which the water flows with the flow speed, e.g. Vector3(0, -1, 0) for a waterfall.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "Vector3 getFlowDirection()", "Gets the flow direction (normalised).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setFrontSheet(bool frontSheet)", "Sets whether the lit, flowing water is drawn over the whole front of the volume (waterfall).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "bool getFrontSheet()", "Gets whether the front sheet is drawn.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setFrontSheetAlpha(float frontSheetAlpha)", "Sets the opacity of the front sheet (0 - 1).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "float getFrontSheetAlpha()", "Gets the opacity of the front sheet.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setSurfaceFoam(float amount)", "Sets how much foam floats on the lit water (0 = none, 1 = much).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "float getSurfaceFoam()", "Gets the amount of foam on the lit water.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setDroplets(bool droplets)", "Sets whether droplets fly on splashes and drip from wet bodies.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "bool getDroplets()", "Gets whether droplets are used.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setWetness(bool wetness)", "Sets whether bodies get wet in the water. False dries all of them at once.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "bool getWetness()", "Gets whether bodies get wet in the water.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "void setDryTime(float seconds)", "Sets the seconds until a body is dry again after leaving the water.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterSurface2DComponent", "float getDryTime()", "Gets the dry time in seconds.");

        gameObjectClass.def("getWaterSurface2DComponentFromName", &getWaterSurface2DComponentFromName);
        gameObjectClass.def("getWaterSurface2DComponent", (WaterSurface2DComponent * (*)(GameObject*)) & getWaterSurface2DComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "WaterSurface2DComponent getWaterSurface2DComponent()", "Gets the component. This can be used if the game object has this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "WaterSurface2DComponent getWaterSurface2DComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castWaterSurface2DComponent", &GameObjectController::cast<WaterSurface2DComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "WaterSurface2DComponent castWaterSurface2DComponent(WaterSurface2DComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool WaterSurface2DComponent::canStaticAddComponent(GameObject* gameObject)
    {
        auto waterSurfaceCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<WaterSurface2DComponent>());
        if (nullptr == waterSurfaceCompPtr)
        {
            return true;
        }

        return false;
    }

}; // namespace end
