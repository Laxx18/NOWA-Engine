#include "NOWAPrecompiled.h"
#include "CloudsComponent.h"
#include "gameobject/CameraComponent.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/LightDirectionalComponent.h"
#include "gameobject/WorkspaceComponents.h"
#include "main/AppStateManager.h"
#include "main/EventManager.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"
#include "OgreStagingTexture.h"
#include "OgreTextureBox.h"
#include "OgreTextureGpuManager.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace
{
    // -----------------------------------------------------------------------
    // CPU noise for the two 3D textures (generated once per application)
    // -----------------------------------------------------------------------

    const Ogre::uint32 SHAPE_NOISE_SIZE = 64u;
    const Ogre::uint32 DETAIL_NOISE_SIZE = 32u;
    const char* SHAPE_NOISE_NAME = "NOWA_CloudsShapeNoise";
    const char* DETAIL_NOISE_NAME = "NOWA_CloudsDetailNoise";

    inline Ogre::uint32 cloudHash(Ogre::uint32 x)
    {
        x ^= x >> 16;
        x *= 0x7feb352dU;
        x ^= x >> 15;
        x *= 0x846ca68bU;
        x ^= x >> 16;
        return x;
    }

    inline Ogre::uint32 cloudHash3(int x, int y, int z, Ogre::uint32 seed)
    {
        Ogre::uint32 h = cloudHash(static_cast<Ogre::uint32>(z) * 83492791U ^ seed);
        h = cloudHash(static_cast<Ogre::uint32>(y) * 19349663U ^ h);
        return cloudHash(static_cast<Ogre::uint32>(x) * 73856093U ^ h);
    }

    inline float hashToFloat(Ogre::uint32 h)
    {
        return static_cast<float>(h & 0x00FFFFFFU) / 16777215.0f;
    }

    inline int wrapIndex(int i, int period)
    {
        const int r = i % period;
        return r < 0 ? r + period : r;
    }

    inline float saturate(float v)
    {
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }

    /**
     * Tileable Worley (cellular) noise. p in [0, 1) tiles, period = cells per tile.
     * Returns 1 - distance to the nearest feature point, so 1 = in the middle of a cell blob.
     */
    float worleyTileable(float px, float py, float pz, int period, Ogre::uint32 seed)
    {
        const float x = px * static_cast<float>(period);
        const float y = py * static_cast<float>(period);
        const float z = pz * static_cast<float>(period);
        const int cx = static_cast<int>(std::floor(x));
        const int cy = static_cast<int>(std::floor(y));
        const int cz = static_cast<int>(std::floor(z));

        float minDistSq = 10.0f;
        for (int dz = -1; dz <= 1; ++dz)
        {
            for (int dy = -1; dy <= 1; ++dy)
            {
                for (int dx = -1; dx <= 1; ++dx)
                {
                    const int nx = cx + dx;
                    const int ny = cy + dy;
                    const int nz = cz + dz;
                    // The feature point comes from the wrapped cell, the distance is measured to the unwrapped one: seamless tiling.
                    const Ogre::uint32 h = cloudHash3(wrapIndex(nx, period), wrapIndex(ny, period), wrapIndex(nz, period), seed);
                    const float fx = static_cast<float>(nx) + hashToFloat(h) - x;
                    const float fy = static_cast<float>(ny) + hashToFloat(cloudHash(h ^ 0x68bc21ebU)) - y;
                    const float fz = static_cast<float>(nz) + hashToFloat(cloudHash(h ^ 0x02e5be93U)) - z;
                    const float distSq = fx * fx + fy * fy + fz * fz;
                    if (distSq < minDistSq)
                    {
                        minDistSq = distSq;
                    }
                }
            }
        }
        return 1.0f - std::min(std::sqrt(minDistSq), 1.0f);
    }

    inline float gradientDot(int ix, int iy, int iz, int period, Ogre::uint32 seed, float fx, float fy, float fz)
    {
        static const float gradients[12][3] = {{1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0}, {1, 0, 1}, {-1, 0, 1}, {1, 0, -1}, {-1, 0, -1}, {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1}};
        const Ogre::uint32 h = cloudHash3(wrapIndex(ix, period), wrapIndex(iy, period), wrapIndex(iz, period), seed) % 12u;
        return gradients[h][0] * fx + gradients[h][1] * fy + gradients[h][2] * fz;
    }

    inline float quinticFade(float t)
    {
        return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    }

    inline float lerpf(float a, float b, float t)
    {
        return a + (b - a) * t;
    }

    /**
     * Tileable gradient (Perlin) noise, p in [0, 1) tiles, period = lattice cells per tile. Result about -1..1.
     */
    float perlinTileable(float px, float py, float pz, int period, Ogre::uint32 seed)
    {
        const float x = px * static_cast<float>(period);
        const float y = py * static_cast<float>(period);
        const float z = pz * static_cast<float>(period);
        const int ix = static_cast<int>(std::floor(x));
        const int iy = static_cast<int>(std::floor(y));
        const int iz = static_cast<int>(std::floor(z));
        const float fx = x - static_cast<float>(ix);
        const float fy = y - static_cast<float>(iy);
        const float fz = z - static_cast<float>(iz);

        const float n000 = gradientDot(ix, iy, iz, period, seed, fx, fy, fz);
        const float n100 = gradientDot(ix + 1, iy, iz, period, seed, fx - 1.0f, fy, fz);
        const float n010 = gradientDot(ix, iy + 1, iz, period, seed, fx, fy - 1.0f, fz);
        const float n110 = gradientDot(ix + 1, iy + 1, iz, period, seed, fx - 1.0f, fy - 1.0f, fz);
        const float n001 = gradientDot(ix, iy, iz + 1, period, seed, fx, fy, fz - 1.0f);
        const float n101 = gradientDot(ix + 1, iy, iz + 1, period, seed, fx - 1.0f, fy, fz - 1.0f);
        const float n011 = gradientDot(ix, iy + 1, iz + 1, period, seed, fx, fy - 1.0f, fz - 1.0f);
        const float n111 = gradientDot(ix + 1, iy + 1, iz + 1, period, seed, fx - 1.0f, fy - 1.0f, fz - 1.0f);

        const float u = quinticFade(fx);
        const float v = quinticFade(fy);
        const float w = quinticFade(fz);

        const float nx00 = lerpf(n000, n100, u);
        const float nx10 = lerpf(n010, n110, u);
        const float nx01 = lerpf(n001, n101, u);
        const float nx11 = lerpf(n011, n111, u);
        return lerpf(lerpf(nx00, nx10, v), lerpf(nx01, nx11, v), w);
    }

    inline Ogre::uint8 toByte(float v)
    {
        return static_cast<Ogre::uint8>(saturate(v) * 255.0f + 0.5f);
    }

    /**
     * Shape noise, RGBA8:
     *   R = Perlin-Worley (Perlin fbm remapped by the low Worley fbm), the base cloud shape
     *   G, B, A = Worley fbm at increasing frequencies, used to carve the base shape
     */
    void generateShapeNoise(std::vector<Ogre::uint8>& data)
    {
        const Ogre::uint32 size = SHAPE_NOISE_SIZE;
        data.resize(static_cast<size_t>(size) * size * size * 4u);

        size_t index = 0;
        for (Ogre::uint32 z = 0; z < size; ++z)
        {
            for (Ogre::uint32 y = 0; y < size; ++y)
            {
                for (Ogre::uint32 x = 0; x < size; ++x)
                {
                    const float px = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
                    const float py = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
                    const float pz = (static_cast<float>(z) + 0.5f) / static_cast<float>(size);

                    const float w4 = worleyTileable(px, py, pz, 4, 11u);
                    const float w8 = worleyTileable(px, py, pz, 8, 23u);
                    const float w16 = worleyTileable(px, py, pz, 16, 37u);
                    const float w32 = worleyTileable(px, py, pz, 32, 51u);
                    const float w64 = worleyTileable(px, py, pz, 64, 67u);

                    const float g = w4 * 0.625f + w8 * 0.25f + w16 * 0.125f;
                    const float b = w8 * 0.625f + w16 * 0.25f + w32 * 0.125f;
                    const float a = w16 * 0.625f + w32 * 0.25f + w64 * 0.125f;

                    float perlin = perlinTileable(px, py, pz, 4, 101u) * 1.0f + perlinTileable(px, py, pz, 8, 103u) * 0.5f + perlinTileable(px, py, pz, 16, 107u) * 0.25f;
                    perlin = saturate((perlin / 1.75f) * 0.9f + 0.5f);

                    // Remap Perlin into the range [worley, 1]: billowy Perlin blobs with cellular structure.
                    const float r = g + perlin * (1.0f - g);

                    data[index++] = toByte(r);
                    data[index++] = toByte(g);
                    data[index++] = toByte(b);
                    data[index++] = toByte(a);
                }
            }
        }
    }

    /**
     * Detail noise, RGBA8: R, G, B = Worley fbm at increasing frequencies, A unused.
     */
    void generateDetailNoise(std::vector<Ogre::uint8>& data)
    {
        const Ogre::uint32 size = DETAIL_NOISE_SIZE;
        data.resize(static_cast<size_t>(size) * size * size * 4u);

        size_t index = 0;
        for (Ogre::uint32 z = 0; z < size; ++z)
        {
            for (Ogre::uint32 y = 0; y < size; ++y)
            {
                for (Ogre::uint32 x = 0; x < size; ++x)
                {
                    const float px = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
                    const float py = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
                    const float pz = (static_cast<float>(z) + 0.5f) / static_cast<float>(size);

                    const float w4 = worleyTileable(px, py, pz, 4, 211u);
                    const float w8 = worleyTileable(px, py, pz, 8, 223u);
                    const float w16 = worleyTileable(px, py, pz, 16, 227u);
                    const float w32 = worleyTileable(px, py, pz, 32, 229u);

                    data[index++] = toByte(w4 * 0.625f + w8 * 0.25f + w16 * 0.125f);
                    data[index++] = toByte(w8 * 0.625f + w16 * 0.25f + w32 * 0.125f);
                    data[index++] = toByte(w16 * 0.75f + w32 * 0.25f);
                    data[index++] = 255u;
                }
            }
        }
    }

    /**
     * Creates a resident RGBA8 3D texture and uploads the data. Render thread only.
     */
    Ogre::TextureGpu* createVolumeTexture(const Ogre::String& textureName, Ogre::uint32 size, const std::vector<Ogre::uint8>& data)
    {
        Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();

        Ogre::TextureGpu* texture = textureManager->createTexture(textureName, Ogre::GpuPageOutStrategy::SaveToSystemRam, Ogre::TextureFlags::ManualTexture, Ogre::TextureTypes::Type3D);
        texture->setResolution(size, size, size);
        texture->setPixelFormat(Ogre::PFG_RGBA8_UNORM);
        texture->_transitionTo(Ogre::GpuResidency::Resident, (Ogre::uint8*)0);
        texture->_setNextResidencyStatus(Ogre::GpuResidency::Resident);

        Ogre::StagingTexture* stagingTexture = textureManager->getStagingTexture(size, size, size, 1u, texture->getPixelFormat());
        stagingTexture->startMapRegion();
        Ogre::TextureBox texBox = stagingTexture->mapRegion(size, size, size, 1u, texture->getPixelFormat());

        const size_t rowBytes = static_cast<size_t>(size) * 4u;
        for (Ogre::uint32 z = 0; z < size; ++z)
        {
            for (Ogre::uint32 y = 0; y < size; ++y)
            {
                Ogre::uint8* dst = reinterpret_cast<Ogre::uint8*>(texBox.at(0, y, z));
                const Ogre::uint8* src = data.data() + (static_cast<size_t>(z) * size + y) * rowBytes;
                memcpy(dst, src, rowBytes);
            }
        }

        stagingTexture->stopMapRegion();
        stagingTexture->upload(texBox, texture, 0, 0, 0, true);
        texture->notifyDataIsReady();

        textureManager->removeStagingTexture(stagingTexture);

        return texture;
    }
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    CloudsComponent::CloudsComponent() :
        CompositorEffectBaseComponent(),
        name("CloudsComponent"),
        cloudsPass(nullptr),
        temporalPass(nullptr),
        compositePass(nullptr),
        temporalState(std::make_shared<TemporalState>()),
        historyResetCount(0),
        cameraWarningLogged(false),
        runtimeCoverage(0.45f),
        fadeTargetCoverage(0.45f),
        fadeCoverageSpeed(0.0f),
        windOffsetX(0.0),
        windOffsetZ(0.0),
        evolutionOffset(0.0),
        mode(new Variant(CloudsComponent::AttrMode(), {"Volumetric", "Sky Plane"}, this->attributes)),
        bottomHeight(new Variant(CloudsComponent::AttrBottomHeight(), 300.0f, this->attributes)),
        topHeight(new Variant(CloudsComponent::AttrTopHeight(), 700.0f, this->attributes)),
        coverage(new Variant(CloudsComponent::AttrCoverage(), 0.45f, this->attributes)),
        cloudType(new Variant(CloudsComponent::AttrCloudType(), 0.7f, this->attributes)),
        density(new Variant(CloudsComponent::AttrDensity(), 0.06f, this->attributes)),
        billow(new Variant(CloudsComponent::AttrBillow(), 0.6f, this->attributes)),
        shapeSize(new Variant(CloudsComponent::AttrShapeSize(), 1200.0f, this->attributes)),
        detailSize(new Variant(CloudsComponent::AttrDetailSize(), 250.0f, this->attributes)),
        weatherSize(new Variant(CloudsComponent::AttrWeatherSize(), 6000.0f, this->attributes)),
        windDirection(new Variant(CloudsComponent::AttrWindDirection(), Ogre::Vector2(1.0f, 0.3f), this->attributes)),
        windSpeed(new Variant(CloudsComponent::AttrWindSpeed(), 8.0f, this->attributes)),
        evolutionSpeed(new Variant(CloudsComponent::AttrEvolutionSpeed(), 3.0f, this->attributes)),
        lightGameObjectId(new Variant(CloudsComponent::AttrLightGameObjectId(), static_cast<unsigned long>(0), this->attributes, true)),
        silverLining(new Variant(CloudsComponent::AttrSilverLining(), 0.6f, this->attributes)),
        ambientStrength(new Variant(CloudsComponent::AttrAmbientStrength(), 1.0f, this->attributes)),
        brightness(new Variant(CloudsComponent::AttrBrightness(), 1.0f, this->attributes)),
        cloudColor(new Variant(CloudsComponent::AttrCloudColor(), Ogre::Vector3(1.0f, 1.0f, 1.0f), this->attributes)),
        marchSteps(new Variant(CloudsComponent::AttrMarchSteps(), 32, this->attributes)),
        lightSteps(new Variant(CloudsComponent::AttrLightSteps(), 4, this->attributes)),
        maxDistance(new Variant(CloudsComponent::AttrMaxDistance(), 12000.0f, this->attributes)),
        horizonFade(new Variant(CloudsComponent::AttrHorizonFade(), 0.35f, this->attributes)),
        temporalBlend(new Variant(CloudsComponent::AttrTemporalBlend(), 0.9f, this->attributes)),
        planetOnly(new Variant(CloudsComponent::AttrPlanetOnly(), false, this->attributes))
    {
        this->effectName = "Clouds";

        this->bottomHeight->setConstraints(-100000.0f, 100000.0f);
        this->topHeight->setConstraints(-100000.0f, 100000.0f);
        this->coverage->setConstraints(0.0f, 1.0f);
        this->cloudType->setConstraints(0.0f, 1.0f);
        this->density->setConstraints(0.0f, 1.0f);
        this->billow->setConstraints(0.0f, 1.0f);
        this->shapeSize->setConstraints(1.0f, 100000.0f);
        this->detailSize->setConstraints(1.0f, 100000.0f);
        this->weatherSize->setConstraints(1.0f, 1000000.0f);
        this->windSpeed->setConstraints(0.0f, 1000.0f);
        this->evolutionSpeed->setConstraints(0.0f, 1000.0f);
        this->silverLining->setConstraints(0.0f, 1.0f);
        this->ambientStrength->setConstraints(0.0f, 10.0f);
        this->brightness->setConstraints(0.0f, 100.0f);
        this->marchSteps->setConstraints(8, 128);
        this->lightSteps->setConstraints(0, 8);
        this->maxDistance->setConstraints(10.0f, 1000000.0f);
        this->horizonFade->setConstraints(0.0f, 1.0f);
        this->temporalBlend->setConstraints(0.0f, 0.97f);

        this->mode->setDescription("Volumetric: full ray march through the cloud layer (3D clouds, you can fly through them). "
                                   "Sky Plane: one sample on the cloud bottom plane, very cheap (2.5D games, Steam Deck).");
        this->bottomHeight->setDescription("World space height where the cloud layer starts.");
        this->topHeight->setDescription("World space height where the cloud layer ends. Must be above 'Bottom Height'.");
        this->coverage->setDescription("How much of the sky is covered. 0 = clear sky, 1 = overcast.");
        this->cloudType->setDescription("0 = flat stratus, 0.5 = stratocumulus, 1 = tall cumulus towers.");
        this->density->setDescription("Extinction per world unit at full cloud density. Higher values give thicker clouds with darker cores, e.g. 0.02 light, 0.1 thick.");
        this->billow->setDescription("How strongly the detail noise erodes the cloud edges. 0 = smooth blobs, 1 = strong billows.");
        this->shapeSize->setDescription("World units after which the 3D shape noise repeats. Bigger values give bigger clouds.");
        this->detailSize->setDescription("World units after which the 3D detail noise repeats. Smaller values give finer edges.");
        this->weatherSize->setDescription("World units of the coverage (weather) map. Bigger values give larger cloud fields and larger gaps between them.");
        this->windDirection->setDescription("Direction of the wind in world XZ (x = X, y = Z).");
        this->windSpeed->setDescription("World units per second the clouds drift.");
        this->evolutionSpeed->setDescription("How fast the clouds change their shape while drifting.");
        this->lightGameObjectId->setDescription("Game object id of the sun (LightDirectionalComponent). 0 = main light. The light colour, power and direction are used every frame.");
        this->silverLining->setDescription("Bright cloud edges when looking toward the sun (forward scattering). 0 = none, 1 = strong.");
        this->ambientStrength->setDescription("How much ambient (sky) light of the scene the clouds get. Brightens the shadowed sides.");
        this->brightness->setDescription("Overall brightness multiplier of the cloud light.");
        this->cloudColor->setDescription("Colour (albedo) of the clouds.");
        this->cloudColor->addUserData(GameObject::AttrActionColorDialog());
        this->marchSteps->setDescription("Ray march steps through the cloud layer per pixel (Volumetric only). More steps are smoother but cost performance, e.g. 24 on the Steam Deck, 48 on a desktop.");
        this->lightSteps->setDescription("Steps toward the sun per cloud sample for the self shadowing. 0 = no self shadowing (cheapest).");
        this->maxDistance->setDescription("Camera distance up to which clouds are drawn.");
        this->horizonFade->setDescription("Fraction of 'Max Distance' over which the clouds fade out toward the horizon.");
        this->temporalBlend->setDescription("The clouds are marched at half resolution with a different start every frame. Share of the last frames "
                                            "(reprojected with the camera motion): 0 = only the current frame (grainy with few steps), 0.9 = smooth, max 0.97. "
                                            "Allows fewer 'March Steps', e.g. 16-24 on the Steam Deck.");
        this->planetOnly->setDescription("Universe scenes (UniversumComponent): clouds only as a shell around the nearest planet with clouds, never the flat "
                                         "world-Y layer between 'Bottom Height' and 'Top Height' (which would hang in space or fill the editor view). "
                                         "Bottom, top and coverage then come from the planet (ProceduralPlanetComponent).");
    }

    CloudsComponent::~CloudsComponent(void)
    {
        this->cloudsPass = nullptr;
    }

    const Ogre::String& CloudsComponent::getName() const
    {
        return this->name;
    }

    void CloudsComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<CloudsComponent>(CloudsComponent::getStaticClassId(), CloudsComponent::getStaticClassName());
    }

    void CloudsComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool CloudsComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        // Read by name in any order, so later phases can add attributes without breaking older scenes.
        while (nullptr != propertyElement)
        {
            const Ogre::String attributeName = XMLConverter::getAttrib(propertyElement, "name");

            if (attributeName == AttrMode())
            {
                this->mode->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            }
            else if (attributeName == AttrBottomHeight())
            {
                this->bottomHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrTopHeight())
            {
                this->topHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrCoverage())
            {
                this->coverage->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrCloudType())
            {
                this->cloudType->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrDensity())
            {
                this->density->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrBillow())
            {
                this->billow->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrShapeSize())
            {
                this->shapeSize->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrDetailSize())
            {
                this->detailSize->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrWeatherSize())
            {
                this->weatherSize->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrWindDirection())
            {
                this->windDirection->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            }
            else if (attributeName == AttrWindSpeed())
            {
                this->windSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrEvolutionSpeed())
            {
                this->evolutionSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrLightGameObjectId())
            {
                this->lightGameObjectId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            }
            else if (attributeName == AttrSilverLining())
            {
                this->silverLining->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrAmbientStrength())
            {
                this->ambientStrength->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrBrightness())
            {
                this->brightness->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrCloudColor())
            {
                this->cloudColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            }
            else if (attributeName == AttrMarchSteps())
            {
                this->marchSteps->setValue(XMLConverter::getAttribInt(propertyElement, "data"));
            }
            else if (attributeName == AttrLightSteps())
            {
                this->lightSteps->setValue(XMLConverter::getAttribInt(propertyElement, "data"));
            }
            else if (attributeName == AttrMaxDistance())
            {
                this->maxDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrHorizonFade())
            {
                this->horizonFade->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrTemporalBlend())
            {
                this->temporalBlend->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (attributeName == AttrPlanetOnly())
            {
                this->planetOnly->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            }
            else
            {
                break;
            }
            propertyElement = propertyElement->next_sibling("property");
        }

        this->runtimeCoverage = this->coverage->getReal();
        this->fadeTargetCoverage = this->runtimeCoverage;

        return success;
    }

    GameObjectCompPtr CloudsComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CloudsComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CloudsComponent] Init component for game object: " + this->gameObjectPtr->getName());

        // The MSAA variant is picked in enableEffect, as soon as the workspace is known.
        this->resolvePass(this->isWorkspaceMsaa());
        if (nullptr == this->cloudsPass)
        {
            return false;
        }

        this->createNoiseTextures();

        this->runtimeCoverage = this->coverage->getReal();
        this->fadeTargetCoverage = this->runtimeCoverage;
        this->fadeCoverageSpeed = 0.0f;

        return success;
    }

    bool CloudsComponent::connect(void)
    {
        bool success = CompositorEffectBaseComponent::connect();

        this->cameraWarningLogged = false;
        // The history of the editor frames must not be blended into the first simulated frame.
        ++this->historyResetCount;
        this->runtimeCoverage = this->coverage->getReal();
        this->fadeTargetCoverage = this->runtimeCoverage;
        this->fadeCoverageSpeed = 0.0f;

        return success;
    }

    bool CloudsComponent::disconnect(void)
    {
        bool success = CompositorEffectBaseComponent::disconnect();

        ++this->historyResetCount;

        // Back to the attribute value, a fade from Lua must not stay in the editor.
        this->runtimeCoverage = this->coverage->getReal();
        this->fadeTargetCoverage = this->runtimeCoverage;
        this->fadeCoverageSpeed = 0.0f;

        return success;
    }

    void CloudsComponent::onRemoveComponent(void)
    {
        CompositorEffectBaseComponent::onRemoveComponent();

        Ogre::String closureId = this->gameObjectPtr->getName() + this->getClassName() + "::update";
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(closureId);
    }

    bool CloudsComponent::isWorkspaceMsaa(void) const
    {
        GameObjectPtr workspaceGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->workspaceGameObjectId->getULong());
        if (nullptr == workspaceGameObjectPtr)
        {
            return false;
        }
        auto workspaceCompPtr = NOWA::makeStrongPtr(workspaceGameObjectPtr->getComponent<WorkspaceBaseComponent>());
        if (nullptr == workspaceCompPtr)
        {
            return false;
        }
        // Same as msaaLevel of the workspace: with MSAA its depthTexture is multisampled.
        return true == workspaceCompPtr->getUseMSAA() && workspaceCompPtr->getMSAA() > 1;
    }

    void CloudsComponent::resolvePass(bool msaa)
    {
        const Ogre::String materialName = (true == msaa) ? "Postprocess/CloudsMsaa" : "Postprocess/Clouds";
        this->cloudsMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName);

        if (true == this->cloudsMaterial.isNull())
        {
            this->cloudsPass = nullptr;
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CloudsComponent] Material not found: '" + materialName + "'");
            return;
        }

        this->cloudsPass = this->cloudsMaterial->getTechnique(0)->getPass(0);

        // Temporal accumulation and composite of the half-resolution clouds (see CloudsCompositorNode.compositor)
        this->temporalPass = nullptr;
        this->compositePass = nullptr;
        Ogre::MaterialPtr temporalMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName("Postprocess/CloudsTemporal");
        if (false == temporalMaterial.isNull())
        {
            this->temporalPass = temporalMaterial->getTechnique(0)->getPass(0);
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CloudsComponent] Material not found: 'Postprocess/CloudsTemporal'");
        }

        const Ogre::String compositeMaterialName = (true == msaa) ? "Postprocess/CloudsCompositeMsaa" : "Postprocess/CloudsComposite";
        Ogre::MaterialPtr compositeMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName(compositeMaterialName);
        if (false == compositeMaterial.isNull())
        {
            this->compositePass = compositeMaterial->getTechnique(0)->getPass(0);
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CloudsComponent] Material not found: '" + compositeMaterialName + "'");
        }
    }

    Ogre::Camera* CloudsComponent::resolveCamera(void) const
    {
        // Every frame from the workspace game object, not the cached camera: that is cleared in disconnect and only set again when
        // the workspace enables the effect.
        GameObjectPtr workspaceGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->workspaceGameObjectId->getULong());
        if (nullptr == workspaceGameObjectPtr)
        {
            return nullptr;
        }
        auto cameraCompPtr = NOWA::makeStrongPtr(workspaceGameObjectPtr->getComponent<CameraComponent>());
        if (nullptr == cameraCompPtr)
        {
            return nullptr;
        }
        return cameraCompPtr->getCamera();
    }

    Ogre::Light* CloudsComponent::resolveSunLight(void) const
    {
        unsigned long id = this->lightGameObjectId->getULong();
        if (0 == id)
        {
            id = GameObjectController::MAIN_LIGHT_ID;
        }

        GameObjectPtr lightGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(id);
        if (nullptr == lightGameObjectPtr)
        {
            return nullptr;
        }
        auto lightCompPtr = NOWA::makeStrongPtr(lightGameObjectPtr->getComponent<LightDirectionalComponent>());
        if (nullptr == lightCompPtr)
        {
            return nullptr;
        }
        return lightCompPtr->getOgreLight();
    }

    void CloudsComponent::createNoiseTextures(void)
    {
        // Already there (other cloud component, or a scene loaded before): only bind them.
        bool texturesExist = false;
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [&texturesExist]()
            {
                Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
                texturesExist = nullptr != textureManager->findTextureNoThrow(SHAPE_NOISE_NAME) && nullptr != textureManager->findTextureNoThrow(DETAIL_NOISE_NAME);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CloudsComponent::createNoiseTextures check");
        }

        // The noise is generated here on the logic thread, the render thread only uploads it.
        std::vector<Ogre::uint8> shapeData;
        std::vector<Ogre::uint8> detailData;
        if (false == texturesExist)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[CloudsComponent] Generating the cloud noise textures (once per application).");
            generateShapeNoise(shapeData);
            generateDetailNoise(detailData);
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [&shapeData, &detailData, texturesExist]()
        {
            Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();

            Ogre::TextureGpu* shapeTexture = nullptr;
            Ogre::TextureGpu* detailTexture = nullptr;

            if (false == texturesExist)
            {
                shapeTexture = createVolumeTexture(SHAPE_NOISE_NAME, SHAPE_NOISE_SIZE, shapeData);
                detailTexture = createVolumeTexture(DETAIL_NOISE_NAME, DETAIL_NOISE_SIZE, detailData);
            }
            else
            {
                shapeTexture = textureManager->findTextureNoThrow(SHAPE_NOISE_NAME);
                detailTexture = textureManager->findTextureNoThrow(DETAIL_NOISE_NAME);
            }

            // Both materials, the workspace may switch between MSAA and no MSAA later.
            const char* materialNames[2] = {"Postprocess/Clouds", "Postprocess/CloudsMsaa"};
            for (int i = 0; i < 2; ++i)
            {
                Ogre::MaterialPtr material = Ogre::MaterialManager::getSingletonPtr()->getByName(materialNames[i]);
                if (true == material.isNull())
                {
                    continue;
                }
                Ogre::Pass* pass = material->getTechnique(0)->getPass(0);
                if (pass->getNumTextureUnitStates() >= 4)
                {
                    pass->getTextureUnitState(2)->setTexture(shapeTexture);
                    pass->getTextureUnitState(3)->setTexture(detailTexture);
                }
                else
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CloudsComponent] Material '" + Ogre::String(materialNames[i]) + "' needs 4 texture units (scene, depth, shape noise, detail noise).");
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CloudsComponent::createNoiseTextures");
    }

    void CloudsComponent::enableEffect(const Ogre::String& effectName, bool enabled)
    {
        // An MSAA workspace has a multisampled depthTexture, which needs its own shader (node CloudsMsaa).
        const bool msaa = this->isWorkspaceMsaa();
        const Ogre::String usedNode = (true == msaa) ? "CloudsMsaa" : "Clouds";
        const Ogre::String unusedNode = (true == msaa) ? "Clouds" : "CloudsMsaa";

        this->effectName = usedNode;
        this->resolvePass(msaa);
        // A node that was off has an old history.
        ++this->historyResetCount;

        CompositorEffectBaseComponent::enableEffect(unusedNode, false);
        CompositorEffectBaseComponent::enableEffect(usedNode, enabled);
    }

    void CloudsComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // Wind and evolution run in the editor too, so the drift can be judged while tuning. Doubles: no precision loss after hours.
        Ogre::Vector2 wind = this->windDirection->getVector2();
        const Ogre::Real windLength = wind.length();
        if (windLength > 0.0001f)
        {
            wind /= windLength;
        }
        else
        {
            wind = Ogre::Vector2(1.0f, 0.0f);
        }
        const double speed = static_cast<double>(this->windSpeed->getReal());
        this->windOffsetX += static_cast<double>(wind.x) * speed * static_cast<double>(dt);
        this->windOffsetZ += static_cast<double>(wind.y) * speed * static_cast<double>(dt);
        this->evolutionOffset += static_cast<double>(this->evolutionSpeed->getReal()) * static_cast<double>(dt);

        // The shape noise also repeats after 'Shape Size' in Y, so wrapping the evolution there is seamless.
        const double shapeTile = static_cast<double>(std::max(this->shapeSize->getReal(), 1.0f));
        if (this->evolutionOffset > shapeTile)
        {
            this->evolutionOffset = std::fmod(this->evolutionOffset, shapeTile);
        }

        if (false == notSimulating && this->fadeCoverageSpeed > 0.0f)
        {
            const Ogre::Real stepAmount = this->fadeCoverageSpeed * dt;
            if (std::abs(this->fadeTargetCoverage - this->runtimeCoverage) <= stepAmount)
            {
                this->runtimeCoverage = this->fadeTargetCoverage;
                this->fadeCoverageSpeed = 0.0f;
            }
            else
            {
                this->runtimeCoverage += (this->fadeTargetCoverage > this->runtimeCoverage) ? stepAmount : -stepAmount;
            }
        }

        Ogre::String closureId = this->gameObjectPtr->getName() + this->getClassName() + "::update";

        Ogre::Camera* camera = this->resolveCamera();
        if (nullptr == this->cloudsPass || nullptr == camera)
        {
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(closureId);
            if (nullptr == camera && false == this->cameraWarningLogged)
            {
                this->cameraWarningLogged = true;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CloudsComponent] No camera on the workspace game object (Workspace GameObject Id), the clouds are not drawn. Game object: " + this->gameObjectPtr->getName());
            }
            return;
        }

        // All values in one block, keeps the capture list short.
        struct CloudValues
        {
            Ogre::Real mode;
            Ogre::Real bottom;
            Ogre::Real top;
            Ogre::Real coverage;
            Ogre::Real cloudType;
            Ogre::Real density;
            Ogre::Real billow;
            Ogre::Real shapeScale;
            Ogre::Real detailScale;
            Ogre::Real weatherScale;
            Ogre::Vector3 windOffset;
            Ogre::Real evolution;
            Ogre::Real silverLining;
            Ogre::Real ambientStrength;
            Ogre::Real brightness;
            Ogre::Vector3 cloudColor;
            Ogre::Real marchSteps;
            Ogre::Real lightSteps;
            Ogre::Real maxDistance;
            Ogre::Real horizonFade;
            Ogre::Real temporalBlend;
            Ogre::Real planetOnly;
            unsigned int historyResetCount;
        };

        CloudValues values;
        values.mode = ("Sky Plane" == this->mode->getListSelectedValue()) ? 1.0f : 0.0f;
        values.bottom = std::min(this->bottomHeight->getReal(), this->topHeight->getReal());
        values.top = std::max(this->bottomHeight->getReal(), this->topHeight->getReal());
        if (values.top - values.bottom < 1.0f)
        {
            values.top = values.bottom + 1.0f;
        }
        values.coverage = this->runtimeCoverage;
        values.cloudType = this->cloudType->getReal();
        values.density = this->density->getReal();
        values.billow = this->billow->getReal();
        values.shapeScale = 1.0f / std::max(this->shapeSize->getReal(), 1.0f);
        values.detailScale = 1.0f / std::max(this->detailSize->getReal(), 1.0f);
        values.weatherScale = 1.0f / std::max(this->weatherSize->getReal(), 1.0f);
        values.windOffset = Ogre::Vector3(static_cast<Ogre::Real>(this->windOffsetX), 0.0f, static_cast<Ogre::Real>(this->windOffsetZ));
        values.evolution = static_cast<Ogre::Real>(this->evolutionOffset);
        values.silverLining = this->silverLining->getReal();
        values.ambientStrength = this->ambientStrength->getReal();
        values.brightness = this->brightness->getReal();
        values.cloudColor = this->cloudColor->getVector3();
        values.marchSteps = static_cast<Ogre::Real>(this->marchSteps->getInt());
        values.lightSteps = static_cast<Ogre::Real>(this->lightSteps->getInt());
        values.maxDistance = this->maxDistance->getReal();
        values.horizonFade = this->horizonFade->getReal();
        values.temporalBlend = this->temporalBlend->getReal();
        values.planetOnly = (true == this->planetOnly->getBool()) ? 1.0f : 0.0f;
        values.historyResetCount = this->historyResetCount;

        Ogre::Pass* pass = this->cloudsPass;
        Ogre::Pass* temporalPass = this->temporalPass;
        Ogre::Pass* compositePass = this->compositePass;
        std::shared_ptr<TemporalState> temporalState = this->temporalState;
        Ogre::Light* sunLight = this->resolveSunLight();
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

        auto closureFunction = [pass, temporalPass, compositePass, temporalState, camera, sunLight, sceneManager, values](Ogre::Real /*renderDt*/)
        {
            Ogre::GpuProgramParametersSharedPtr params = pass->getFragmentProgramParameters();
            // A uniform the compiler optimised away must not throw.
            params->setIgnoreMissingParams(true);

            // Sun and ambient are read here on the render thread, so an AtmosphereComponent (time of day) is followed every frame.
            Ogre::Vector3 sunDirection(0.3f, 0.8f, 0.2f);
            Ogre::Vector3 sunColor(1.0f, 1.0f, 1.0f);
            if (nullptr != sunLight)
            {
                // The light direction points FROM the sun; the shader wants the direction TOWARD the sun.
                sunDirection = -sunLight->getDerivedDirectionUpdated();
                const Ogre::ColourValue diffuse = sunLight->getDiffuseColour() * sunLight->getPowerScale();
                sunColor = Ogre::Vector3(diffuse.r, diffuse.g, diffuse.b);
            }
            sunDirection.normalise();

            Ogre::Vector3 ambientColor(0.4f, 0.45f, 0.55f);
            if (nullptr != sceneManager)
            {
                const Ogre::ColourValue upper = sceneManager->getAmbientLightUpperHemisphere();
                ambientColor = Ogre::Vector3(upper.r, upper.g, upper.b);
            }

            // Inverse view-projection: world pos = invVP * ndcPos
            const Ogre::Matrix4 projection = camera->getProjectionMatrixWithRSDepth();
            const Ogre::Matrix4 invViewProj = (projection * camera->getViewMatrix()).inverse();
            const Ogre::Vector3 cameraPosition = camera->getDerivedPosition();

            // View without translation: positions are reconstructed camera relative. With the full matrix the ray directions lost
            // precision far away from the origin (universe scenes, tens of km) and the clouds became blocky.
            Ogre::Matrix4 viewRotation = camera->getViewMatrix();
            viewRotation[0][3] = 0.0f;
            viewRotation[1][3] = 0.0f;
            viewRotation[2][3] = 0.0f;
            const Ogre::Matrix4 invViewProjRot = (projection * viewRotation).inverse();

            params->setNamedConstant("invViewProjMatrix", invViewProj);
            params->setNamedConstant("invViewProjRot", invViewProjRot);
            params->setNamedConstant("cameraPosition", cameraPosition);

            params->setNamedConstant("cloudMode", values.mode);
            params->setNamedConstant("cloudBottom", values.bottom);
            params->setNamedConstant("cloudTop", values.top);
            params->setNamedConstant("cloudCoverage", values.coverage);
            params->setNamedConstant("cloudType", values.cloudType);
            params->setNamedConstant("cloudDensity", values.density);
            params->setNamedConstant("cloudBillow", values.billow);
            params->setNamedConstant("shapeScale", values.shapeScale);
            params->setNamedConstant("detailScale", values.detailScale);
            params->setNamedConstant("weatherScale", values.weatherScale);
            params->setNamedConstant("windOffset", values.windOffset);
            params->setNamedConstant("evolution", values.evolution);

            params->setNamedConstant("sunDirection", sunDirection);
            params->setNamedConstant("sunColor", sunColor);
            params->setNamedConstant("ambientColor", ambientColor);
            params->setNamedConstant("silverLining", values.silverLining);
            params->setNamedConstant("ambientStrength", values.ambientStrength);
            params->setNamedConstant("brightness", values.brightness);
            params->setNamedConstant("cloudColor", values.cloudColor);

            params->setNamedConstant("marchSteps", values.marchSteps);
            params->setNamedConstant("lightSteps", values.lightSteps);
            params->setNamedConstant("maxDistance", values.maxDistance);
            params->setNamedConstant("horizonFade", values.horizonFade);
            params->setNamedConstant("cloudPlanetOnly", values.planetOnly);

            // Temporal accumulation of the half-resolution clouds. The state is only touched here on the render thread.
            TemporalState& state = *temporalState;

            // Different march start every frame (golden ratio sequence), the temporal pass averages the frames.
            const Ogre::Real frameJitter = std::fmod(static_cast<Ogre::Real>(state.frameIndex % 1024u) * 0.618034f, 1.0f);
            params->setNamedConstant("cloudFrameJitter", frameJitter);

            // Camera relative reprojection: last projection * last view rotation * translation (camera - last camera).
            // No large world coordinates in the matrix, so no precision loss far away from the origin.
            const Ogre::Vector3 cameraMotion = cameraPosition - state.previousCameraPosition;
            Ogre::Matrix4 translation = Ogre::Matrix4::IDENTITY;
            translation.setTrans(cameraMotion);
            const Ogre::Matrix4 reprojection = state.previousProjection * state.previousViewRotation * translation;

            // No usable history: first frame, other material (MSAA switch), node was off / simulation started or stopped, camera jump.
            const Ogre::Real maxCameraJump = 500.0f;
            const bool historyValid = true == state.hasPrevious && state.previousMarchPass == pass && state.seenResetCount == values.historyResetCount && cameraMotion.squaredLength() < maxCameraJump * maxCameraJump;

            if (nullptr != temporalPass)
            {
                Ogre::GpuProgramParametersSharedPtr temporalParams = temporalPass->getFragmentProgramParameters();
                temporalParams->setIgnoreMissingParams(true);
                temporalParams->setNamedConstant("invViewProjMatrix", invViewProj);
                temporalParams->setNamedConstant("invViewProjRot", invViewProjRot);
                temporalParams->setNamedConstant("cameraPosition", cameraPosition);
                temporalParams->setNamedConstant("cloudReprojection", reprojection);
                temporalParams->setNamedConstant("cloudTemporalBlend", values.temporalBlend);
                temporalParams->setNamedConstant("cloudHistoryValid", (true == historyValid) ? 1.0f : 0.0f);
            }

            if (nullptr != compositePass)
            {
                Ogre::GpuProgramParametersSharedPtr compositeParams = compositePass->getFragmentProgramParameters();
                compositeParams->setIgnoreMissingParams(true);
                compositeParams->setNamedConstant("invViewProjMatrix", invViewProj);
                compositeParams->setNamedConstant("invViewProjRot", invViewProjRot);
                compositeParams->setNamedConstant("cameraPosition", cameraPosition);
            }

            state.previousProjection = projection;
            state.previousViewRotation = viewRotation;
            state.previousCameraPosition = cameraPosition;
            state.previousMarchPass = pass;
            state.seenResetCount = values.historyResetCount;
            state.hasPrevious = true;
            ++state.frameIndex;
        };

        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(closureId, closureFunction, false);
    }

    void CloudsComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        const Ogre::String& attributeName = attribute->getName();

        if (attributeName == AttrMode())
        {
            this->setMode(attribute->getListSelectedValue());
        }
        else if (attributeName == AttrBottomHeight())
        {
            this->setBottomHeight(attribute->getReal());
        }
        else if (attributeName == AttrTopHeight())
        {
            this->setTopHeight(attribute->getReal());
        }
        else if (attributeName == AttrCoverage())
        {
            this->setCoverage(attribute->getReal());
        }
        else if (attributeName == AttrCloudType())
        {
            this->setCloudType(attribute->getReal());
        }
        else if (attributeName == AttrDensity())
        {
            this->setDensity(attribute->getReal());
        }
        else if (attributeName == AttrBillow())
        {
            this->setBillow(attribute->getReal());
        }
        else if (attributeName == AttrShapeSize())
        {
            this->setShapeSize(attribute->getReal());
        }
        else if (attributeName == AttrDetailSize())
        {
            this->setDetailSize(attribute->getReal());
        }
        else if (attributeName == AttrWeatherSize())
        {
            this->setWeatherSize(attribute->getReal());
        }
        else if (attributeName == AttrWindDirection())
        {
            this->setWindDirection(attribute->getVector2());
        }
        else if (attributeName == AttrWindSpeed())
        {
            this->setWindSpeed(attribute->getReal());
        }
        else if (attributeName == AttrEvolutionSpeed())
        {
            this->setEvolutionSpeed(attribute->getReal());
        }
        else if (attributeName == AttrLightGameObjectId())
        {
            this->setLightGameObjectId(attribute->getULong());
        }
        else if (attributeName == AttrSilverLining())
        {
            this->setSilverLining(attribute->getReal());
        }
        else if (attributeName == AttrAmbientStrength())
        {
            this->setAmbientStrength(attribute->getReal());
        }
        else if (attributeName == AttrBrightness())
        {
            this->setBrightness(attribute->getReal());
        }
        else if (attributeName == AttrCloudColor())
        {
            this->setCloudColor(attribute->getVector3());
        }
        else if (attributeName == AttrMarchSteps())
        {
            this->setMarchSteps(attribute->getInt());
        }
        else if (attributeName == AttrLightSteps())
        {
            this->setLightSteps(attribute->getInt());
        }
        else if (attributeName == AttrMaxDistance())
        {
            this->setMaxDistance(attribute->getReal());
        }
        else if (attributeName == AttrHorizonFade())
        {
            this->setHorizonFade(attribute->getReal());
        }
        else if (attributeName == AttrTemporalBlend())
        {
            this->setTemporalBlend(attribute->getReal());
        }
        else if (attributeName == AttrPlanetOnly())
        {
            this->setPlanetOnly(attribute->getBool());
        }
    }

    void CloudsComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        auto writeProperty = [&](const char* type, const Ogre::String& attributeName, const Ogre::String& value)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", type));
            p->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, attributeName)));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, value)));
            propertiesXML->append_node(p);
        };

        writeProperty("7", AttrMode(), this->mode->getListSelectedValue());
        writeProperty("6", AttrBottomHeight(), Ogre::StringConverter::toString(this->bottomHeight->getReal()));
        writeProperty("6", AttrTopHeight(), Ogre::StringConverter::toString(this->topHeight->getReal()));
        writeProperty("6", AttrCoverage(), Ogre::StringConverter::toString(this->coverage->getReal()));
        writeProperty("6", AttrCloudType(), Ogre::StringConverter::toString(this->cloudType->getReal()));
        writeProperty("6", AttrDensity(), Ogre::StringConverter::toString(this->density->getReal()));
        writeProperty("6", AttrBillow(), Ogre::StringConverter::toString(this->billow->getReal()));
        writeProperty("6", AttrShapeSize(), Ogre::StringConverter::toString(this->shapeSize->getReal()));
        writeProperty("6", AttrDetailSize(), Ogre::StringConverter::toString(this->detailSize->getReal()));
        writeProperty("6", AttrWeatherSize(), Ogre::StringConverter::toString(this->weatherSize->getReal()));
        writeProperty("8", AttrWindDirection(), Ogre::StringConverter::toString(this->windDirection->getVector2()));
        writeProperty("6", AttrWindSpeed(), Ogre::StringConverter::toString(this->windSpeed->getReal()));
        writeProperty("6", AttrEvolutionSpeed(), Ogre::StringConverter::toString(this->evolutionSpeed->getReal()));
        writeProperty("2", AttrLightGameObjectId(), Ogre::StringConverter::toString(this->lightGameObjectId->getULong()));
        writeProperty("6", AttrSilverLining(), Ogre::StringConverter::toString(this->silverLining->getReal()));
        writeProperty("6", AttrAmbientStrength(), Ogre::StringConverter::toString(this->ambientStrength->getReal()));
        writeProperty("6", AttrBrightness(), Ogre::StringConverter::toString(this->brightness->getReal()));
        writeProperty("9", AttrCloudColor(), Ogre::StringConverter::toString(this->cloudColor->getVector3()));
        writeProperty("2", AttrMarchSteps(), Ogre::StringConverter::toString(this->marchSteps->getInt()));
        writeProperty("2", AttrLightSteps(), Ogre::StringConverter::toString(this->lightSteps->getInt()));
        writeProperty("6", AttrMaxDistance(), Ogre::StringConverter::toString(this->maxDistance->getReal()));
        writeProperty("6", AttrHorizonFade(), Ogre::StringConverter::toString(this->horizonFade->getReal()));
        writeProperty("6", AttrTemporalBlend(), Ogre::StringConverter::toString(this->temporalBlend->getReal()));
        writeProperty("12", AttrPlanetOnly(), Ogre::StringConverter::toString(this->planetOnly->getBool()));
    }

    Ogre::String CloudsComponent::getClassName(void) const
    {
        return "CloudsComponent";
    }

    Ogre::String CloudsComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    bool CloudsComponent::canStaticAddComponent(GameObject* gameObject)
    {
        return true;
    }

    // -----------------------------------------------------------------------
    // Setters / getters: the values reach the shader in the next update()
    // -----------------------------------------------------------------------

    void CloudsComponent::setMode(const Ogre::String& mode)
    {
        this->mode->setListSelectedValue(mode);
    }

    Ogre::String CloudsComponent::getMode(void) const
    {
        return this->mode->getListSelectedValue();
    }

    void CloudsComponent::setBottomHeight(Ogre::Real bottomHeight)
    {
        this->bottomHeight->setValue(bottomHeight);
    }

    Ogre::Real CloudsComponent::getBottomHeight(void) const
    {
        return this->bottomHeight->getReal();
    }

    void CloudsComponent::setTopHeight(Ogre::Real topHeight)
    {
        this->topHeight->setValue(topHeight);
    }

    Ogre::Real CloudsComponent::getTopHeight(void) const
    {
        return this->topHeight->getReal();
    }

    void CloudsComponent::setCoverage(Ogre::Real coverage)
    {
        coverage = Ogre::Math::Clamp(coverage, 0.0f, 1.0f);
        this->coverage->setValue(coverage);
        this->runtimeCoverage = coverage;
        this->fadeTargetCoverage = coverage;
        this->fadeCoverageSpeed = 0.0f;
    }

    Ogre::Real CloudsComponent::getCoverage(void) const
    {
        return this->runtimeCoverage;
    }

    void CloudsComponent::fadeCoverage(Ogre::Real targetCoverage, Ogre::Real durationSeconds)
    {
        this->fadeTargetCoverage = Ogre::Math::Clamp(targetCoverage, 0.0f, 1.0f);
        if (durationSeconds <= 0.0f)
        {
            this->runtimeCoverage = this->fadeTargetCoverage;
            this->fadeCoverageSpeed = 0.0f;
            return;
        }
        this->fadeCoverageSpeed = std::abs(this->fadeTargetCoverage - this->runtimeCoverage) / durationSeconds;
    }

    void CloudsComponent::setCloudType(Ogre::Real cloudType)
    {
        this->cloudType->setValue(Ogre::Math::Clamp(cloudType, 0.0f, 1.0f));
    }

    Ogre::Real CloudsComponent::getCloudType(void) const
    {
        return this->cloudType->getReal();
    }

    void CloudsComponent::setDensity(Ogre::Real density)
    {
        this->density->setValue(std::max(density, 0.0f));
    }

    Ogre::Real CloudsComponent::getDensity(void) const
    {
        return this->density->getReal();
    }

    void CloudsComponent::setBillow(Ogre::Real billow)
    {
        this->billow->setValue(Ogre::Math::Clamp(billow, 0.0f, 1.0f));
    }

    Ogre::Real CloudsComponent::getBillow(void) const
    {
        return this->billow->getReal();
    }

    void CloudsComponent::setShapeSize(Ogre::Real shapeSize)
    {
        this->shapeSize->setValue(std::max(shapeSize, 1.0f));
    }

    Ogre::Real CloudsComponent::getShapeSize(void) const
    {
        return this->shapeSize->getReal();
    }

    void CloudsComponent::setDetailSize(Ogre::Real detailSize)
    {
        this->detailSize->setValue(std::max(detailSize, 1.0f));
    }

    Ogre::Real CloudsComponent::getDetailSize(void) const
    {
        return this->detailSize->getReal();
    }

    void CloudsComponent::setWeatherSize(Ogre::Real weatherSize)
    {
        this->weatherSize->setValue(std::max(weatherSize, 1.0f));
    }

    Ogre::Real CloudsComponent::getWeatherSize(void) const
    {
        return this->weatherSize->getReal();
    }

    void CloudsComponent::setWindDirection(const Ogre::Vector2& windDirection)
    {
        this->windDirection->setValue(windDirection);
    }

    Ogre::Vector2 CloudsComponent::getWindDirection(void) const
    {
        return this->windDirection->getVector2();
    }

    void CloudsComponent::setWindSpeed(Ogre::Real windSpeed)
    {
        this->windSpeed->setValue(std::max(windSpeed, 0.0f));
    }

    Ogre::Real CloudsComponent::getWindSpeed(void) const
    {
        return this->windSpeed->getReal();
    }

    void CloudsComponent::setWind(const Ogre::Vector2& windDirection, Ogre::Real windSpeed)
    {
        this->setWindDirection(windDirection);
        this->setWindSpeed(windSpeed);
    }

    void CloudsComponent::setEvolutionSpeed(Ogre::Real evolutionSpeed)
    {
        this->evolutionSpeed->setValue(std::max(evolutionSpeed, 0.0f));
    }

    Ogre::Real CloudsComponent::getEvolutionSpeed(void) const
    {
        return this->evolutionSpeed->getReal();
    }

    void CloudsComponent::setLightGameObjectId(unsigned long lightGameObjectId)
    {
        this->lightGameObjectId->setValue(lightGameObjectId);
    }

    unsigned long CloudsComponent::getLightGameObjectId(void) const
    {
        return this->lightGameObjectId->getULong();
    }

    void CloudsComponent::setSilverLining(Ogre::Real silverLining)
    {
        this->silverLining->setValue(Ogre::Math::Clamp(silverLining, 0.0f, 1.0f));
    }

    Ogre::Real CloudsComponent::getSilverLining(void) const
    {
        return this->silverLining->getReal();
    }

    void CloudsComponent::setAmbientStrength(Ogre::Real ambientStrength)
    {
        this->ambientStrength->setValue(std::max(ambientStrength, 0.0f));
    }

    Ogre::Real CloudsComponent::getAmbientStrength(void) const
    {
        return this->ambientStrength->getReal();
    }

    void CloudsComponent::setBrightness(Ogre::Real brightness)
    {
        this->brightness->setValue(std::max(brightness, 0.0f));
    }

    Ogre::Real CloudsComponent::getBrightness(void) const
    {
        return this->brightness->getReal();
    }

    void CloudsComponent::setCloudColor(const Ogre::Vector3& cloudColor)
    {
        this->cloudColor->setValue(cloudColor);
    }

    Ogre::Vector3 CloudsComponent::getCloudColor(void) const
    {
        return this->cloudColor->getVector3();
    }

    void CloudsComponent::setMarchSteps(int marchSteps)
    {
        this->marchSteps->setValue(Ogre::Math::Clamp(marchSteps, 8, 128));
    }

    int CloudsComponent::getMarchSteps(void) const
    {
        return this->marchSteps->getInt();
    }

    void CloudsComponent::setLightSteps(int lightSteps)
    {
        this->lightSteps->setValue(Ogre::Math::Clamp(lightSteps, 0, 8));
    }

    int CloudsComponent::getLightSteps(void) const
    {
        return this->lightSteps->getInt();
    }

    void CloudsComponent::setMaxDistance(Ogre::Real maxDistance)
    {
        this->maxDistance->setValue(std::max(maxDistance, 10.0f));
    }

    Ogre::Real CloudsComponent::getMaxDistance(void) const
    {
        return this->maxDistance->getReal();
    }

    void CloudsComponent::setHorizonFade(Ogre::Real horizonFade)
    {
        this->horizonFade->setValue(Ogre::Math::Clamp(horizonFade, 0.0f, 1.0f));
    }

    Ogre::Real CloudsComponent::getHorizonFade(void) const
    {
        return this->horizonFade->getReal();
    }

    void CloudsComponent::setTemporalBlend(Ogre::Real temporalBlend)
    {
        this->temporalBlend->setValue(Ogre::Math::Clamp(temporalBlend, 0.0f, 0.97f));
    }

    Ogre::Real CloudsComponent::getTemporalBlend(void) const
    {
        return this->temporalBlend->getReal();
    }

    void CloudsComponent::setPlanetOnly(bool planetOnly)
    {
        this->planetOnly->setValue(planetOnly);
    }

    bool CloudsComponent::getPlanetOnly(void) const
    {
        return this->planetOnly->getBool();
    }

    // -----------------------------------------------------------------------
    // Lua registration
    // -----------------------------------------------------------------------

    CloudsComponent* getCloudsComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CloudsComponent>(gameObject->getComponent<CloudsComponent>()).get();
    }

    CloudsComponent* getCloudsComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CloudsComponent>(gameObject->getComponentFromName<CloudsComponent>(name)).get();
    }

    void CloudsComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<CloudsComponent, GameObjectComponent>("CloudsComponent")
                .def("setActivated", &CloudsComponent::setActivated)
                .def("isActivated", &CloudsComponent::isActivated)
                .def("setMode", &CloudsComponent::setMode)
                .def("getMode", &CloudsComponent::getMode)
                .def("setBottomHeight", &CloudsComponent::setBottomHeight)
                .def("getBottomHeight", &CloudsComponent::getBottomHeight)
                .def("setTopHeight", &CloudsComponent::setTopHeight)
                .def("getTopHeight", &CloudsComponent::getTopHeight)
                .def("setCoverage", &CloudsComponent::setCoverage)
                .def("getCoverage", &CloudsComponent::getCoverage)
                .def("fadeCoverage", &CloudsComponent::fadeCoverage)
                .def("setCloudType", &CloudsComponent::setCloudType)
                .def("getCloudType", &CloudsComponent::getCloudType)
                .def("setDensity", &CloudsComponent::setDensity)
                .def("getDensity", &CloudsComponent::getDensity)
                .def("setBillow", &CloudsComponent::setBillow)
                .def("getBillow", &CloudsComponent::getBillow)
                .def("setWindDirection", &CloudsComponent::setWindDirection)
                .def("getWindDirection", &CloudsComponent::getWindDirection)
                .def("setWindSpeed", &CloudsComponent::setWindSpeed)
                .def("getWindSpeed", &CloudsComponent::getWindSpeed)
                .def("setWind", &CloudsComponent::setWind)
                .def("setEvolutionSpeed", &CloudsComponent::setEvolutionSpeed)
                .def("getEvolutionSpeed", &CloudsComponent::getEvolutionSpeed)
                .def("setSilverLining", &CloudsComponent::setSilverLining)
                .def("getSilverLining", &CloudsComponent::getSilverLining)
                .def("setAmbientStrength", &CloudsComponent::setAmbientStrength)
                .def("getAmbientStrength", &CloudsComponent::getAmbientStrength)
                .def("setBrightness", &CloudsComponent::setBrightness)
                .def("getBrightness", &CloudsComponent::getBrightness)
                .def("setCloudColor", &CloudsComponent::setCloudColor)
                .def("getCloudColor", &CloudsComponent::getCloudColor)];

        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "class inherits GameObjectComponent", CloudsComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setActivated(bool activated)", "Activates or deactivates the clouds.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "bool isActivated()", "Gets whether the clouds are activated.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setMode(String mode)", "Sets the mode: 'Volumetric' (full ray march) or 'Sky Plane' (cheap, flat).");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "String getMode()", "Gets the mode.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setBottomHeight(float bottomHeight)", "Sets the world space height where the cloud layer starts.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "float getBottomHeight()", "Gets the world space height where the cloud layer starts.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setTopHeight(float topHeight)", "Sets the world space height where the cloud layer ends.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "float getTopHeight()", "Gets the world space height where the cloud layer ends.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setCoverage(float coverage)", "Sets how much of the sky is covered (0 = clear, 1 = overcast) at once. Stops a running fade.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "float getCoverage()", "Gets the current coverage (also during a fade).");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void fadeCoverage(float targetCoverage, float durationSeconds)",
            "Fades the coverage to the target within the given seconds, e.g. a storm coming up. Only while simulating, the attribute keeps its value.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setCloudType(float cloudType)", "Sets the cloud type: 0 = flat stratus, 0.5 = stratocumulus, 1 = tall cumulus.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "float getCloudType()", "Gets the cloud type.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setDensity(float density)", "Sets the extinction per world unit at full cloud density.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "float getDensity()", "Gets the density.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setBillow(float billow)", "Sets how strongly the edges are eroded (0..1).");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "float getBillow()", "Gets the billow.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setWindDirection(Vector2 windDirection)", "Sets the wind direction in world XZ (x = X, y = Z).");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "Vector2 getWindDirection()", "Gets the wind direction.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setWindSpeed(float windSpeed)", "Sets the world units per second the clouds drift.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "float getWindSpeed()", "Gets the wind speed.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setWind(Vector2 windDirection, float windSpeed)", "Sets wind direction and speed at once.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setEvolutionSpeed(float evolutionSpeed)", "Sets how fast the clouds change their shape.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "float getEvolutionSpeed()", "Gets the evolution speed.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setSilverLining(float silverLining)", "Sets the bright cloud edges toward the sun (0..1).");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "float getSilverLining()", "Gets the silver lining.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setAmbientStrength(float ambientStrength)", "Sets how much ambient light the clouds get.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "float getAmbientStrength()", "Gets the ambient strength.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setBrightness(float brightness)", "Sets the overall brightness multiplier of the cloud light.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "float getBrightness()", "Gets the brightness.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "void setCloudColor(Vector3 cloudColor)", "Sets the colour (albedo) of the clouds.");
        LuaScriptApi::getInstance()->addClassToCollection("CloudsComponent", "Vector3 getCloudColor()", "Gets the cloud colour.");

        gameObjectClass.def("getCloudsComponent", &getCloudsComponent);
        gameObjectClass.def("getCloudsComponentFromName", &getCloudsComponentFromName);
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CloudsComponent getCloudsComponent()", "Gets the component. This can be used if the game object has this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CloudsComponent getCloudsComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castCloudsComponent", &GameObjectController::cast<CloudsComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CloudsComponent castCloudsComponent(CloudsComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

}; // namespace end
